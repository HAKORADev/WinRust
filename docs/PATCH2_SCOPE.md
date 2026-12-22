# Patch 2 scope — every item from the test report, tracked

The source of truth for what lands is the test report from 2026-12-23. Every item below is tracked:
**done** (in the branch, changelog entry written), **in progress**, or **queued** (later wave of this
patch or a following one). The in-repo changelog (`CHANGELOG.md`) records the details of what is done.

## A. Explorer search bar — done (wave 1)

| # | Request | State |
|---|---------|-------|
| A1 | Magnifier button pressed again returns to the address bar (not a one-way door) | done |
| A2 | A tab you come back to must show its own path as an address, never as search text; search mode ends on navigation instead of waiting for a stray click | done |
| A3 | Search is scoped: This folder by default, current disk, named disk, or all drives — not everywhere | done (existing scope machinery + explicit menu) |
| A4 | Scope drop-down with the option to search a specific disk from anywhere | done (`SearchScope::DriveOf(char)`) |
| A5 | Search opens focused on the current path (`D:\Downloads\else`), the hint names that folder | done (hint already names the folder; scope menu makes the rest explicit) |
| A6 | A new tab opened from a search result opens on the pre-search path, not on the results | done |
| A7 | The magnifier icon in the pill is clickable to run the search (Enter equivalence) | done |

## B. Explorer toolbar — done (wave 1)

| # | Request | State |
|---|---------|-------|
| B1 | Cut / copy / paste / rename / delete grayed out until the click has a real action (selection, clipboard, folder) | done |

## C. Fast file transferring — done (wave 2, first stage)

| # | Request | State |
|---|---------|-------|
| C1 | Tinkers switch "Fast file transferring": on = the system copy engine, off = stock | done |
| C2 | Pastes go through the system engine (IFileOperation — what Explorer itself uses) when on | done (shell dialog + conflict boxes + undo; same-drive cut stays a rename) |
| C3 | WinRust's own progress bars driven 1:1 by the engine's callbacks | queued (the shell dialog shows progress today; a sink-driven WinRust bar is the next stage) |
| C4 | Auto thread/memory detection to go faster | queued (WinRust's copier already adapts per-SSD/HDD; the shell engine manages itself) |

## D. Tinkers tools — done (wave 2)

| # | Request | State |
|---|---------|-------|
| D1 | Temp cleaner: %TEMP% + Windows\Temp, one click, force delete (no recycle bin) | done |
| D2 | Pause updates until 2070 (reversible) | done |
| D3 | Defender off as a Tinkers option, irreversible-flavored, double confirmation popup | done (double confirm; off is reversible by deleting the policies — honestly reported) |
| D4 | Debloater on/off toggle from the user's own script | queued — the script itself was not shared yet; the service list cannot be invented. The Tinkers group machinery (Updaters etc.) is where it will plug in |
| D5 | Tinkers "What it does" texts clipped at the screen edge → hover ~3 s then a multiline hint | queued (next wave; list view infotip) |

## E. Task manager — queued (next wave)

| # | Request | State |
|---|---------|-------|
| E1 | Disk % shows 0 while the disk is clearly active | done (wave 2b: % Idle Time, % Disk Time as fallback) |
| E2 | Update frequency control: refresh now, freeze, 0.25 / 0.5 / 1 / 2 s | done (wave 3: View section in the "…" menu on every page, 2 s step added) |
| E3 | Compressed memory shown next to "In use" like Task Manager | done (wave 2b: Memory\Compressed Bytes counter) |
| E4 | RAM slots misread (3 of 5 instead of 2 of 4) | done (wave 2b: phantom SMBIOS modules dropped when the sum cannot fit the installed total) |
| E5 | The monitor's own CPU/disk appetite (it reached 37 MB/s) | queued |

## F. WinRust settings — queued

| # | Request | State |
|---|---------|-------|
| F1 | "Remember opened tabs" for the explorer; reopen with the same tabs | queued |
| F2 | The same for notepad tabs | queued |
| F3 | Settings must not replace the system Settings; installer toggle "make WinRust settings default", default off | queued |
| F4 | Settings shortcut → Ctrl+Alt+I | queued |
| F5 | About icon lost its "?" glyph | done (wave 3: the glyph draws a real "?") |
| F6 | Apps tab search always on capturing keys → click to focus | done (wave 3: chip in the title, opens on click or Ctrl+F) |
| F7 | Apps list hitbox: a click outside the list on the same line must not land on an item | audited (wave 3): hit test and drawn cards share the same geometry in the merged build; re-test, then a screenshot pins it if it still reproduces |
| F8 | Settings animations stuttery (also sliders elsewhere, not CPU/GPU-bound) | queued (perf investigation) |
| F9 | Taskbar settings entry inside rust-settings | queued |

## G. Context menus / shell layer — queued

| # | Request | State |
|---|---------|-------|
| G1 | Tray icons right-click: a WinRust menu layer over the system one | queued |
| G2 | Window title bar right-click: WinRust menu instead of the system default | queued |
| G3 | Desktop context menu gains the "System menu" entry to reach the original | queued |
| G4 | "System menu" must appear in every right-click menu | queued |
| G5 | Desktop "open cmd here" opens and instantly closes (admin area) → hide the non-admin terminal entry there | queued |
| G6 | Recycle bin right-click: WinRust menu | queued |
| G7 | Nvidia control panel missing from the desktop context menu | queued |

## H. Topbar / tray area — queued

| # | Request | State |
|---|---------|-------|
| H1 | Wifi+sound menu: hide options that cannot work (live captions untogglable) | queued |
| H2 | Gear in the wifi+sound menu opens WinRust settings, not the system one | queued |
| H3 | Taskbar right-click "Windows settings" → dynamic name when WinRust settings is installed | queued |
| H4 | Taskbar right-click menu modular (toggles for disk cleaner, safely remove, settings) | queued |
| H5 | Bar settings window missing its scroller, up/down arrows and Tab navigation | queued |
| H6 | Taskbar app icon appears late (generic placeholder first) | queued |

## I. Win+R — blocked: the box belongs to rs-launcher, an external binary (window class `rs_launcher`, hidden process) whose source is not in this repository

| # | Request | State |
|---|---------|-------|
| I1 | A folder path shows a folder icon, not the generic file placeholder | blocked — the Win+R box is rs-launcher, an external binary whose source is not in this repo |
| I2 | `D:Folder` without the trailing `\` recognized as a folder | queued |
| I3 | `cmd:` and `powershell:` prefixes run the rest in that shell | blocked (same: rs-launcher) — needs the launcher's source or its repo |

## J. Explorer misc — queued

| # | Request | State |
|---|---------|-------|
| J1 | This PC desktop shortcut is a ghost (no icon, no menu, Enter does nothing); Win+E launched nothing | queued — note: part of this turned out to be the system's file-infector virus, fixed on the user's side; the icon code still needs the audit |
| J2 | This PC icon belongs at the very top of the desktop | queued |
| J3 | This PC view: medium/large icon sizes show no drive icons | queued |
| J4 | The "disks side by side with the storage bar" view does not exist yet | queued |
| J5 | Quick access editor: pen icon, add custom path + name with validation, "add defaults" toggle, per-item right-click (rename, remove with double check, change icon), richer icon set, generic folder placeholder | queued |
| J6 | "Rust disk usage (...)" → dynamic "Disk usage"/"Folder usage" that opens the sizes tool | queued |
| J7 | RustDesk row togglable in rust-settings' right-click menu tab | queued |
| J8 | Clipboard persistence/sync with the system one still not accurate | queued (patch 1 added pins + history import; needs deeper sync work) |
| J9 | VBS shortcut scripts desync | queued |

## K. WinRTerminal — queued (its own sub-project)

A terminal emulator ("WinRTerminal"): tabs over CMD/PowerShell, opacity, Unicode-capable fonts,
settings for fonts and custom profiles (a .bat that boots a Python env, a C/C++ build shell…),
installable from the main installer.

## L. Installer / uninstaller — queued

| # | Request | State |
|---|---------|-------|
| L1 | Installer idles at 10–100% of a core and 24 MB/s of disk | queued |
| L2 | Uninstall sometimes reports success that did not happen; the list then shows the thing as installed again | queued |
| L3 | Force uninstall with a warning popup; detect and terminate the processes holding the files | queued |
| L4 | Everything under one `WinRust\` folder instead of a folder per component | queued |
| L5 | "Remove apps" auto-detects what is installed first; "?" icon lists what will be / was removed | queued |
| L6 | Option 3 of "replacement for Windows programs" renamed to "Tools" with its own "?" list | queued |
| L7 | Rust-colored branding: icon, installer theme, replace the green "W" square | queued |
| L8 | The debloater toggle next to the Defender remover in the installer | queued (same dependency as D4) |

## M. Deferred by design

| # | Item | State |
|---|------|-------|
| M1 | rustyfiles (github.com/gelenmedya/rustyfiles) — surgically take its good parts | patch 3, as the user planned |

## Notes

- The user tested the pre-merge binary; the merged `patch-1` build already includes upstream's scope
  chip and ~90 upstream commits. Patch 2 builds on that head (`fa3f221`).
- The settings/task-manager/explorer "dead" symptoms were traced by the user to a file-infector
  virus on their machine, since fixed — J1 keeps only the icon audit on our side.
- The debloater toggle (D4/L8) waits for the user's script; nothing about its service list is
  invented here.
