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

# wish (round 25): a bare C shell compiled straight to target\release\wish.exe. The first C
# compiler on the list wins: clang (no environment dance), cl (a dev prompt), the VS developer
# environment via vswhere (CI's plain step has no cl on PATH), gcc. A source change rebuilds it.
$wishSrc = "$root\plugins\winrterminal\wish"
$wishExe = "$root\target\release\wish.exe"
$wishDirty = $true
if (Test-Path $wishExe) {
    $wishTime = (Get-Item $wishExe).LastWriteTime
    $wishDirty = $false
    foreach ($f in @(Get-ChildItem "$wishSrc\*.c" -ErrorAction SilentlyContinue) + @(Get-ChildItem "$wishSrc\*.h" -ErrorAction SilentlyContinue)) {
        if ($f -and $f.LastWriteTime -gt $wishTime) { $wishDirty = $true }
    }
}
if ($wishDirty) {
    $wishFiles = Get-ChildItem "$wishSrc\*.c" | Where-Object { $_.Name -ne 'wish_tests.c' } | ForEach-Object { $_.FullName }
    $clang = Get-Command clang -ErrorAction SilentlyContinue
    $cl = Get-Command cl -ErrorAction SilentlyContinue
    $gcc = Get-Command gcc -ErrorAction SilentlyContinue
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not $cl -and (Test-Path $vswhere)) {
        $dev = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($dev) { $devcmd = Join-Path $dev 'Common7\Tools\VsDevCmd.bat'; if (Test-Path $devcmd) { $cl = $devcmd } }
    }
    if ($clang) {
        $out = & clang -O2 -o $wishExe @wishFiles 2>&1
        $out | ForEach-Object { Write-Host "$_" }
        if ($LASTEXITCODE) { throw 'wish: clang failed' }
    } elseif ($cl -is [string]) {
        # cl is not directly runnable: one temp .cmd file sets the VS environment and compiles
        # (a temp file dodges cmd /c's nested-quote stripping)
        $bat = Join-Path $env:TEMP 'build-wish.cmd'
        $clArgs = ($wishFiles | ForEach-Object { "`"$_`"" }) -join ' '
        "@echo off`r`ncall `"$cl`" -arch x64 >nul`r`ncl /nologo /O2 /Fe:`"$wishExe`" $clArgs`r`n" | Set-Content -Path $bat -Encoding ASCII
        $out = cmd /c $bat 2>&1
        $out | ForEach-Object { Write-Host "$_" }
        if ($LASTEXITCODE) { throw 'wish: cl failed' }
    } elseif ($cl) {
        $out = & cl /nologo /O2 /Fe:"$wishExe" @wishFiles 2>&1
        $out | ForEach-Object { Write-Host "$_" }
        if ($LASTEXITCODE) { throw 'wish: cl failed' }
    } elseif ($gcc) {
        $out = & gcc -O2 -o $wishExe @wishFiles -lshell32 2>&1
        $out | ForEach-Object { Write-Host "$_" }
        if ($LASTEXITCODE) { throw 'wish: gcc failed' }
    } else {
        throw 'wish: no C compiler found (clang, cl, vswhere, gcc were tried)'
    }
}

New-Item -ItemType Directory -Force "$root\payload" | Out-Null
foreach ($l in Get-Content "$root\payload.txt") {
    if ($l -match '^\s*(#|$)') { continue }
    $name, $src = $l -split '=', 2
    Copy-Item (Join-Path $root $src.Trim()) (Join-Path "$root\payload" $name.Trim()) -Force
}
Write-Host "payload\ refreshed"
