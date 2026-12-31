# Builds every plugin and copies the exes listed in payload.txt into payload\. No admin needed.
#   powershell -ExecutionPolicy Bypass -File scripts\build-plugins.ps1
# cargo only rebuilds what changed, so this is also the fast path after editing one plugin.
$ErrorActionPreference = 'Stop'
# pwsh 7.4+ escalates native stderr lines to terminating errors while ErrorActionPreference is
# Stop, which once killed the build on clang's harmless CRT-deprecation note. Native tools keep
# writing notes on stderr; only their exit codes decide success here.
$PSNativeCommandUseErrorActionPreference = $false
$root = Split-Path $PSScriptRoot
function Build([string]$dir, [string[]]$a) {
    Push-Location $dir
    try { cargo build --release @a; if ($LASTEXITCODE) { throw "cargo build failed in $dir" } } finally { Pop-Location }
}
Build $root '--workspace', '--exclude', 'plugin-launcher' # the launcher embeds payload\, so it is built after the copy
Build "$root\plugins\rust-search" @()                     # outside the workspace (needs panic = unwind, see Cargo.toml)

# wish (round 25) and wutils (round 26): bare C compiled straight into target\release. The first
# C compiler on the list wins: clang (no environment dance), cl (a dev prompt), the VS developer
# environment via vswhere (CI's plain step has no cl on PATH), gcc. A source change rebuilds.
# The compiler invocations run with ErrorActionPreference locally lowered: under pwsh 7.4 a
# redirected native stderr line (2>&1) becomes an ErrorRecord even with
# PSNativeCommandUseErrorActionPreference off, and the script's global Stop would kill the
# build on a harmless note (round 27's -Wstring-compare did exactly that). Only the compiler's
# exit code decides, checked right after each call.
function Invoke-CCompiler([string]$exe, [scriptblock]$call) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { $out = & $call 2>&1 } finally { $ErrorActionPreference = $prev }
    $out | ForEach-Object { Write-Host "$_" }
}
function Build-CExe([string]$exe, [string[]]$files, [string]$resRc = "") {
    $clang = Get-Command clang -ErrorAction SilentlyContinue
    $cl = Get-Command cl -ErrorAction SilentlyContinue
    $gcc = Get-Command gcc -ErrorAction SilentlyContinue
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not $cl -and (Test-Path $vswhere)) {
        $dev = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($dev) { $devcmd = Join-Path $dev 'Common7\Tools\VsDevCmd.bat'; if (Test-Path $devcmd) { $cl = $devcmd } }
    }
    # the exe icon (round 29): compile the .rc into a linkable object with whatever resource
    # compiler the chosen toolchain ships; a missing tool costs the icon, never the build
    $resObj = ""
    if ($resRc -and (Test-Path $resRc)) {
        $resBase = [System.IO.Path]::Combine([System.IO.Path]::GetDirectoryName($exe), [System.IO.Path]::GetFileNameWithoutExtension($exe) + "_res")
        if ($clang) {
            $wr = Get-Command llvm-windres -ErrorAction SilentlyContinue
            if (-not $wr) { $wr = Get-Command windres -ErrorAction SilentlyContinue }
            if ($wr) {
                Invoke-CCompiler $exe { & $wr.Source "$resRc" "-O" "coff" "-o" "$resBase.o" }
                if (-not $LASTEXITCODE -and (Test-Path "$resBase.o")) { $resObj = "$resBase.o" }
            }
        } elseif ($gcc) {
            $wr = Get-Command windres -ErrorAction SilentlyContinue
            if ($wr) {
                Invoke-CCompiler $exe { & $wr.Source "$resRc" "-O" "coff" "-o" "$resBase.o" }
                if (-not $LASTEXITCODE -and (Test-Path "$resBase.o")) { $resObj = "$resBase.o" }
            }
        } elseif ($cl) {
            $rcExe = Get-Command rc -ErrorAction SilentlyContinue
            if ($rcExe) {
                Invoke-CCompiler $exe { & $rcExe.Source "/nologo" "$resRc" }
                if (-not $LASTEXITCODE -and (Test-Path "$resBase.res")) { $resObj = "$resBase.res" }
            }
        }
        if (-not $resObj) { Write-Host "note: no resource compiler found, $exe ships without its icon" }
    }
    $linkFiles = $files
    if ($resObj) { $linkFiles = @($files) + @($resObj) }
    if ($clang) {
        Invoke-CCompiler $exe { & clang -O2 -o $exe @linkFiles }
        if ($LASTEXITCODE) { throw "${exe}: clang failed" }
    } elseif ($cl -is [string]) {
        # cl is not directly runnable: one temp .cmd file sets the VS environment and compiles
        # (a temp file dodges cmd /c's nested-quote stripping)
        $bat = Join-Path $env:TEMP ('build-' + (Split-Path $exe -Leaf) + '.cmd')
        $clArgs = ($linkFiles | ForEach-Object { "`"$_`"" }) -join ' '
        "@echo off`r`ncall `"$cl`" -arch x64 >nul`r`ncl /nologo /O2 /Fe:`"$exe`" $clArgs`r`n" | Set-Content -Path $bat -Encoding ASCII
        Invoke-CCompiler $exe { cmd /c $bat }
        if ($LASTEXITCODE) { throw "${exe}: cl failed" }
    } elseif ($cl) {
        Invoke-CCompiler $exe { & cl /nologo /O2 /Fe:"$exe" @linkFiles }
        if ($LASTEXITCODE) { throw "${exe}: cl failed" }
    } elseif ($gcc) {
        Invoke-CCompiler $exe { & gcc -O2 -o $exe @linkFiles -lshell32 }
        if ($LASTEXITCODE) { throw "${exe}: gcc failed" }
    } else {
        throw "${exe}: no C compiler found (clang, cl, vswhere, gcc were tried)"
    }
}

function Outdated([string]$exe, [string[]]$dirs) {
    if (-not (Test-Path $exe)) { return $true }
    $t = (Get-Item $exe).LastWriteTime
    foreach ($d in $dirs) {
        foreach ($f in @(Get-ChildItem "$d\*.c" -ErrorAction SilentlyContinue) + @(Get-ChildItem "$d\*.h" -ErrorAction SilentlyContinue) + @(Get-ChildItem "$d\*.rc" -ErrorAction SilentlyContinue) + @(Get-ChildItem "$d\*.ico" -ErrorAction SilentlyContinue)) {
            if ($f -and $f.LastWriteTime -gt $t) { return $true }
        }
    }
    return $false
}

$wishSrc = "$root\plugins\winrterminal\wish"
$wishExe = "$root\target\release\wish.exe"
if (Outdated $wishExe @($wishSrc)) {
    $wishFiles = Get-ChildItem "$wishSrc\*.c" | Where-Object { $_.Name -ne 'wish_tests.c' } | ForEach-Object { $_.FullName }
    Build-CExe $wishExe $wishFiles -Res "$wishSrc\wish.rc"
}

# wutils (round 26): the wave-1 coreutils subset as one multi-call exe that wish falls back to.
# It links the shell's pure util and utf files, so the applets speak the same UTF-8 in, wide
# paths out story; wu_tests.c is the host harness, never part of the exe.
$wuSrc = "$root\plugins\winrterminal\wutils"
$wuExe = "$root\target\release\wutils.exe"
if (Outdated $wuExe @($wuSrc, $wishSrc)) {
    $wuFiles = @("$wishSrc\wish_util.c", "$wishSrc\wish_utf.c") +
        (Get-ChildItem "$wuSrc\*.c" | Where-Object { $_.Name -ne 'wu_tests.c' } | ForEach-Object { $_.FullName })
    Build-CExe $wuExe $wuFiles
}

New-Item -ItemType Directory -Force "$root\payload" | Out-Null
foreach ($l in Get-Content "$root\payload.txt") {
    if ($l -match '^\s*(#|$)') { continue }
    $name, $src = $l -split '=', 2
    Copy-Item (Join-Path $root $src.Trim()) (Join-Path "$root\payload" $name.Trim()) -Force
}
Write-Host "payload\ refreshed"
