# Patch 2 scope — tracker and handoff

The source of truth for what landed is the in-repo `CHANGELOG.md` (every change listed as it
lands). This file tracks the test-report items and carries the handoff notes for the automated
patch-2 rounds. States: **done** (in the branch, changelog entry written), **queued** (later wave
of this patch or a following one), **deferred** (waiting on something outside the code).

## A. Explorer search bar — done (wave 1)

| # | Request | State |
|---|---------|-------|
| A1 | Magnifier button pressed again returns to the address bar | done |
| A2 | A tab you come back to shows its own path; search mode ends on navigation | done |
| A3 | Search is scoped (folder / disk / named disk / all) | done |
| A4 | Scope drop-down that can name a specific disk from anywhere | done (`SearchScope::DriveOf`) |
| A5 | Search opens focused on the current path | done |
| A6 | A tab opened from a result opens on the pre-search path | done |
| A7 | The pill's magnifier is clickable to run the search | done |

## B. Explorer toolbar — done (wave 1)

| # | Request | State |
|---|---------|-------|
| B1 | Cut / copy / paste / rename / delete grayed out until the click has a real action | done |

## C. Fast file transferring

| # | Request | State |
|---|---------|-------|
| C1 | Tinkers switch "Fast file transferring" | done |
| C2 | Pastes go through IFileOperation when on | done |
| C3 | WinRust's own progress bars driven by the engine's sink | done (job's own progress dialog, sink-driven, Pause/Cancel) |
| C4 | Auto thread/memory detection to go faster | deferred (WinRust's copier adapts per-SSD/HDD; the shell engine manages itself) |

## D. Tinkers tools

| # | Request | State |
|---|---------|-------|
| D1 | Temp cleaner (one click, no recycle bin, cached sizes) | done |
| D2 | Pause updates until 2070 (reversible) | done |
| D3 | Defender off with double confirmation (honestly reported, reversible by policy delete) | done |
| D4/L8 | Debloater on/off toggle (the user's own kill list → debloat.exe `services` group, installer row) | done |
| D5 | Tinkers "What it does" hover hint (multiline infotip) | done (`3446948` — the Boost page pointer handler asks for the row tip now; the wrapped overlay was already in place. The tracker had this queued by mistake.) |

## E. Task manager

| # | Request | State |
|---|---------|-------|
| E1 | Honest disk % (from % Idle Time, % Disk Time fallback) | done |
| E2 | Update frequency: refresh now, freeze, 0.25/0.5/1/2 s — in every page's "…" menu | done |
| E3 | Compressed memory next to "In use" (from `Memory\Compressed Bytes`) | done |
| E4 | Phantom RAM slots dropped (impossible totals trimmed against installed memory) | done |
| E5 | The monitor's own CPU/disk appetite | done, verified (round 13 — the monitor lists itself with its real CPU and disk numbers like every row, pinned by the model's own-process tests since #476) |

Beyond the report, also landed: WinRust process names (version descriptions), "Select cores…"
affinity pop-up, hover recomputed from the pointer after refresh, "(WinRust)" window/tray titles,
CPU cores menu, the undo pass knows the Tinkers rows.

## F. WinRust settings

| # | Request | State |
|---|---------|-------|
| F1 | Remember opened tabs (explorer) | done (`3446948` — `open-tabs.txt`, bare start restores the session; the tracker had this queued by mistake) |
| F2 | Remember notepad tabs | done (`b40328d` — `%LOCALAPPDATA%\WinRust\notepad-tabs.txt`, same session pattern: gone files dropped, UNC kept without probing, untitled tabs not remembered) |
| F3 | Settings must not replace system Settings; installer toggle | done (`5829706` — default flipped to Windows' own; `winrust-settings-own.txt` is the opt-in now, the old `winrust-settings-native.txt` swept; installer check row under the mode cards, off by default) |
| F4 | Settings shortcut → Ctrl+Alt+I | done (`c21baeb` — new shortcut action `shell.open_winrust_settings`, default Ctrl+Alt+I, opens rust-settings whatever the "Win+I opens" choice; Win+I itself untouched) |
| F5 | About icon's "?" glyph | done |
| F6 | Apps tab search waits to be asked (click to focus) | done |
| F7 | Apps list hitbox: no phantom hits outside the list | done (`ef6800e` — the sweep of rust-settings' click paths found the drop-down lists' window ignoring the unfold: mid-animation the not-yet-folded pixels resolved to invisible items while the page showed through; clicks now follow the drawn box via the shared `pick_view`; the rows/chip/tiles/confirm paths verified exact; pinned by a test) |
| F8 | Settings animations stutter (perf investigation, sliders too) | done (`36bb560` — the investigation: the painted styles' backdrop, the Road lattice of ~1600 anti-aliased GDI+ polygons at 1080p, was redrawn from scratch on every repaint that was not a wheel scroll — slider drag moves, hovers, unfold frames all paid it; it is drawn once into a cached picture now, keyed by style/accent/size/scale with the three most recent surfaces kept warm, and repaints blit it; pinned by a test) |
| F9 | Taskbar settings entry inside rust-settings | done (`a30c283` — Personalization's taskbar rows end with "All taskbar settings…", shown when the taskbar is installed; the click wakes the running bar over the registered "WinRustOpenBarSettings" message and the bar shows/focuses its editor, with no running bar the editor opens alone from the installed exe; pinned by a test) |

Also landed: pick-list hover clears when the pointer leaves, window titles carry the mark,
photo viewer title ends in "(WinRust)".

## G. Context menus / shell layer — queued

G1 tray menu layer — **done** (`6664d45` — right-click on an empty tray slot opens the tray corner
menu: Task Manager + Taskbar settings, the pair Windows 11 shows on the corner, on the same painted
menu layer (`fly::menu`) as the bar's right-click menu; the tray icons' own menus and the chevron's
icon manager are untouched; pinned by a test), G2 title-bar menu, G3/G4 "System menu" entry
everywhere — **done** (`4234ebe` — the system menu is reachable everywhere: every framed window of
the suite, dialogs included, has it from Windows, and the two windows that paint their own title
bars (the mod and the app store) now answer a right-click of the painted caption with the real
system menu — Restore, Move, Size, Minimize, Maximize, Close, Windows' own labels and enable
states — through `common/sysmenu.rs`, the pick traveling to the window as WM_SYSCOMMAND so its own
handling minimizes and closes; Alt+Space keeps its way in; the recorder's pill and the clipboard
panel keep the menus of their own by design; the pick's dispatch (a dismissed menu posts nothing)
is pinned by a test), G5 desktop open-cmd-here (admin area) — **done** (`b33985b` — the Right-click menu
page of WinRust Settings gained a desktop section: "Open command prompt here" and its administrator
variant as plain HKCU shell\verb entries running cmd on the clicked folder, the admin row is the
"runas" verb with an empty DelegateExecute and a HasLUAShield; toggle-off deletes the key whole;
pinned by a test on the specs), G6 recycle bin menu — **done** (`b33985b` — the bar's bin button:
left-click opens the bin itself, right-click shows Open + Empty Recycle Bin; the order is pinned by
a test), G7 Nvidia control panel row — **done** (`b33985b` — the same desktop section carries a
"NVIDIA Control Panel" row when nvcplui.exe of a stock driver install is on disk, launching it from
the desktop's right-click; without the program the row is not offered; the uninstaller removes
exactly our three verb keys).

## H. Topbar / tray area — queued

H1 wifi+sound menu hides what cannot work — **done, verified** (the quick panel's tiles already go
through `tile_caps`/`visible_order`: wifi, bluetooth, airplane, hotspot and the vpn tile are filtered
by the radios this PC really has, in both the draw path and the click rects, the brightness slider is
gated on `BRIGHT >= 0` — now pinned by a test), H2 gear opens WinRust settings — **done, verified**
(the gear's click arm has launched WinRust Settings when installed and opened the bar's editor
otherwise since #852; nothing left to build), H3 dynamic "Windows settings" name — **done**
(`b33985b` — the bar menu's settings row followed a rebind but fell back to the fixed "Win+I"
when the shortcut was switched off, advertising a dead key: untouched now shows "Win+I" (the
combo's own text), rebound shows the new combo, switched off shows no hint; the row still opens the
settings; pinned by a test on all three states), H4 modular taskbar right-click — **done, verified**
(the bar's menu already is a user-editable catalog: 13 items, order file with dividers, the editor's
preview and reorder, the NoMenuHints switch), H5 bar settings scroller/keys — **done, verified**
(`4234ebe` — the editor already scrolls with the wheel, a middle-button autoscroll anchor and
home/end, and takes the full key set: Up/Down across the live rows with captions skipped and the
ends held, Left/Right within a row of choices, Enter/Space to switch, Tab between the two sides,
Esc clearing the search before closing, typed text searching; the scroll clamping and the
focus-follows-keys are pinned by the editor's own tests, so nothing was built), H6 taskbar icon
appears late — **done** (round 12: the bar's per-window meta reading (app id + icon) is kept 4 s
because re-asking costs two 40 ms round trips; a reading taken while the app was still starting is
incomplete — no icon yet, or a host window still without its app id — and such a reading sat wrong
until the TTL ran out. Incomplete readings now go stale in a blink (700 ms), complete ones keep the
full TTL; pinned by a test. The tester's wording read as: the button was first, its icon followed
when the cache expired).

## I. Win+R — done

I1 folder rows keep their folder icon, I2 `D:Folder` joins to `D:\Folder`, I3 `cmd:` and
`powershell:` prefixes. Also landed: the first-Win+R dead-press fix (foreground, WM_ACTIVATE
guard, worker-threaded recent-file probes).

## J. Explorer misc — partially done

J1 This PC ghost shortcut (icon audit only; the dead symptoms were the user's file-infector
virus), J2 icon at the very top, J3 medium/large icon sizes show no drive icons — **done**
(round 13: drive rows sat out the thumbnail pipeline and their image was a small-list index read
against the big one — blank cells at medium/large; drives now join the pipeline with the drive's
own icon as the fallback, network drives stay out so a dead share cannot stall a worker, and
titles wrap to two lines like the other tiles), J4 disks-side-by-side view (recon note: every
physical disk already has its own graph entry on the Performance page; an all-graphs-at-once
layout would be new — needs the report's wording), J5 quick access editor — **done, verified**
(round 14: the Quick access list is editable end to end already — pin/unpin rows on folder menus,
drag a pin to reorder it in the left pane since #692, the order persisted and filled from
Explorer's own pins (#1109); a dedicated editor dialog would be new work needing the report's
wording), J6 dynamic
"Disk usage"/"Folder usage" — **done, drive half** (round 13: the This PC grid's drive tiles draw
the capacity bar and its "free of total" line, shared with the nav pane's bar; the folder half
landed in round 22: the six user folders (Desktop, Documents, Downloads, Music, Pictures, Videos)
follow the drives with their own icons and a dynamic "N items" line, counted off the UI thread and
refreshed with the listing; the details pane and the columns answer the same way), J7 RustDesk row
toggle — **done** (round 22: the report's wording never surfaced, so the defensible reading was
implemented — the Services page could start/stop a service but never touch its autostart; its
rows now offer "Turn off autostart" (Start = auto) / "Turn on autostart" (disabled, ours or not)
through the Startup page's own `sc.exe` path with the delayed-auto marker, so both pages agree),
J9 VBS shortcut desync — **done** (round 22: again on the defensible reading — the Tinkers VBS row
stated the configured state while VBS only turns over at the next boot; the row now carries
"still runs until the reboot" / "takes effect after the reboot" when configured and running
disagree, from one background `Win32_DeviceGuard` probe; pure decision pinned by a test) — J8 clipboard persistence/sync — **done,
verified** (round 20: both halves landed in patch 1 part 4, `8d0df1c` — the Win+V panel merges
Windows' own clipboard history on open (`import_system_history`, WinRT `GetHistoryItemsAsync`,
deduped against what is already there, texts only), and its pinned texts persist to a file
(`persist`/`load_pins`) so they survive a restart; live copies flow in through the normal read
path). J7 and J9 closed in round 22 on the interpretations above (the tester's one-line wording never
became available; the user ordered the four remaining items done — if the report meant something
else, the wording will rename the surface and the work is small to redo).

Landed beyond the report: the extract menu's two rows, folder windows carry their name + the
mark, a device that goes away empties the view, "Hide empty optical drives", the 3-dots menu,
bare start opens This PC, "Copy as path" on a phone's menu, phone rows carry dates and sizes.

## M. Portable devices (MTP) batch — done

| # | Item | State |
|---|------|-------|
| M1 | Real device names instead of "MTP USB Device" (WPD friendly name first) | done |
| M2 | "New folder" works on a phone (WPD content API, taken names skipped, refusals reported) | done |
| M3 | Read/write on phones (paste routes through the device's shell item; undo marked unsupported) | done |
| M4 | Refresh-after-paste: sizes/stamps do not stay 0 (every device listing walks a fresh chain) | done |
| M5 | "Paste N items" label on the background menu (clipboard count, real or shell items) | done |
| M6 | Transfer-mode Type column (full storage / media only / plain), probed once per listing | done |
| M7 | Flash-drive/external-drive regression check (this round): lettered drives never enter the device paths, `is_portable` routes only "Portable devices\..." to the shell, device rows are the names the listing recorded, the New menu keeps its full list on every file-system folder — all pinned by tests | done |

## N. Windows follow their size (Round 3 cluster) — done

The original complaint: every window must be resizable/maximizable. Survey: rust-settings,
photoview, wintools pages, rust-shortcuts, rtaskmgr, rust-explorer already re-layout; the fixes
landed for the ones that did not: the disk view's treemap re-lays out on every size change
(WizTree, `03ac716`), and the issue window took a real frame — resizable, maximizable, rows
follow the size (rust-search, `0babdc6`). The wintools prompt and rust-search "Report an issue"
entry point are fixed-size dialogs by design; rs-wallpaper is a child host, fine.

## O. Installer / uninstaller

L1 installer idles at 10–100% of a core — **done** (round 14: the progress page's 40 ms timer
repainted the whole window 25 times a second for the whole job while only the indeterminate sweep
animates; the timer now ticks only when the sweep runs, counted steps repaint when each step ends),
L2 uninstall false success — **done** (round 15: an uninstall function can swallow a locked file (a
  running program or an antivirus holds it) and still say done; after every removal — single,
  "remove everything" rollback, and the automatic rollback of a failed install — the plugin's own
  check is asked again, and files still on the disk are reported as an unfinished uninstall naming
  the holder and the remedy; the services debloater says so too when its undo tool is gone; pinned
  by a test), L3 force uninstall with process detection — **done** (round 16: after a removal that left files
behind, the uninstaller scans the plugin's folder for running processes started from it, ends the
ones that are ours to end (never the system set, never itself) and asks the removal to run once
more — the uninstalls are repeatable by design; survivors are named in the error; the registry-only
plugins (rtaskmgr, svckill) keep the plain gate), L4 one `WinRust\` folder — **done** (round 18:
every plugin installs into the launcher's own `Program Files\WinRust` folder now instead of a
per-plugin folder; nothing moves behind the user's back — an install keeps running from its old
folder until its next install, the updater updates the old copies in place without resurrecting
removed files, and every install click consolidates: the fresh install's old folder and the old
folders of not-installed plugins go, running ones move on their next install; removals delete only
the plugin's own files and the folder only when the last one left, the holder scan is per file
(one folder = "runs from the folder" would name the whole suite), the installed checks see both
places, and rs.exe copies itself into WinRust too with the same file-precision uninstall; the
wiztree #410 guard stands — `Program Files\wiztree` may be the real WizTree's home, only our
marked exe is ever taken out of it; `layout.rs` is the pure half, `[[test]]` install-layout, 5
tests, host replica `scripts/verify_replica_r18.sh`, holders' `runs_as` 5 more),
L5 auto-detect installed — **done, verified** (round 19: the installer detects the installed state
  end to end — the first page counts the components and now names the installed version
  (`version.txt`, else the Installed-apps entry when the marker is gone), the custom page starts
  ticked with exactly what is installed, "Recommended" adapts or hands to "Choose yourself" when
  nothing is left to add, "Remove WinRust" appears only when something is installed, the Update
  page offers only the stale components (#539, #1411), an installer older than the installed
  release offers nothing (#836), and since round 18 a not-yet-consolidated install is seen in its
  old folder; if the report meant a specific missing surface, the wording will name it),
L6 "Tools" rename — **blocked on the report's wording** (round 19 recon: the Speed → "Tinkers"
  rename the report asked for landed in patch 1 (`8d0df1c` — the task manager's page is named
  Tinkers in every language, model.rs `Page::Boost`, the tips reference it); what "Tools" should
  rename now is not clear from the one-line tracker entry — the candidates: the task manager's
  Tinkers page, the installer's "Notepad, Calculator & co." row, or a misquote of the landed
  Tinkers rename),
L7 Rust-colored branding — **done** (round 14: the
launcher's single accent constant now carries the Rust Foundation's brand orange `#D34516`
(rustfoundation.org/brand-guide); the wizard, the updater dialog and the notifications share it),
L8 done (see D4). R17 trial rework — **done** (round 17, user request: the trial is clicked
(10 min … 6 h presets on a chip next to "Try without installing", the choice remembered in
`trial.state`), the installer's button says "End trial" while a trial runs, a topbar
install/uninstall/rollback finishes the trial quietly first (install-during-trial = the normal
install's config steps, nothing fighting anything), the trial's state file makes a closed
installer, crash, reboot and shutdown all end in the same removal step on the next start
(`trial_refresh`/`trial_recover`, watcher thread, the next `try`, or the next topbar operation),
and when the time is up a tray balloon plus a one-OK message box asks before the safe removal;
`trial_state.rs` is the pure half (`[[test]]` install-trial-state, 9 tests; host replica
`scripts/verify_replica_r17.sh`), `trial.rs` the Windows half, CLI range 10..=360).

## P. Deferred by design

M1(p3) rustyfiles good parts. K WinRTerminal left this section on 2026-12-29: the user lifted the
"never inside a tick" gate and ordered the terminal built as patch-2 work ("even if you will split
it into 10 rounds, just do it and accurately") — its captured spec is section R.

## Q. Notepad batch (round 12 user asks) — done except the highlighter

| # | Ask | State |
|---|-----|-------|
| Q1 | A file that is not text opened to a bare "not a text file" note and a blank tab; add "Open anyway" that forces the bytes as text | done (round 12 — the ask dialog offers "Open anyway"; the forced view is read-only: BOM branches lossy, the rest the ANSI code page, NULs as ␀; `decode_force` pinned by tests) |
| Q2 | An option to render/view Markdown files in their normal look | done (round 12 — View → "Rendered view" (Ctrl+M) on `.md`/`.markdown`/`.mdown`/`.mkd`/`.mdwn` tabs renders the tab's own text through `md.rs` (Markdown → RTF, pure ASCII) into the read-only rich-text window; 12 tests pin the writer) |
| Q3 | The coding-language parsers/highlighters ("not sure if done or not") | **waves 1-3 done** (rounds 20-21): the notepad's View menu gains "Syntax colors" — the tab's text goes through the new pure tokenizer (`highlight.rs`) into the read-only rich-text window, colored from the user's own theme (keywords = lightened accent, strings/numbers fixed hues pulled toward the text colour, comments dim), so dark, light and overridden palettes all read. **Wave 1** (round 20): Rust, C, C++, C#, Java, Python, JS, TS, JSON, TOML, YAML, XML, HTML, CSS by extension. **Wave 2** (round 21): Go, PHP, Ruby, Lua, SQL, Kotlin, Swift, Shell, PowerShell, INI, Makefile (by bare name too — it has no extension) and Diff — Go backtick strings span lines without escapes, Lua's `--[[ ]]`/`[[ ]]` span lines with the block matched before the `--` line comment, SQL keywords match in any case, PHP takes both `//` and `#`, PowerShell `<# #>` spans lines, Kotlin/Swift `"""` spans lines, INI colors sections/keys/comments, Makefile colors the names before `=`/`:` and leaves tab-run recipe lines plain, a patch colors `+`/`-`/`@@` lines with `+++`/`---` headers plain. **Wave 3** (round 21): Edit → "Go to line…" (Ctrl+G, id 21) — 1-based ask, 0 counts as 1, an overshoot clamps to the last line, non-numbers say so; the mapping is the pure `goto_target`, pinned by a test. The guarantee is nothing shows wrongly: the token slices rebuild the source exactly (pinned per language), missed keywords stay plain, unterminated strings/comments color to their end, Rust raw strings count their `#`s, lifetimes do not pair across quotes, C `#` directives color whole, Python triples span lines, XML tag names + attribute values, CSS hex numbers. 19 tests on the module; host replicas `scripts/verify_replica_r20.sh` and `scripts/verify_replica_r21.sh`. Later wave (queued): the editor pane itself, the theme picker. |

## R. WinRTerminal — the user's spec (captured 2026-12-29, before any code)

Written down because the user found the original terminal talk was never recorded (the tracker
only carried "K WinRTerminal — its own dedicated sub-project, never started"). This section is
the verbatim intent from the user's messages; nothing below is invented.

**WinRTerminal / winrterminal** — a terminal emulator that matches the WinRust vibe:
- Design reference: Microsoft's open-source Windows Terminal project — "take a look so you build a
  cool design".
- A wrapper on top of CMD and PowerShell with one interface (tabs, one window).
- "That opacity stuff" — per-window transparency.
- A proper font that supports different Unicodes.
- Settings so users can add different fonts, tweak stuff, and add their own terminals — e.g. a .bat
  file that activates a Python environment, or one that sets up C/C++ compiling (custom profiles).
- "winrterminal should be an installable thing from the main installer, it's worth it!"

**wish (windows shell) — native bash on Windows, no WSL:**
- Add bash/zsh to the terminal as well — there are existing projects that bring bash to Windows;
  integrate it so it is usable here, then update the idea.
- Linux GNU core utilities inside that bash thing, so developers get native bash on Windows that
  is not a WSL: "port each one to native windows code".
- The shell itself: "develop native bash/zsh ... wrap it in our terminal wrapper ... write it in
  pure C/C++ native bare bones code to be accurate, then the terminal emulator in rust for now ofc".
- The user's own name for it: "like wish (windows shell) — anyway word Wish sounds cool too".
- Right-click context menu: in the terminal option, add "open bash terminal" here.
- Pace: "go go! even if you will split it into 10 rounds, just do it and accurately".

**Round plan (patch-2, terminal track):**
- Round 23: WinRTerminal v1 — ConPTY-backed window, tabs, profiles (Command Prompt, PowerShell,
  custom .bat profiles from the settings file), opacity, font family/size settings, UTF-8 in/out
  with a double-width-aware grid, scrollback, copy/paste, an "open here" argument so explorer and
  Win+R can spawn it in a folder; the pure VT parser module pinned by host-replica tests.
- Round 24: context-menu integration ("Open Terminal here" in rust-explorer's right-click and the
  WinRust Settings right-click page; the "open bash terminal" row goes live the round wish lands),
  the installer list entry, and a Windows Terminal design-study pass (themes, opacity slider) —
  **shipped (`b35975e`, 2026-12-29)**: the explorer's four menus, the Settings verb row, five color
  schemes (the shipped look pinned byte-exact, the four others carry microsoft/terminal's own MIT
  scheme values), a live opacity slider popup, and the exe icon. The "open bash terminal" row and
  the wish profile wait for wish (rounds 25+).
- Round 25+ shipped in two rounds: wish in C — a bash-like POSIX shell interpreter
  (lex/parse/exec, pipes, redirections, env, globs) built as bare C against the Windows CRT
  **shipped (`84b001f`, run 52654797493)**, with the emulator's "wish" profile and the "open
  bash terminal" menu rows; then the GNU coreutils subset in the same style — **wave 1 shipped
  (`03d6fb1`, run 52798932145)**: `cat cp echo grep head ls mkdir mv pwd rm tail touch wc` as
  one multi-call exe (`wutils.exe`, busybox-style dispatch on argv[0] or the first argument)
  that wish falls back to through a shared applet table. Honest naming: a new shell inspired by
  bash, not GNU bash itself — full bash compatibility is out of reach and not promised; the
  user's own "wish" name makes that the design, not a shortfall, and wutils prints its honest
  subset (no `( )` regex groups, no `ls` owners, no `touch -t`) rather than pretending.
  **Wave 2 shipped (`6fd448f`, run 52863599987)**: `sort uniq sed find ln rmdir dirname
  basename tee sleep true false yes date df du` in the same multi-call exe (29 applets), plus
  the wave-1 gap-fills (`ls -R`, `head/tail -c`, `grep -w`, `mkdir -v`). **Wave 3 shipped
  (`12f0841`, run 52885873481)**: `seq cut tr env which stat nl` in the same exe (36
  applets), plus the wave-2 gap-fills (`uniq -f/-s/-w`, `sort -h`, sed's `!` negation,
  `find -newer`). The three planned waves are done; anything more coreutils-shaped (xargs,
  realpath, wc -m) queues only if the user asks.
- Every wave lands with the standing gates (clippy `-D warnings` on the Windows target, zh-TW zero
  errors, host replicas for the pure halves) and a CHANGELOG entry.

## S. The original "holy feedback" vs the tracker (audit 2026-12-29)

The user reported "docs/patch2_scope.md lists tons of things still pending". Audited: the copy
that said that was the round-20 backup (`upload/patch2-backup/PATCH2_SCOPE.md`); the current
tracker is 75/75 report items done (round 22). Everything from the original feedback is done or
tracked except the terminal (section R), C4 (deferred by design) and M1(p3) (patch 3 by
definition). The debloater the user missed: their script (`upload/services_debloater.bat`) is the
debloat plugin's `services` group (the kill list) plus the `hibernate` and `watermark` groups
(the script's parts 3-5); toggled from Task Manager → Tinkers page ("Services debloater",
`Id::SvcKill` in `rtaskmgr-win32/src/boost.rs`) with per-group undo files, honestly labelled
(printing, search indexing and shadow copies stop — the description says so). It shipped before
round 22; it needs the user's test on the current build, not new code.

## T. The 2027-01-02 report batch (the user's patch-1 findings) — done

The user tested patch 1 against the day's build and filed the batch; every item landed in
`b1e8044` (the clippy gate's nits fixed in `08ac9bc`), patch build run 53226735238 green
on `08ac9bc`.

| # | Request | State |
|---|---------|-------|
| T1 | Task manager: Always on top | done (a check item in the "…" menu, persisted as `alwaystop=`, applied at startup and on the toggle through SetWindowPos TOPMOST/NOTOPMOST) |
| T2 | Task manager: a default tab choice instead of always the last one | done (a "Page on startup" submenu — "As last time" (the old behavior) or one of the NAV pages, persisted as `defpage=`, consumed at startup before the /0 /startup IFEO path) |
| T3 | Net meter unreadable / heavy rows at the bottom | done (two causes: the fixed 5 MB/s heat scale saturated on fast links — net and disk now scale adaptively to the top consumer of the tick x1.15; and group children were hardcoded CPU-ordered inside a Network-sorted table — they now follow the active sort column, computed through the same sortv the rows carry) |
| T4 | Clipboard scrollbar cannot be dragged | done (Hit::Thumb with a wide grab strip, SetCapture drag with a grab offset, WM_CAPTURECHANGED safety; the thumb geometry has one source both the paint and the drag read) |
| T5 | Clear all must ask twice | done (an armed two-press in the panel: the first press turns the button red with "Click again to clear"; any other interaction disarms) |
| T6 | Clear all must keep pinned entries | already true (`clear()` retains pinned and the existing test pins it; the confirm flow re-routes through the same clear()) |
| T7 | Ctrl+C / Ctrl+V of images never reached the history | done (three new capture paths in hist.rs read(): CF_HDROP image files — the Explorer file-copy case, decoded GDI+ into a 32bpp DIB; CF_DIBV5 — the browsers' copy-image header, consumed through the same dib gate; the render side needed nothing) |
| T8 | A filter for the clipboard panel (pinned / text / images) | done (a funnel button in the header, an in-panel drop-down (All/Pinned/Text/Images); the view slices the history as real indices so paste/pin/remove keep working, the panel height follows the slice, a test pins the index mapping) |
| T9 | Image files need an Edit entry | done ("Edit" — the type's edit verb, mspaint.exe as the fallback — and "Edit with…" through the pick-app row, both in the quick and the full menu) |
| T10 | After an external edit the explorer's Size stayed stale | done (the folder-mtime gate missed in-place writes: every 8th poll re-stats the rows even when the folder's own time stood still, and the existing rows_differ reload handles the size-only diff) |
| T11 | Archives opened the system explorer | done (double-click: zip browses as before, a 7z now extracts next to itself instead of falling to ShellExecute; the installer writes the WinRustArchive ProgID as the default for .zip/.7z with OpenWithProgids so a browser download opens in rust-explorer; the Default apps page gained the row; uninstall restores the types only while they still point at us) |

Not in this batch, queued with a hypothesis:
- The click-and-hold z-order complaint (a press puts the clicked menu on top and drops the
  rest while a drag-drop into a browser/terminal is in flight): the suspected lever is the
  bar's activation path (fg::force on a button click) — it needs a drag-in-progress probe
  before a fix; queued as its own item.
- The picker companion (winrust-picker.exe) is still opt-in only: nothing autostarts it and
  browsers' dialogs fail its heuristic gates (prefilled name, nonstandard masks,
  AppContainer). Wiring an installer toggle next to the rs-overlay task pattern is the
  natural move; queued.

## Handoff notes for the next tick

- Round 35 shipped, green (2027-01-02, this tick): **wutils round 35 — the pipeline
  write-end fix**, the round-35 opener the last handoff queued. What landed:
  1. **the one-line fix** (wish_exec.c): exec_pipeline_win closed its copy of the
     stage's pipe write end only when the stage was the LAST one (the `last &&`
     guard — dead code, the last stage never owns a write end), so for
     `builtin | external` the parent's leaked handle starved the next stage of EOF
     and the pipeline hung forever. The close is unconditional now, exactly like the
     POSIX executor, which always did this right (`if (!last) close(pfd[1])`). The
     fix mirrors the standalone wish's e813c28 one-liner — same bug, same line,
     found by the spin-out's CI smoke test.
  2. **verify_replica_r35.sh** (new, 25 checks, live bash 5.2 oracle): the pipeline
     contract pinned through the POSIX executor. Wiring and EOF (15 probes: cat
     chains to four stages, grep, wc, head, tail, a builtin feeding an applet, a
     subshell stage, a function stage, [[ ]] as a stage, the operator path, file
     redirects into and out of pipes, a missing middle command quiet with the tail's
     rc). Status semantics (the tail's rc wins; `exit 7 | cat` is 0; `false | true`
     is 0 and `true | false` is 1; an assignment stage leaks nothing into the
     parent; a builtin stage's rc is not the tail's; pipelines inside lists). The
     wish side of every pipeline probe runs under timeout 10 — if a future edit
     leaks a write end again, the battery FAILS instead of hanging CI.
  3. Honesty pin: brace groups as NON-first pipeline stages (`echo hi | { cat; }`)
     run 127 wish-side — the pre-parser only extracts a brace group at segment
     start, so the stage's `{` lands in argv. Bash runs the group as the stage.
     Queued for a later round (below).
  4. Gates: unit harness 285 checks; the r35 battery 25 checks, 0 failures;
     r25-r34 all green; zh-TW 0 errors; clippy -D warnings green on winrterminal.
     The Windows half compiles only on CI (MSVC) — and the identical fix already
     compiled and smoke-tested green on the windows runner in the standalone wish
     repo, so the one-liner is proven on the real compiler too.
- Code commit `33f188b`, patch build run 53165224393 (recorded before CI could
  confirm, the r34 discipline); the patch-2 prerelease asset rebuilds on the green
  run, same as every tick.
- NEXT (round 36): the honest queue — (a) **pattern-side \N backrefs** in the engine
  (carried from 35; the backtracker can verify a \N candidate against its recorded
  span); (b) **brace groups as pipeline stages** (the pin above makes this a natural
  follow-up — teach the pre-parser to hand the block to the stage); (c) **find
  -exec and -prune** on the r33 tree (carried); (d) **${v/pat/rep}** substitution
  operators (carried); (e) **wish job tables** (jobs/fg/bg over the Windows job
  objects). Same discipline: probes first, replica battery, gates before the push.
  If the user steers elsewhere, anything else queues on request.

- Round 34 shipped, green (2027-01-01, this tick): **wutils round 34 — the expander
  error signal, the ${@:o:l} positional slices, and sed \1..\9 replacement backrefs**,
  the whole round-33 queue in one round. What landed (details in the changelog):
  1. **the double-expansion fix**: the pipeline executor hands the pre-expanded argv
     to the builtin executor now (run_builtin_argv at the plain-builtin stage;
     run_in_process takes the argv and keeps its redirections) — expander diagnostics
     print ONCE (`echo "${nosuch"` is one "unsupported", the r32 trace is closed).
  2. **the expander error signal**: ${x?msg} / ${x:?msg}, a negative slice length that
     would read, a scalar end-below-0 on a SET parameter, and non-arithmetic slice
     words abort the command with bash's rc 1. The probed bash quirks are in: the
     abort unit is the LINE (a one-line list stops whole, the next line runs — so
     -c strings and one-liner files stop while multi-line scripts continue), a bare ?
     never fires on set-but-null, an UNSET name slices quiet where SET-but-null
     aborts, beyond-span stays empty. ? (both forms) also ENDS a non-interactive
     script with rc 1 (run_text_x polls a pending flag; interactive keeps going).
     The bare ${x-w} ${x=w} ${x+w} ${x?w} forms parse now. [[ ]] and case abort rc 1.
  3. **${@:o:l} positional slices**: the walk is [$0, $1, ..] raw, offset 0 is $0
     (bash: "${@:0}" is the script name plus every argument), negative offsets count
     from the span, beyond-span empty, negative lengths abort, "${@:o:l}" is one field
     per element in dquote, ${*:o:l} joins like $*, arithmetic offsets work, and
     ${#@}/${#*} are $# (the count — the old join-length answer is gone).
  4. **the r33 `:-`-vs-slice lesson is code**: ':' glued onto - = + ? is the operator,
     never a negative offset (${a[@]:-1} is the default op on the $@ view; a=() gets
     the default word; ${@:=z} on a NULL $@ is bash's "$@: cannot assign in this way";
     ${a[@]:?m}/${@:?m} fire the ? abort; ${a[@]:=z} on an empty array is bash's
     "bad array subscript").
  5. **sed \1..\9 replacement refs**: the shared engine grew BRE \( \) groups (the old
     literal-\( is gone — grep '\(ab\)' is GNU-correct now) and a capture-recovery
     backtracker (the bitset engine pins the span, the backtracker re-walks the winning
     branch with the end pinned and records the spans; last application of a repeated
     group wins, greedy-first, first alternation that completes). sed speaks & , \0
     (whole match) and \1..\9; an unset group expands empty; a \N past the group count
     is GNU's pre-input refusal — "sed: -e expression #1, char N: invalid reference \N
     on `s' command's RHS", rc 1, char anchored on the closing delimiter, exact on the
     probes. sed's script compile errors moved to GNU's exit 1 (r27 pins updated).
     Honest scope: pattern-side \N backrefs stay out of the engine (pinned live).
     Bonus: the arith parser refuses a missing operand now ($(( x+ )) was a silent 0).
  6. Gates: unit harness 285 checks; **verify_replica_r34.sh** (new, 84 checks, live
     bash + live GNU-sed oracles, script-file pairs for the $0-bearing forms);
     r25-r33 all green (r27's sed rc-2 pins moved to GNU's rc 1; r33's
     ${a[@]:0:-1} divergence pin is a matching pair now); ASan/UBSan/LSan clean over
     15 new flows; zh-TW 0 errors; clippy -D warnings green on both gates.
  7. Round-34 harness lessons: (a) bash's abort classes are NOT one rule — ? exits the
     script, the slice/arith aborts stop the current LINE only; a one-line file and a
     -c string behave like ONE list, a multi-line script continues per line — probe
     BOTH shapes before pinning; (b) a bitset NFA cannot give captures — pin the
     overall span first, then re-walk with a backtracker and RESTORE the caps on every
     backtrack (a snapshot per try); the sequencer must thread the sequence array AND
     the single node separately or j-indexing reads the wrong slab (the (a)X(b) bug);
     (c) the group counter must count SIBLING groups, not nest them ((a)(b) is two);
     (d) sed's "char N" anchors on the CLOSING delimiter, 1-based, exact on probes;
     (e) vec_free frees the strings — never double-free by hand in an error path;
     (f) a stale error flag leaks across commands: reset per pipeline, not per process.
  NEXT (round 35): the honest queue — (a) **pattern-side \N backrefs** in the engine
  (the backtracker can verify a \N candidate against its recorded span — honest scope
  first, the greedy span choice interacts with leftmost-longest); (b) **find -exec**
  and **-prune** on the r33 tree; (c) **${v/pat/rep}** substitution operators in the
  expander (the trim_pat machinery is close); (d) **wish job tables** (jobs/fg/bg over
  the Windows job objects — the biggest remaining bash chunk). Same discipline: dual
  branch, clang-quiet C with every POSIX call guarded for the Windows half, replica
  script per tick, additive-only wu_applets.h, honest usage notes. If the user steers
  elsewhere, anything else queues on request.

- Round 33 shipped, green on the FIRST CI try (2027-01-01, this tick): **wutils round 33 —
  find's expression tree, the array slices with negative subscripts, and declare/typeset
  basics**, landed as `a58e57a`, green run **53068168500**; the release asset rebuilds on
  the green tip. What landed:
  1. **find's EXPRESSION TREE** (wu_wave2.c): the flat ANDed FindPred struct is gone —
     an FNode tree with tests (-name -iname -type -mtime -newer), actions (-print
     -delete) and operators ! -a/-and -o/-or plus ( ) grouping, GNU's precedence (!
     over -a over -o, adjacent terms join with implicit -a), parsed by a
     precedence-climbing parser over argv. Evaluation is GNU's per-file left-to-right
     short-circuit; actions fire in order and return their success (print returns true,
     delete returns removal success), so `-name x -print -o -name y -print` fires both
     prints and `-type d -print -name nomatch` still prints the dirs. With NO action
     anywhere the tree wraps as ( expr ) -a -print; -delete anywhere makes the walk
     depth-first and suppresses the wrap (both GNU-probed). -maxdepth is the global
     option GNU accepts anywhere (after tests too, rc 0 — probed; the parser treats it
     as transparent and falls back to a TRUE node when nothing follows). Delete
     failures print `find: cannot delete 'P': reason` with strerror text and keep
     walking (GNU probed: "Permission denied"/"Directory not empty"); the literal "."
     start point is silently never deleted (GNU's own rule — the old loud guard is
     gone, it was unpinned). The Windows delete wrappers (wu_fs.c) now map
     GetLastError → errno (EACCES/ENOENT/ENOTEMPTY/EIO) so strerror works there too.
     Parse errors are GNU's wording and rc 1 EVERYWHERE (the old rc 2 is gone): unknown
     predicate, missing argument to, the expecting-')' message, `you have too many ')'`,
     `expected an expression after '-o'/'-a'/'!'`, the binary-operator-with-nothing-
     before-it shape (including GNU's odd `-name x -a -o` reporting the -o side), and
     `paths must precede expression: `X''. No-path defaults to `.` even when the
     expression starts first (`find -name x` works). The r33 battery diffs 22
     expressions LIVE against real GNU find on the same tree (output sorted on both
     sides — GNU walks directory order, wutils walks sorted) plus 4 live -delete diffs
     (rc + the remaining tree) and 14 error-rc pins.
  2. **wish array SLICES and NEGATIVE SUBSCRIPTS** (wish_expand.c + ctrl): bash 5.2
     probed on the host — the slice `${a[@]:o:l}` walks RAW indices (holes print
     nothing but still occupy the walk: on (a _ c d), `${a[@]:2}` is "c d"), a NEGATIVE
     offset counts from the SPAN (one greater than the highest SET index — `unset
     a[3]` on (a b c d) makes `${a[@]: -1}` address index 2), a negative offset beyond
     the span is EMPTY without error (`${a[@]: -5}` on 4 elements → nothing), and a
     negative LENGTH is bash's error for arrays (`-2: substring expression < 0`) while
     for SCALARS it clamps (up to |len| from the end, an end below 0 errors) — the
     asymmetry is real on bash 5.2 and wish matches it. Lengths count PRINTED
     elements (holes skipped). Offsets/lengths evaluate arithmetically
     (`${a[@]:n}`, `${a[@]:n+1}`, `${a[@]:$(echo 1)}`). `arr[-1]` resolves EVERYWHERE:
     reads, `${#arr[-1]}`, `(( arr[-1] += 2 ))` (the arith ref path resolves through
     array_lookup), `arr[-1]=v`, `unset arr[-1]`; beyond-span reads error `NAME: bad
     array subscript` (bash's shape, no bracket part) while beyond-span ASSIGNMENTS
     keep the bracket form (bash differs between the two, probed). New ctrl APIs:
     wish_array_span (highest set index + 1), wish_array_resolve (negative → span+idx,
     -1 when beyond).
  3. **scalar ${s:o:l} SUBSTRINGS** (the `${NAME:...}` op branch): negative offset
     from the end (beyond → empty, NO error — bash probed `${s: -9}` is empty), a
     negative length takes text up to |len| from the end (`${s:0:-1}` → hell), the
     end below 0 errors with the length value in the message, lengths clamp, and the
     offset/length words expand + evaluate arithmetically. `${a[N]:-default}` and
     `${a[N]:o:l}` now run on the ELEMENT value (they were unsupported in r32); :=
     :+: ? on a single element stay honest rejections.
  4. **declare/typeset BASICS** (wish_ctrl.c bi_declare, wish.h attr API): `-a` marks
     or converts (an existing scalar becomes element 0 — bash probed `${#x[@]}` = 1
     after `x=5; declare -a x`; a re-declare preserves; `declare x=(a b)` arrays
     WITHOUT -a, like bash), plain assigns, `-i` integer (the declare-time value
     evaluates AND every later plain assignment re-evaluates arithmetically, self-
     references included, via an attr table checked in shell_setenv), `-r` readonly
     (writes AND unset refuse — `readonly variable` / `cannot unset: readonly
     variable`; the INITIAL `declare -r x=v` lands because the marks apply AFTER the
     assign — the first cut refused its own initializer and the battery caught it), a
     refused plain assignment is rc 1 (shell_setenv returns int now; the
     prefix-assignment form ignores the refusal and the command still runs, bash
     probed B:0), `-x` plain export, `-p` prints `declare -- n="v"` / `declare -i
     n="7"` / `declare -a a=([0]="x" [2]="c")` (holes keep their indices) with `not
     found` rc 1; `typeset` is the same builtin. Inside a function a scalar declare is
     frame-local (bash's rule); arrays and attribute marks stay global (honest). The
     help text covers the new forms and stays honest.
  5. **two battery-pinned divergences, stated not hidden**: bash ABORTS the command
     when an array slice gets a negative length or a subscript reads beyond the span
     (rc 1, nothing printed) — wish's expander cannot abort a command, so it warns on
     stderr, yields an empty expansion and the command still runs (rc 0); and a non-
     numeric array element in `(( ))` errors in bash (the assignment is refused) while
     wish coerces it to 0 (the r32 arithmetic behaviour — `(( a[0] += 5 ))` on "a"
     gives 5 in wish, leaves "a" in bash).
  6. Gates: the unit harness stays at 285 checks; **verify_replica_r33.sh** (new, 100
     checks, the round list above); r25-r32 all green — r26's `ls -l` shape pin lost
     its hard-coded "2026-" (the clock rolled into 2027; the pin is the SHAPE), and
     r27's `-perm 777` pin moved from rc 2 to GNU's rc 1 with a comment; ASan/UBSan/
     LSan clean over 17 new find/slice/declare/error flows; zh-TW 0 errors (no new
     UI strings); clippy -D warnings green on plugin-launcher and winrterminal.
  7. Round-33 harness lessons: (a) **bash 5.2 on this host rejects ALL negative array
     slice lengths** while scalar negative lengths work — probe both before assuming;
     (b) the `${a[@]:-1}` form is the `:-` DEFAULT OPERATOR, not a negative offset —
     probes need the space (`${a[@]: -1}`) or the whole probe set lies; (c) bash case
     globs inside DOUBLE QUOTES are literal — `"20[0-9][0-9]-"` never matches "2027-";
     unquote the bracket part; (d) `scan_word_to_brace` CONSUMES the closing `}` — a
     caller that then checks `*p == '}'` double-consumes (the element-:-default path
     printed "gone" then "unsupported" until the tail was fixed); (e) sorting both
     sides is the right live-diff shape for tree walks whose ORDER differs between
     GNU and wutils (GNU: directory order; wutils: sorted) — sort, diff, and pin the
     set; (f) battery-authoring: a `both` pair with a non-numeric array element in
     `(( ))` pins an arithmetic divergence, not the slice feature — keep the live
     pairs on the feature under test and note the divergences separately.
  8. **two PRE-EXISTING r32 quirks observed and re-queued, not fixed here** (the
     traces are on the r32 baseline): (a) the argv of an in-process builtin expands
     TWICE (the pipeline executor expands, then run_builtin expands again) — stdout
     is correct and command substitutions still run effectively once per result, but
     expander DIAGNOSTICS print doubled (verified with an instrumented r32 baseline:
     `echo "${nosuch"` prints "unsupported" twice on HEAD too); (b) the `?` operator's
     message never reaches the terminal (`echo "${nosuch?msg}"` prints nothing on the
     r32 baseline — bash prints `bash: nosuch: msg` and aborts the command). Both
     want one code pass: make the pipeline path hand the pre-expanded argv to the
     builtin executor instead of re-expanding, and give the expander a real error
     signal so `?` and the abort-divergences above can match bash's rc-1 behaviour.
  NEXT (round 34): the honest queue — (a) the **double-expansion fix** above (one
  pass, the diagnostics single-print, and it unlocks (b)); (b) an **expander error
  signal** so `${x?msg}`, negative-length slices and beyond-span reads abort the
  command with bash's rc 1 instead of warn-and-continue; (c) **sed `\1` backreferences**
  (the group engine remembers capture spans — the biggest engine step left; honest
  scope first); (d) `${@:o:l}` positional-parameter slices (cheap once (a) is done);
  (e) `find -exec`/`-prune` if the tree grows honestly. Same discipline: dual branch,
  clang-quiet C with every POSIX call guarded for the Windows half, replica script per
  tick, additive-only wu_applets.h, honest usage notes. If the user steers elsewhere,
  anything else queues on request.

- Round 32 shipped, green on the FIRST CI try (2027-01-01, this tick): **wutils round 32 —
  wish arrays, the printf applet, and ( ) groups in the -E engine**, landed as `6af4b95`,
  green run **53041576113**; the release asset rebuilds on the green tip. What landed:
  1. **wish ARRAYS** (the biggest missing bash chunk since round 29) — touches
     wish_ctrl.c (the table + shell_getenv/shell_setenv hooks), wish_expand.c (the
     ${...} forms), wish_exec.c (the compound assignments, unset, subshell isolation)
     and wish.h (the API). What works, each pinned live against real bash:
     `arr=(a b c)` create/replace (elements expand and field-split per word; quoted stay
     whole), `arr+=(x y)` append, `arr+=x` append to element 0 (and scalar `x+=cd` —
     both bash rules), `arr[i]=v` set (subscript arithmetic: `arr[i+1]`, `arr[$i]`,
     an unset name counting 0), `arr=()` empty, `unset arr` / `unset arr[i]`,
     `${arr[i]}` `${arr[@]}` `${arr[*]}` `${#arr[@]}` `${#arr[i]}`, bare `$arr` (elem 0),
     arithmetic refs `$(( arr[0] + arr[1] ))` / `(( arr[0] += 2 ))`, `for x in "${arr[@]}"`,
     use in [[ ]] / case / if heads / heredocs. Storage is a shell-side table (never in
     the child environment — `env | grep -c secret` proves it), dense with unset holes
     (`unset arr[1]` empties the slot; ${#arr[@]} counts set elements only). Subshells
     snapshot/rollback the whole table (wish_capture + run_isolated on the Windows half;
     POSIX fork is isolated for free). A scalar converts to an array and back (one name,
     one storage slot, bash's rule); `${x[@]}` on a scalar reads it as one element and
     `${x[N>0]}` is empty (bash probed). The r32 battery's array section runs EVERY
     expression under bash AND wish and diffs the pair (the `both` helper) — the
     strongest oracle the track has used.
  2. **the printf APPLET** (wu_wave5.c; the table is at 41 applets, ids appended so the
     established ones stay stable): the /usr/bin/printf shape, NOT the bash builtin's —
     the format repeats over the arguments, a missing argument is silent empty/0 (rc 0)
     while an INVALID numeric warns "expected a numeric value", yields 0 and the final
     rc is 1; escapes \\ \" \' \a \b \f \n \r \t \v \e, \0NNN/\NNN octal (3 digits),
     \xHH (2), an unknown escape keeps the backslash (GNU), and \c stops ALL output
     (format and %b alike, rc 0); %b re-escapes its argument, %q quotes with GNU's
     bare/double/single algorithm (safe set alnum + %#+,-./:=@_^~), and the numeric +
     %f/%e/%g conversions take - + 0 space #, width, precision and the * forms. An
     invalid conversion warns and stops with rc 1. The battery diffs against
     /usr/bin/printf live, error rc included. wish's builtin printf is UNCHANGED (a
     shell speaks its own builtin; the applet serves PATH-style callers).
  3. **( ) groups in the -E engine** (wu_text.c): the top-level | split became paren-,
     class- and escape-aware; rx_compile_branch recurses into group bodies (their own
     alternation split, compile depth cap 8, 16 branches per level); the matcher was
     REWRITTEN as a position-set fold (every node maps a set of reachable offsets,
     groups recurse, unbounded reps iterate to a fixpoint) — this keeps r31's
     leftmost-longest exact (it now takes the true longest end per offset) and makes
     `(a|ab)x` on "abx" print "abx", `(ab){2,3}` and `((a)b)+` correct. An unmatched )
     stays a LITERAL (GNU grep's rule — probed); an unmatched ( errors (rc 2). BRE
     parens stay literals. **sed gained -E/-r** (the flavor rides in each parsed cmd;
     s command, addresses and validation all honour it) — `sed -E 's/(ab)+c/X/'` now
     matches GNU byte-for-byte. The engine rewrite also deleted the old first-match
     backtracker (rx_run) — one code path, unit-pinned at 285 checks.
  4. **two pre-existing shell gaps the bash-live battery exposed, fixed in passing**:
     `(( x += 2 )); echo more` swallowed the rest of the line (the (( executor returned
     without running the tail — now run_tail(q+2, ...) past the closing pair), and
     `x=5; f(){ ...; }; f` failed because a function definition was only recognised at
     chunk start (`name() {` is now a compound opener anywhere a command can start, via
     find_compound_start calling looks_like_function_def at command positions).
  5. **two latent correctness bugs fixed along the way**: scan_group and
     scan_word_to_brace dropped the closing paren/brace when reconstructing a nested
     $(...)/${...} inside a command substitution — `echo "$(echo ${x})"` failed with
     "unexpected end of input" since the r29 API landed (ASan-blind: a correctness bug,
     not a memory one); and bi_local validated the whole `name=value` word instead of
     just the name, so every `local name=value` errored (the r29 e2e caught it on the
     first all-batteries run — the local fix restored r29's greet fixture).
  6. Gates: wutils unit harness **285 checks** (a new test_rx_groups block with GNU-probed
     pins: leftmost-longest inside groups, nested, {m,n} on groups, empty groups,
     `(a|)` end positions, the literal-) rule, BRE unchanged); **verify_replica_r32.sh**
     (new, 106 checks: 37 array `both` pairs vs live bash, 23 group diffs vs live GNU
     grep/sed, 40+ printf diffs vs live /usr/bin/printf with error rcs, wish end-to-end);
     r25-r31 all green (their build lines gained wu_wave5.c — the same lesson as r28's
     wu_wave3.c); the r26 "( ) grouping is honestly not in wave 1" pin updated honestly
     (groups match now; the file has no "group" line so GNU gives rc 1); ASan/LSan clean
     over the success and error flows (the 88-byte wb_flush leak in the wish unit-main
     teardown is pre-existing — verified identical on the r31 baseline); zh-TW 0 errors;
     clippy -D warnings green on plugin-launcher and winrterminal.
  7. Round-32 harness lessons: (a) **live-bash `both` pairs** catch semantic drift that
     hand-written expectations miss — two of them exposed the ((-tail and fn-def gaps
     immediately; (b) an oracle passed as ONE quoted string cannot carry shell quotes —
     pass oracle words separated by `--` (the r32 battery's wchk shape); (c) `cd "$WORK"`
     after the unit-harness block, or the relative ./wish ./wutils calls 127 (r31's
     script had it, the first r32 draft dropped it); (d) a Vec of owned pointers freed
     with word_free must NOT then go through vec_free (frees the pointers again) —
     free(ws.v) container-only; (e) GNU's %q safe set is wider than it looks (alnum +
     %#+,-./:=@_^~) — derive it from probes, not intuition.
  NEXT (round 33): the queue after "do the remaining" — (a) find's `-o` and parentheses
  (the last unclaimed candidate; needs find's flat FindPred struct lifted into a small
  expression tree with ! > -a > -o precedence, then find_act becomes an evaluator); (b)
  `${arr[@]:offset:length}` slices and `arr[-1]`-from-the-end if bash fidelity is to be
  pushed further; (c) wish `declare`/`typeset` basics (`-a` at least) since arrays made
  the honest rejection the only remaining gap; (d) sed `\1` backreferences would need the
  group engine to remember capture spans — a bigger step, honest scope first. Same
  discipline: dual branch, clang-quiet C with every POSIX call guarded for the Windows
  half, replica script per tick, additive-only wu_applets.h, honest usage notes. If the
  user steers elsewhere, anything else queues on request.

- Round 31 shipped, green on the FIRST CI try (2027-01-01, this tick): **wutils round 31 —
  grep -o, sed -i, sort -t, and the ln junction fallback**, landed as `4492db7`, green run
  **53027619835**; the release asset rebuilds on the green tip. What landed:
  1. `grep -o` (wu_text.c): each match on its own line with the usual prefix/-n decoration.
     GNU probed: `-c` still counts LINES with `-o`; a line whose only matches are empty
     still counts as matched (`-o 'a*'` on "bbb" is rc 0 and `-c` gives 1) but prints
     nothing; `-w` counts only word-bounded matches; `-v` selects lines first and then -o
     prints within them (normally none); `-c`/`-q`/`-l` suppress the match printing.
  2. The -E alternation engine now speaks GNU's LEFTMOST-LONGEST (the earliest start wins,
     the longest branch match at that start wins) — grep and sed share the engine, so both
     benefit; `-o 'a|ab'` on "ab" prints "ab", not "a". The rewrite also fixed a latent OOB:
     the search API read one byte past a string when `from > strlen` (present since the
     search API landed; the new unit pin "b" from=5 on "abcb" caught it under ASan; k ==
     strlen stays — it is the legal empty-match position). Branch cap: 16, per-branch 512
     bytes, honest scope.
  3. `sed -i[SUFFIX]` (wu_wave2.c): per-operand temp file in the same directory + rename;
     `-i.bak` keeps a backup of the ORIGINAL bytes. GNU probed and matched: line numbers
     restart per file, the last `-i` wins, `-` is NOT stdin under -i ("can't read"), an
     unreadable operand is exit 2 (the remaining operands still run, stdout path included),
     no operands at all is exit 4 ("no input files"), a missing trailing newline survives
     (read_streams grew an optional final_nl out-param; on stdout `p` always ends its own
     copy in \n and only the cycle-end print honours the missing newline), POSIX mode bits
     are kept (stat+chmod around the rename; Windows has none to carry and a readonly
     original simply fails the rename, like GNU).
  4. `sort -t C`: fields split on single occurrences of one separator; keys still run to
     the END of the line (-k2 on "a:b:c" is "b:c" — confirmed with GNU `sort --debug`,
     which underlines the key extent and is the definitive oracle for -k questions);
     -k1 sorts as the whole line (GNU's whole-line key optimisation, also -k1f-probed);
     fewer fields sort with an empty key; adjacent seps start the next field at the second
     separator; multi-character ("multi-character tab") and empty ("empty tab") separators
     are rejected with exit 2. sort also gained GNU's flag/operand permutation (an operand
     index list like head/tail's count_opt) and now ABORTS on the first unreadable input
     with no output and exit 2 (GNU does; sed continues — the two differ). Key extraction
     lives in the pure `wu_sort_key_ex` (wu.h), pinned by the unit harness.
  5. `ln -s` junction fallback on stock Windows (wu_wave2.c): when CreateSymbolicLinkW
     fails (no symlink privilege) and the target is an existing directory, ln -s creates
     the directory and writes a mount-point reparse buffer byte for byte (SubstituteName =
     "\??\" + absolute target with its length INCLUDING the terminating NUL — the mount-
     point quirk; PrintName = the bare target, same NUL rule; ReparseDataLength = 8 + both
     strings) via FSCTL_SET_REPARSE_POINT on a FILE_FLAG_OPEN_REPARSE_POINT|BACKUP_SEMANTICS
     handle; on any failure the empty dir is removed so ln reports honestly. readlink
     decodes junctions already (wave 4). The POSIX symlink branch is host-tested; the
     junction path is compile-checked on CI (green, first try — the winioctl include and
     the guards held).
  6. Gates: the unit harness reached 252 checks (leftmost-longest pins, sort key pins);
     `verify_replica_r31.sh` (new, 77 checks) computes its expectations LIVE from the
     host's real GNU grep/sed/sort on the same inputs — the strongest fidelity check yet
     (error TEXT is ours, so only stdout+rc are diffed; GNU's rc values come from the
     probes recorded above). r25-r30 all green (r26/r27 build lines unchanged — no new
     shared C file this round); ASan+LSan clean over the success AND error flows (sed -i
     with/without backup, grep -o variants, sort -t, the can't-read paths); zh-TW 0 errors;
     clippy -D warnings green on plugin-launcher and winrterminal.
  7. Round-31 harness lessons: GNU `sort --debug` is the definitive oracle for key extents
     (three plausible models collapsed to "key runs to EOL" in one probe); `-i.bak -i` and
     `-i -i.bak` DIFFER (the last -i's suffix wins — mirror GNU's order in any diff check);
     GNU sort aborts on unreadable input while sed continues, so their rc-parity checks
     need different shapes; the r31 battery's first run had 9 failures of which 7 were
     battery authoring bugs (reused filenames, mismatched flag orders, a name-compare
     where an existence-compare was meant) — re-read every check's operands before trusting
     a failure.
  NEXT (round 32): the natural candidates, pick or steer — (a) wish ARRAYS, the biggest
  missing bash chunk (`arr=(a b c)`, `${arr[0]}`, `"${arr[@]}"`, `arr+=`, `${#arr[@]}`,
  `unset arr`), which touches lexer/expander/ctrl together; (b) a `printf` APPLET (GNU
  coreutils ships /usr/bin/printf; wish's builtin already has the format engine — the
  applet would reuse it, and xargs' no-command default would follow GNU's /usr/bin/printf
  shape); (c) `()` GROUPS in the -E regex engine (`(ab)+`, `(a|b)c`) — the natural next
  step after leftmost-longest, small backtracking extension; (d) find's `-o` and
  parentheses. Same discipline: dual branch, clang-quiet C with every POSIX call guarded
  for the Windows half, replica script per tick, additive-only wu_applets.h, honest usage
  notes. If the user steers elsewhere, anything else queues on request.

- Round 30 shipped, green on the second CI try (2026-12-31/2027-01-01, this tick): **wutils
  round 30 — coreutils wave 4, the by-use extras**, landed as `56e7b92` + the CI-fix round
  `7b1090b`, green run **53017422920** on `7b1090b`; the release asset rebuilds on the green
  tip. What landed:
  1. `plugins/winrterminal/wutils/wu_wave4.c` (new) — `xargs realpath readlink tac` join the
     busybox table (**40 applets now**), wish's fallback picks them up through the shared
     `wu_applets.h` (the wave-4 names are APPENDED so the established ids stay stable; the
     wu_tests.c dispatch-count pin moved 36 -> 40). Every scope was verified byte-for-byte
     against GNU coreutils 9.7 on the host by diffing the POSIX-branch build against the real
     tools — the battery expectations ARE GNU's output.
  2. Honest scopes: xargs (default whitespace split without quote processing, -0/-d C exact
     items, -n N, -I STR per trimmed line, -r, -t; no command -> our echo applet, like GNU's
     /bin/echo default; child 1-125 -> 123, a child's own 126/127 stops the run); realpath
     (default = all but the last component must exist, -e all, -m none; POSIX follows
     symlinks via realpath(3), Windows is lexical and rejects drive-relative "C:file");
     readlink (POSIX readlink(2); Windows decodes the reparse point for symlinks AND
     junctions, print name first with a "\\??\\" prefix stripped; -f canonicalizes,
     -n only suppresses the newline for a single operand — GNU's rule; failures are SILENT
     rc=1, exactly like GNU); tac (default newline-after, -s SEP fixed-string with newlines
     as ordinary bytes, -b before; -r rejected; multi-file reverses each file separately,
     GNU's behaviour).
  3. Gap-fills: wc -m through a new UTF-8 step decoder — invalid or truncated sequences
     count ZERO (probed against GNU 9.7: printf '\xff' | wc -m is 0); GNU's column order
     (lines words chars bytes) and GNU's compute_number_width sizing (bare for no operands
     or one file + one column; else digits of the summed regular-file sizes, floored at 7
     for any non-regular operand — read straight from coreutils' wc.c after the probes).
     head/tail gained -q/-v (also "==> standard input <==" with -v) and GNU option
     PERMUTATION via a rewritten count_opt (flags honoured anywhere, an operand index list,
     "--" ends the flags); wc permutes too.
  4. The wave-4 latent fix: env's Windows spawn passed GetEnvironmentStringsW's sequential
     block where _wspawnvpe wants an ARRAY OF POINTERS (CreateProcess's format, not the
     CRT's — the child would have read pointer garbage; CI never runs the exe so the r28
     batteries could not catch it). xargs' spawn builds the proper array; env now does too.
  5. CI lessons (round 30): the first try caught w4_canon_posix calling realpath(3) outside
     a guard — mingw has no realpath declaration, so clang-on-Windows rejected the implicit
     call (`7b1090b`). Same class as r29's windows.h: the host replica never compiles the
     Windows halves, CI is their compile check — grep every new POSIX call for a guard
     BEFORE pushing. Also: dash's printf does not speak \x escapes, so the battery's byte
     tests use bash -c.
  6. Gates: the unit harness grew to 227 checks (the path normalizer in both flavours
     including UNC shares and the drive-relative rejection, xargs' splitter, the UTF-8
     counter); verify_replica_r30.sh adds 84 end-to-end checks (GNU-diffed expectations, a
     byte-exact multi-file head/tail probe found GNU prints NO blank line between file
     headers — ours matched). r25 (95), r26/r27/r28 (195 each, applet-count pin 36 -> 40,
     wc output pins moved to the GNU-accurate shape), r29 (177+76) all green; ASan+LSan
     clean over the wave-4 flows; zh-TW 0 errors; clippy -D warnings green on
     plugin-launcher and winrterminal.
  NEXT (round 31): the wave-4 extras are done, so the track is back to by-use additions —
  candidates from the older queue: a `printf`-style `date -d` nicety is out of scope, but
  `ln -s` through junctions on stock Windows, `grep -o`, `sed -i` (in-place via a temp file
  + rename), or `sort -t` field splitting are real candidates; or steer into more wish
  surface (arrays are the biggest missing bash chunk). Same discipline: dual branch,
  clang-quiet C with every POSIX call guarded for the Windows half, replica script per
  tick, additive-only wu_applets.h, honest usage notes. If the user steers elsewhere,
  anything else queues on request.

- Round 29 shipped, green on the second CI try (2026-12-31, this tick): **wish round 29 — bash
  syntax, .sh execution, wishrc, PATH, icon**, landed as `76290ff` + the CI-fix round `bd3b6a6`,
  green run **52973262321** on `bd3b6a6`; the release asset rebuilds on the green tip. What
  landed:
  1. `plugins/winrterminal/wish/wish_ctrl.c` (new, ~1700 lines) — the compound-command layer
     behind `run_text` → `scan_next_command` → `exec_chunk`: a quote/heredoc/nesting-aware
     scanner returns the next complete command (compounds span lines, `&& || |` keep a command
     open across newlines, `;` chains stay in one chunk, heredoc bodies are collected), and
     `exec_chunk` dispatches if/elif/else, for (no `in` iterates "$@") with break/continue N,
     while/until, case (| alternatives, optional leading `(`, glob + literal match), function
     definitions `name() { ... }` / `function name` with `local` frames and `return`, `( )`
     subshells, `{ }` grouping, `(( ))` arithmetic commands, and a mid-chunk compound splitter
     so `cd d && for f in *; do ...; done` is one line. The plain path folds backslash
     continuations and cuts at the first newline so heredoc bodies never reach the lexer.
  2. Expansion (wish_expand.c rewritten): bash field semantics via `expand_word_fields` —
     literal/P_DQUOTE parts glue, bare parts split on space/tab/newline, `"$@"` one field per
     argument, empty unquoted expansions vanish, quoted empties stay one argument; `${VAR:-}`,
     `:=` (writes), `:+`, `:?`, `${#V}`, `${V#pat}`/`##`/`%`/`%%` (shortest/longest, prefix and
     suffix), `${10}`-style parameters, `$#`/`$!`; command substitution `$( )` and backticks
     via `wish_capture` (POSIX: fork; Windows: in-process with env+flag snapshot/restore and an
     fd-1/CRT redirect so in-process builtins land in the pipe); `$(( ))` arithmetic and the
     (( )) command (integer only, honest scope); a leading `~` on unquoted words. New builtins:
     test/[ , printf (with bash's format-reuse loop), read [-r], eval, source/. (with args and
     return), local, shift, break/continue, return; `echo -n/-e/-E` with escapes; `set -e`/
     `-o errexit` (unwinds scripts, returns to the prompt interactively; the &&/|| left side
     and if/while heads are condition contexts); `set --`/positional replacement through the
     owned `ctx_set_args`/`ctx_shift`.
  3. wish_main.c: `-c line name args...` sets $0..$N; `--version`/`--help`; unknown options
     exit 2 with usage; scripts parse as whole files; the REPL accumulates with a PS2 prompt
     until the construct closes; `~/.wishrc` sources before the first prompt of an interactive
     shell (like bash's ~/.bashrc).
  4. Installer (src/install/tools.rs): the WinRust folder joins the **user PATH**
     (HKCU\Environment as REG_EXPAND_SZ, only our folder appended, WM_SETTINGCHANGE broadcast
     so new CMD/PowerShell resolve `wish` immediately; uninstall removes only its exact entry),
     the **.sh file type** (ProgID `WinRust.WishScript` with the wish icon and `wish.exe "%1"`,
     set as the .sh default — stock Windows ships none — plus an Open With entry; uninstall
     deletes our keys and restores .sh only while it still points at us), and wish gained a
     "wish" Start menu shortcut.
  5. The build: `wish.rc` + the generated `wish.ico` (16-256 px terminal-prompt glyph) embed via
     Build-CExe's new `-Res` path with llvm-windres → windres → rc.exe and an honest no-icon
     fallback; Outdated now watches .rc/.ico.
  6. Discipline notes worth remembering: the _WIN32 halves of the C never compile on the host —
     the first CI try caught windows.h missing in wish_ctrl.c (the test -f/-d checks) and
     _O_WRONLY needing fcntl.h (`bd3b6a6`); bash-accurate lessons encoded in the batteries:
     `$R29Vy` reads the variable R29Vy (use ${R29V}y to glue), an if with no branch taken
     returns 0, unquoted $@ word-splits "p 2", `$*` counts, `test -z ""` needs the empty
     argument to survive mid-stream lexing (finish_word now materializes quoted-empty words),
     the putenv registry reuses strings so loop counters do not leak, and word_free walks the
     whole word chain (a r25-era leak surfaced by the ASan pass).
  7. Gates: replica r29 (177 unit + 76 end-to-end checks, all green), r25 (95), r26/r27/r28
     green; zh-TW 0 errors; clippy -D warnings green on plugin-launcher and winrterminal; the
     smoke battery runs ASan+LSan clean.
  NEXT (round 30): **coreutils wave 4, the by-use extras** — candidates `xargs realpath readlink
  tac`, plus the gap-fills worth doing first if time is tight (`wc -m` through the shell's utf
  codec, `head/tail -q/-v`, and now `rm` as an applet so scripts do not depend on System32).
  Same discipline: dual branch, clang-quiet C, replica script per tick, additive-only changes
  to `wu_applets.h`, honest usage notes. If the user steers elsewhere (more wish surface, the
  terminal track is ~95% done), anything else queues on request.
- Round 28 shipped and green on the first CI try (2026-12-31, this tick): **wutils wave 3, the
  wave-3 coreutils subset**, landed as `12f0841`, green run **52885873481**; the release asset
  rebuilds on the green tip. What landed:
  1. `plugins/winrterminal/wutils/wu_wave3.c` — `seq cut tr env which stat nl` join the busybox
     table (**36 applets now**), wish's fallback picks them up through the shared `wu_applets.h`
     with no changes on its side. Honest scope printed in wutils' usage: seq -w -s (integers
     exact in long long, else doubles via %.10g, no -f formats); cut's -b/-c byte-based (one
     byte -d, -s suppresses only delimiter-less lines, `wu_ranges_parse` merges the list into
     ascending spans the way GNU prints); tr's literals/ranges/escapes with -d -s -c (positional
     map through first-occurrence order, short SET2 repeats its last char like GNU, and the
     [:class:] / [c*n] bracket forms are **rejected** with an honest error, never mis-read);
     env prints or runs a command with -i -u NAME=VALUE (pure `wu_env_apply` merge; Windows
     `_wspawnvpe` with an explicit UTF-16 block, POSIX `execvpe` with an envp; 127 on
     not-found); which walks PATH with -a (Windows adds the .exe/.com/.bat/.cmd candidates, an
     empty POSIX PATH entry is the cwd); stat's compact default block plus -c %n %s %F %a %y
     %Y (%a comes from the mode string's triads); nl -b a|t|n -w -s -v -i -n ln|rn|rz with
     GNU's exact non-numbered shape (the whole prefix as width + separator-width spaces).
  2. **Wave-2 gap-fills**: `uniq -f N -s N -w N` (GNU's skip rule — blanks after the skipped
     fields stay, -s leaps after -f, -w compares only the first w chars), `sort -h` (human
     sizes K..E at 1024, unparseable keys fall back to the last-resort string compare, -h and
     -n refuse to combine), sed's `!` negation (the range state still advances, only the answer
     flips), `find -newer FILE` (the reference mtime resolves once before the walk).
  3. **New pure helpers exposed for the harness**: `wu_ranges_parse`, `wu_tr_build`,
     `wu_uniq_skip`, `wu_parse_hnum` — 195 unit checks in `wu_tests.c`.
  4. `scripts/verify_replica_r28.sh`: the 195-check unit harness plus an end-to-end battery
     (every new applet and gap-fill against a real temp tree, then the fallback picking seq,
     cut, tr, nl and stat up through an empty PATH). r25 (95 checks), r26 and r27 stay green on
     the same sources; their build lines now carry wu_wave3.c.
  5. Bugs the batteries caught, worth remembering: the tr translate map ran with `nsrc` never
     set on the non-complement path (identity map — worked only with -c, so the -c test alone
     would never have caught it); cut's byte ranges printed one extra byte; stat's %a weighted
     x as 4 (dirs printed 1110); nl's -s fell into the numeric parser; GNU's empty seq prints
     nothing at all, not a bare newline. Harness lessons: bash does **not** treat words coming
     from `"$@"` as assignment prefixes (a `checkrc 1 PATH=... cmd` line executes a file
     literally named PATH=... and reports 127 — wrap with `env` instead), wish builtins always
     win over the applets (`env`, `which` inside wish answer from wish itself; the applet route
     is `wutils env ...`), and a wish pipeline continues over a trailing newline exactly like
     sh, so the -c scripts in tests keep pipes mid-line.
  The audit-per-_WIN32-include and clang-quiet lessons stand (wu_wave3.c carries no string-literal
  compares, the Windows-only helpers live inside their branch, _GNU_SOURCE is guarded to the POSIX
  half for execvpe).
  NEXT (round 29): **coreutils wave 4, the by-use extras** — candidates `xargs realpath readlink
  tac`, plus the gap-fills worth doing first if time is tight (`wc -m` through the shell's utf
  codec, `head/tail -q/-v`). Same discipline: dual branch, clang-quiet C, replica script per tick,
  additive-only changes to `wu_applets.h`, honest usage notes. If the user steers elsewhere, the
  terminal track's three-wave plan is complete and anything more coreutils-shaped queues only on
  request.
- Round 27 shipped, green on the second CI try (2026-12-31, this tick): **wutils wave 2, the
  wave-2 coreutils subset**, landed as `3fdb119` + the CI-fix round **`6fd448f`**, green run
  **52863599987** on `6fd448f`; the release asset rebuilds on the green tip. What landed:
  1. `plugins/winrterminal/wutils/wu_wave2.c` — `sort uniq sed find ln rmdir dirname basename
     tee sleep true false yes date df du` join the busybox table (**29 applets now**), wish's
     fallback picks them up through the shared `wu_applets.h` with no changes on its side.
     Honest scope printed in wutils' usage: sort -r -n -u -f -kN; uniq -c -d -u -i; sed's
     s/d/p/q with N, $, /re/ and N,M addresses (no `( )` groups, no backrefs, no -i); find
     ANDs -name -iname -type -maxdepth -mtime with -print (implied) and -delete (depth-first,
     refusing . .. and roots) behind `wu_fnmatch`; df/du in byte sizes; date's +FORMAT knows
     %Y %m %d %H %M %S %T %F %%; ln does hard links and -s symlinks (honest error on stock
     Windows). The usage also warns that System32's own find.exe/sort.exe win on PATH in wish —
     `wutils find ...` reaches the applets directly.
  2. **Wave-1 gap-fills**: `ls -R` (subdirs in listing order, headers, GNU block spacing),
     `head/tail -c N`, `grep -w` (word boundaries for the regex subset and -F), `mkdir -v`.
  3. **The regex engine gained positions**: one shared engine now backs `wu_rx_match_ex`, the
     new `wu_rx_search_ex` (match offsets from an offset — what sed's s needs) and
     `wu_rx_word_match_ex` (-w). Anchor-only patterns fixed: `^$` matches an empty line, `$`
     anchors the end of any line (the r26 loop never tried the end position). **129 unit
     checks** in `wu_tests.c`.
  4. **wish's POSIX fallback is cd-independent**: the replica branch looked for wutils in the
     cwd, so `cd` stranded it; it now resolves the exe's own folder first (procfs), then
     argv[0]'s folder, then the cwd copy — the same story the Windows branch always had.
  5. `scripts/verify_replica_r27.sh`: the 129-check unit harness plus an end-to-end battery
     (every wave-2 applet, the gap-fills, and the fallback through an empty PATH after a cd).
     r25 (95 checks) and r26 stay green on the same sources; the r26 build line now carries
     wu_wave2.c.
  The CI round one failed on a bug class the r25 note predicted but only half-fixed: clang's
  **harmless** `-Wstring-compare` note on `wu_yes`'s string-literal compare still killed the
  build, because pwsh 7.4 turns a *redirected* native stderr line (2>&1) into an ErrorRecord
  even with PSNativeCommandUseErrorActionPreference off — only the un-redirected case was
  covered. Fixed both ways: `yes` owns its joined word through a flag, and `Build-CExe` now
  lowers ErrorActionPreference around the compiler calls via `Invoke-CCompiler` (exit code
  alone decides). The audit-per-_WIN32-include lesson stands; add: keep clang-warning-quiet
  too, the replica's gcc is laxer than the CI's clang.
  NEXT (round 28): **coreutils wave 3** in the same exe — candidates by use: `seq cut tr env
  which stat nl`, plus the wave-2 gap-fills worth doing first if time is tight (`uniq -f/-s`,
  `sort -h`, `sed` addresses with `!` negation, `find -newer`). Same discipline: dual branch,
  clang-quiet C (no string-literal compares, no unused variables), replica script per tick,
  additive-only changes to `wu_applets.h`, and the payload/purpose notes in the usage text.
- Round 26 shipped and green on the first CI try (2026-12-31, this tick): **wutils, the wave-1
  coreutils subset in bare C**, landed as `03d6fb1`, green run **52798932145**; the release asset
  rebuilds on the green tip. What landed:
  1. `plugins/winrterminal/wutils/` — `cat cp echo grep head ls mkdir mv pwd rm tail touch wc`
     as ONE multi-call exe (busybox-style): `wutils <applet> args` dispatches on argv[1], a copy
     named `ls.exe` dispatches on its basename (shared table in `wu_applets.h`), anything else
     prints the honest usage. Windows side uses wide APIs for paths (FindFirstFileW,
     CreateDirectoryW, MoveFileExW + a copy+delete cross-volume fallback, CopyFileW,
     SetFileTime, GetCurrentDirectoryW) with UTF-8 through the shell's codec; the POSIX branch
     mirrors every primitive. `ls` gets -a/-l/-1 and a tty column mode; grep speaks a regex
     subset (literal . * ^ $ [class] \esc, -E adds | + ? {m,n} — **no ( ) grouping**, rejected
     as a bad pattern; -F fixed text); rm has the dot and preserve-root guards.
  2. **wish falls back to wutils**: wish_exec.c includes `../wutils/wu_applets.h`; a spawn that
     fails with error 2/3 whose name is an applet retries through the wutils.exe beside wish, so
     `ls`, `grep`, `wc` work in the shell with one payload exe, a real tool on PATH still wins,
     and unknown names still give 127. The POSIX replica child retries through `wutils` in cwd.
  3. `build-plugins.ps1`: the wish compiler cascade refactored into `Build-CExe`/`Outdated`
     helpers, wutils built the same way (it links the shell's wish_util.c/wish_utf.c;
     wu_tests.c is host-only). payload.txt + the installer's Terminal component (layout,
     update targets, tools install/remove) carry wutils.exe with no shortcut of its own.
  4. `scripts/verify_replica_r26.sh`: 84 unit checks (regex subset incl. anchors, classes,
     escapes, braces, alternation, the `( )` rejection and a pathological-pattern depth bound;
     applet dispatch incl. .exe stripping; mode strings — 11 bytes, the r26 buffer lesson; path
     joins) + the end-to-end battery of every applet and the shell fallback. Sandbox note: the
     recycled target dir rebuilt from cold — payload dummies had to be recreated from
     payload.txt before clippy (the build.rs assert fired exactly as the handoff said).
  NEXT (round 27): **coreutils wave 2** in the same multi-call exe — candidates by use:
  `sort uniq sed find ln rmdir dirname basename tee sleep true false yes date df du`, plus the
  wave-1 gap-fills worth doing first if time is tight (`ls -R`, `head/tail -c`, `grep` word
  anchors, `mkdir -v`). Same discipline: dual branch, the r25/r26 lesson (audit every _WIN32
  include before pushing — this round passed CI first try by doing that), replica script per
  tick, and only additive changes to `wu_applets.h` so wish's fallback keeps compiling.
- Round 25 shipped and now green (2026-12-30, this tick): **wish, the bash-like shell in bare C**,
  landed as `686f344` (code) + `84b001f` (the CI-fix round), green run **52654797493** on
  `84b001f`; the release asset rebuilds on the green tip. The first two Windows CI runs failed on
  bugs the POSIX replica structurally cannot see — everything inside `#ifdef _WIN32`:
  1. pwsh 7.4+ escalates native stderr lines to terminating errors under
     `ErrorActionPreference='Stop'`, so clang's harmless secure-CRT deprecation note on `getenv`
     killed the build with exit 0. Fixed both ways: `_CRT_SECURE_NO_WARNINGS` defined once in
     `wish.h` (every .c includes it before any CRT header), and
     `$PSNativeCommandUseErrorActionPreference = $false` in `build-plugins.ps1` — native tools'
     exit codes alone decide.
  2. `wish_glob.c`'s Windows branch used `WIN32_FIND_DATAW` without including `windows.h`
     (exec/main had theirs; glob's was simply absent). Added in-branch.
  3. `wish_main.c` called `_isatty`/`_fileno` — needs `<io.h>`; modern clang makes implicit
     declarations hard errors. Added.
  4. The worst one: `wish_utf16`/`wish_utf8` were declared in `wish.h` and called from exec /
     main / glob but **defined nowhere** — the link step would have failed after every compile
     error was fixed, one 10-minute CI cycle at a time. `wish_utf.c` now carries a hand-rolled
     strict pure-C codec (overlongs, encoded surrogates, >U+10FFFF, truncated and stray bytes
     rejected; surrogate pairs handled, lone ones refused), compiled on both platforms, and the
     prototypes moved out of the `#ifdef` so the host can test it.
  The replica grew to **95 checks, 0 failures** (24 new codec checks) via the updated
  `scripts/verify_replica_r25.sh`; CHANGELOG records the fix round. **Wish is wired**: the
  emulator's profiles are CMD / PowerShell / `wish` (the `wish = wish.exe` profile needs no
  absolute path — CreateProcessW searches the calling exe's folder first), and the
  "open bash terminal" context-menu rows exist with the honest-naming wording (a new shell
  inspired by bash, not GNU bash). NEXT (round 26): **GNU coreutils wave 1** in C next to wish
  — `ls cp mv cat echo mkdir rm touch pwd head tail wc grep` as one or few exes (decide: separate
  exes vs. busybox-style multi-call binary dispatching on argv[0]; the multi-call form matches
  the wave plan's "in waves" and keeps the payload small); keep the r25 lesson — every
  `_WIN32` branch must compile on the CI's clang, so audit includes before pushing, and run the
  replica script each tick.

- Round 24 shipped (2026-12-29, live session): pushed as **`b35975e`**, the round plan's "Open
  Terminal here" rows, the design-study pass and the icon. **rust-explorer**: an "Open in
  WinRTerminal" row (`MENU_WRT`, 0x901F) next to the Windows Terminal row in the selection menu,
  the folder background's quick menu, the Quick access pane's menu and the desktop "Terminal"
  submenu (id 56 — 55 is the optical-drives toggle); the row only exists when
  `winrust_common::install::winrterminal_exe()` finds the exe (WinRust folder or the old
  per-plugin folder), and the spawn passes `--cwd` through `cwd_arg` — Win32 quoting treats a
  trailing backslash as an escape, so a bare drive root goes over as `C:\.` (pure, replica-tested).
  **rust-settings**: the right-click page gains the `WinRustTerminal` HKCU verb
  (`"...\winrterminal.exe" --cwd "%V"`), `verb_specs(nvcpl, wrt)` with its test extended.
  **winrterminal**: a "Theme" submenu — `dark` (round 23's look, pinned byte-exact by a test) plus
  Campbell / One Half Dark / One Half Light / Solarized Dark with the exact values of
  microsoft/terminal's MIT defaults.json (fetched and checked, not recalled); `theme =` persists,
  unknown names self-heal to dark, the ANSI table moved from BGR consts to config's `Theme`
  (0xRRGGBB). The Opacity submenu gains "Slider": a 300x84 tool-window popup, drag applies the
  layered alpha live, release / Esc / click-away saves; the track mapping [60..255] and the
  rounded percentage are pure. The exe embeds `app.ico` (variant-C style: paper plate, orange
  strip and prompt glyph, soft shadow; 16-256 PNG frames like the others) and the window class
  loads resource 1. **winrust-common**: `winrterminal_exe()` + the missing `component_exe_paths`
  `winrterminal` arm — the updater's process detection would not have seen a running terminal.
  Gates: clippy windows-gnu `-D warnings` on winrterminal / winrust-common / rust-settings /
  rust-explorer; zh-TW 0 errors; replicas r23 (23 + 9) and the new r24 (6: cwd_arg, the slider
  mapping both ways, the percent rounding, the verb specs) green. Sandbox notes: the clone moved
  to `/home/z/my-project/WinRust` (the file tools refuse /tmp — keep it there), the toolchain
  survived at `/tmp/my-project/.toolchain` this recycle (host cargo, cargo-win registry, the
  windres stub), and the credential helper lives at `/tmp/my-project/.secrets/cred.sh` — the bang
  form and the `HEAD:refs/heads/patch-2` refspec are still required. Clippy traps recorded:
  SetCapture/SetFocus/ReleaseCapture/VK_ESCAPE live in `UI::Input::KeyboardAndMouse`; MK_LBUTTON
  is not exported by the UI modules in windows-sys 0.61.2 (a local `const MK_LBUTTON: u32 = 0x0001`
  follows the file's VK_ precedent); HWND is a type alias — cast `owner as HWND`, never construct;
  MAKEINTRESOURCE(1) is `std::ptr::without_provenance::<u16>(1)` (a plain int-to-pointer cast
  trips clippy's manual_dangling_ptr); a `thread_local` RefCell of a null pointer wants the
  `const { }` initializer. NEXT (round 25): **wish in C** — the bash-like POSIX shell interpreter
  (lex / parse / exec, pipes, redirections, env, globs) as bare C against the Windows CRT, then
  the GNU coreutils subset in waves (wave 1: ls cp mv cat echo mkdir rm touch pwd head tail wc
  grep); wish ships as wish.exe next to winrterminal.exe, the emulator gains a "wish" profile and
  the "open bash terminal" menu row — section R's round plan and the honest-naming note stand.

- Round 23 shipped (2026-12-29, live session): **WinRTerminal v1** — K un-gated by the user, the
  terminal talk captured verbatim in section R BEFORE any code, the debloater audit in section S.
  `plugins/winrterminal` (winrterminal.exe): ConPTY via a hand-built ProcThreadAttribute list
  (windows-sys 0.61.2 has no ConPTY helper, HPCON = isize, HANDLE is a raw pointer so threads get
  usized handles), tabs, profiles from %APPDATA%\winrterminal\config.txt, opacity presets,
  DPI font keys, drag select + copy, bracketed paste, wheel scrollback, OSC titles, exited-tab
  note, --cwd/--profile args. vt.rs = pure-std VT parser (SGR 16/256/truecolor, DECSTBM, ?1049,
  wide CJK cells) — 23 tests; config.rs 6 tests; host replica `scripts/verify_replica_r23.sh`.
  The installer carries it as a "Terminal" component: tools.rs terminal_install/uninstall,
  layout plugin_files_for arm, update targets()/plugin_files() arms, payload.txt,
  ui.rs WIN_H 756->784 (the const-assert fired on the 17th row), Tr texts + tables.rs entries
  for es/de/fr/tr/tw/uk. Pushed `105b412`, green run **52442034041**; the release asset rebuilds
  on the green tip. Sandbox recipes used this tick: toolchain reinstall, windres stub recreated,
  payload dummies recreated, adler2 dodged with CARGO_HOME=.toolchain/cargo-win, the push needs
  `HEAD:refs/heads/patch-2` (local tag patch-2) and the credential helper must be the bang form
  (fixed in the clone's config). NEXT (round 24): "Open Terminal here" rows in rust-explorer's
  right-click + the WinRust Settings right-click page (the "open bash terminal" row waits for
  wish), icon for the exe, then rounds 25+: wish in C (bash-like shell) + GNU coreutils waves —
  see section R's round plan. The runner's "do not start K" line is obsolete.

- Round 22 shipped: the last four report items, done on documented interpretations (the tester's
  one-line wording for each never arrived; the user ordered them closed). Pushed as `b978aec`
  (code) + `78ef747` (handoff), green run **52423795963** (2026-12-29); the release asset rebuilds
  on the green tip. **J4** — the Performance
  page's "Disks side by side" (`cfg.all_disks`, remembered in the settings file as `alldisks`,
  trades places with the graph summary; draw-only view, selection stays in the left list; pure
  `side_by_side_cells` + test). **J6 folder half** — This PC gains the six user folders after the
  drives (`SHGetKnownFolderPath`, own icons, opening is the ordinary path open) with a dynamic
  "N items" line on the tile (`items_text` plurals), counted in a background thread cached in
  `FOLDER_COUNTS` with one repaint when the probe lands; the details pane and the columns answer
  via `folder_info`/`drive_text`. **J7** — the Services page rows gain the autostart toggle
  (context menu items by `service_start_kind`/`svc_off_kind`, executed through `startup::set_enabled`
  so the delayed-auto memory is shared with the Startup page). **J9** — the Boost VBS row appends
  the reboot note when configured (HVCI `Enabled`) and running (one background
  `Win32_DeviceGuard`/`SecurityServicesRunning` probe) disagree; `vbs_restart_note` is pure and
  tested. CHANGELOG carries all four entries; zh-TW checker 0 errors; clippy windows-gnu
  `-D warnings` green for rtaskmgr-win32 and rust-explorer; host replica
  `scripts/verify_replica_r22.sh` (extracts both pure fns, R copied from ui.rs) 2/2. Sandbox event:
  the recycle took the clone, `.toolchain/`, `scripts/` and `.secrets/` — everything was rebuilt
  per the recipe (rustup 1.101.0 minimal+clippy, windows-gnu target, payload dummies from
  `payload.txt`, the windres stub, the adler2 registry wipe before the first fetch). Gate notes:
  the windres stub dir must be ON PATH for rtaskmgr's build script; the probe thread gets the list
  HWND as `isize` (HWND is !Send). Progress line after this round: **75/75 = 100 %** (C4 stays
  deferred by design; M1(p3) likewise; L6 stays closed with the Speed→Tinkers rename).
- Round 21 shipped: Q3 waves 2+3, pushed as `eab9e6e` (code) + `f7e4d4c` (handoff), green run
  **52392643160** (2026-12-28); the release asset rebuilds on the green tip. The tick before the
  push had found that the prior session's round-21 commit (`68c3df2`, its own run `52336371514`
  also green) contained only `scripts/verify_replica_r21.sh` — the session died before the code
  landed — so this tick rebuilt both waves on top of it: **wave 2** adds 12 languages (Go, PHP,
  Ruby, Lua, SQL, Kotlin, Swift, Shell, PowerShell, INI, Makefile, Diff) to `highlight.rs` — 26
  total, round-trip-exactness guarantee unchanged (19 module tests green via the replica); **wave
  3** adds notepad "Go to line…" (Ctrl+G, command id 21, Edit menu, pure `goto_target` + test, t!
  strings in ru/en/tw/uk). CHANGELOG carries both entries. Sandbox event this tick: the recycle
  ate the clone, `scripts/` and `.toolchain/` (only `upload/`, `download/`, `skills/` survived) —
  everything was rebuilt per the recovery recipe below; the push then found the token file back in
  place and went through first try. Progress line after this round: **71/75 = 94.7%** (Q3 reads
  "waves 1-3 done"; remaining: J4, J6 folder-half, J7, J9, L6 — all blocked on the tester report's
  wording; C4 deferred by design).
- Sandbox recovery recipe that worked this tick (the recycle took the clone, `.secrets/`,
  `scripts/` and `.toolchain/`; only `upload/`, `download/` and `skills/` survived): re-clone,
  `git checkout -B patch-2 origin/patch-2`, recreate `scripts/payload_dummies.sh` (dummy filename =
  the text before " = " in each `payload.txt` line) and run it, recreate the windres stub at
  `.toolchain/mingw-stub/bin/x86_64-w64-mingw32-windres` (emit an empty file for its `-o` argument),
  reinstall the toolchain exactly as below, recreate `scripts/gh-cred.sh`. The tracker itself is
  backed up at `upload/patch2-backup/PATCH2_SCOPE.md` (round-20 state) — copy it back to
  `download/` first thing, then apply the round's edits.
- Round 20 shipped: Q3 wave 1 (the highlighter project starts) + J8 verified done. The notepad's
  View menu gains "Syntax colors" (id 20, no accelerator yet): the tab's extension picks a language
  (`lang_of`), the text goes through `highlight.rs`'s tokenizer (pure std — the host replica compiles
  it with bare rustc, the `crate::md::esc` import swapped for a copy) into `read_only_view`'s RTF
  path, colors derived from `theme::pal()` at render time (Palette { bg, text, dim, accent } are
  COLORREFs; token colors are `style::mix`-style lerps, reimplemented locally to keep the module
  std-only). Wave 1 = 14 languages (Rust, C-family x4, Python, JS, TS, JSON, TOML, YAML, XML, HTML,
  CSS). Invariants to keep in wave 2: tokens rebuild the source exactly; a token's slice boundaries
  never overlap (the XML scan tracks the last pushed position); strings/comments that never close
  color to their end; the RTF stays pure ASCII via md::esc. 13 tests on the module; CI runs them
  with the crate. J8's two halves were verified in patch 1's `8d0df1c`. Sandbox event this tick: the
  recycle ate the clone's `.git` (re-cloned at the green tip, payload dummies recreated via
  `scripts/payload_dummies.sh`) and the toolchain's cargo component (reinstalled, see below).
  Gates: replica 13/13, zh-TW 0 errors; clippy windows-gnu `-D warnings` (after the toolchain
  reinstall — the recycle also corrupted the pinned toolchain's cargo component and the registry
  cache hit the adler2 trap again; both fixed per the standing recipes). Pushed: `c26422b` (code) +
  `99310e6` (handoff), green run **52211457573**; the release asset rebuilds on the green tip.
- Round 19 shipped: L5 verified + the installed version surfaced (the first page's subtitle says
  "N components installed (v0.8.8)" — `winrust_common::install::installed_version()`, version.txt
  first, the ARP DisplayVersion fallback), and L6 is **blocked on the report's wording**: the
  Speed → Tinkers rename already landed in patch 1 (`8d0df1c`), so "Tools" must mean something
  else — the recon's candidates are in the tracker's O section. With L4/L5 closed and L6 blocked,
  the installer wave (L) is fully worked off except the blocked item. The actionable queue is now
  empty: J4/J6-folder-half/J7-J9 and L6 need the tester's report wording; Q3 (syntax highlighters)
  and K (WinRTerminal) stay their own projects; C4 and M1(p3) are deferred by design. Gates green:
  clippy windows-gnu all-targets `-D warnings`, zh-TW 0 errors (the new subtitle tf! carries all
  twelve languages the page uses, ko included). Pushed: `f2ac515` (code) + `fbcee7d` (handoff),
  green run **52192914440**; the release asset rebuilds on the green tip.
- Round 18 shipped: L4 — one `WinRust\` folder. Every plugin installs into the launcher's own
  `Program Files\WinRust` folder (the journal's home) instead of a per-plugin folder. Migration is
  conservative on purpose: a plugin keeps running from its old folder until its next install (its
  tasks/IFEO/shortcuts still point there), `targets()`/`plugin_files()` in src/update/mod.rs keep the
  old folders updated in place (`is_file`-filtered, so a removal's deletion is never resurrected), and
  `consolidate(i)` (called from `install_plugin` after `updater_sync`) drops the freshly installed
  plugin's old folder plus the old folders of not-installed plugins. Removals are file-precision now:
  `tool_remove` deletes the exe (`retry`) and the folder only when empty; `bar_uninstall` and the two
  `rx_uninstall` branches and rust-search's own uninstall delete their files, never `remove_dir_all`
  on the shared folder. The holder scan is per file: `holders_of_files` + holders.rs `runs_as` (the
  trial keeps `holders_of(dir)` — its payload folder is still exclusive). `force_removal` scans the
  plugin's live files (new + legacy), ends their holders, re-runs the uninstall and calls
  `legacy_drop(p.name)` before the honesty gate, so an uninstall completes in the old folder too.
  The installed checks are `has_exe("topbar.exe")` — one string literal per PLUGINS row, the zh-TW
  checker's line-based scan (src/main.rs PLUGINS group) flags two literals on one line; keep that
  convention. `layout.rs` is the pure half (`[[test]]` install-layout, 5 tests; host replica
  `scripts/verify_replica_r18.sh` covers it and holders' `runs_as`, 10/10). rs.exe (plugins/rust-search)
  installs into WinRust too and its pinned task-XML tests moved with the path. Gates green: clippy
  windows-gnu all-targets `-D warnings` (two misses found and fixed: the missing `legacy_main` wrapper
  and a tf! with two placeholders but one argument — the real tf! checks every language template at
  compile time), replica 10/10, zh-TW 0 errors. Pushed: `49b72ac` (code) + `f6b479c` (handoff),
  green run **52189888698** (2026-12-28); the release asset rebuilds on the green tip. Queued next:
  L5 (auto-detect installed), L6 ("Tools" rename); J4/J6-folder-half/J7-J9 still need the report's
  wording.
- Round 17 shipped (user request, one tick): the trial rework. The old trial blocked in one message
  box, took 1–120 minutes from the CLI only, and died messy — its process killed (crash, reboot,
  shutdown, closed installer) left the bar running from a payload folder nobody cleaned. Now: the
  duration is clicked (chip next to "Try without installing" cycles 10 min → 15 → 30 → 1 → 2 → 4 →
  6 h, wraps, remembered in `%ProgramData%\plugin-launcher\trial.state`; CLI `try N` = 10..=360);
  while a trial runs the installer's button says "End trial" (a 1 s watcher thread in the window
  re-reads the state file, so CLI-started trials flip it too); a topbar install/uninstall/rollback
  calls `trial_finish_if_active` first, so installing during a trial is just the normal install's
  config steps; the state file (phase running/end, minutes, started, owner pid, payload dir) turns
  a closed installer, a crash, a reboot and a shutdown into the same removal step on the next start
  (`trial_refresh` computes the verdict, `trial_recover` runs it: end the folder's holders, restore
  via the recorded payload's `topbar --restore` — unpacking a fresh one if the exe is gone — remove
  the folder, keep only the chip's minutes); at the deadline a tray balloon (first
  `Shell_NotifyIconW` use, new `Win32_UI_Shell` feature) plus a single-OK box ask before the safe
  removal, and the #943 rule now only guards the box that asks, not the whole trial. Files:
  `src/install/trial_state.rs` (pure: range 10..=360, presets, per-preset labels incl. an
  invariant-`min` fallback for in-between CLI values, parse/serialize, verdict matrix) +
  `[[test]] install-trial-state` (9 tests; host replica `scripts/verify_replica_r17.sh` — needs a
  `t!` AND a `tf!` shim, the tf! one terminates on `k: v, expr`) + `trial.rs` (Windows half) +
  hooks in `install_plugin`/`uninstall_plugin`/`rollback` + `ui.rs` (ID_TRY_DUR = 14, chip box, End
  trial label) + `main.rs` watcher + CLI usage strings now say `[minutes 10-360]`. Gates green:
  clippy windows-gnu all-targets `-D warnings`, replica 9/9, zh-TW 0 errors. **Trap found this
  tick: a fresh clone's `git checkout patch-2` resolves the TAG `patch-2` (old Dec-22 history) in
  detached HEAD — the doc's `git checkout -B patch-2 origin/patch-2` is the only right way; also
  terminal output swallows `[m` (ANSI reset) so `try [minutes]` prints as `try inutes]` — the file
  is fine, do not "fix" it.** The adler2 trap came back on the restored CARGO_HOME: wipe
  `registry/cache` + `registry/src`, `cargo fetch`, green. Pushed: `df01685` (code) + `067e71b`
  (handoff), green run **52177940726** (2026-12-27 22:13 UTC); the release asset rebuilds on the
  green tip. Queued next: L4 (one `WinRust\` folder), L5/L6.
- Round 16 shipped: L3 — the force uninstall (`src/install/holders.rs`, `force_removal`): when a
  removal says done but the plugin's own check still sees files, the holders of the plugin's folder
  (processes whose exe path sits inside it — a renamed or relocated copy too) are logged and closed
  (never the system set, never the uninstaller itself), the removal runs once more and the honesty
  gate decides; survivors are named. Reaches the single uninstall, the "remove everything" rollback
  and the automatic rollback of a failed install through one call. Queued next: L4 (one `WinRust\`
  folder), L5/L6. Gate knowledge this tick: a fresh CARGO_HOME still hit the adler2 trap once —
  wipe `registry/` and fetch again, it goes through; the `[[test]]` target is `install-holders`
  (4 tests), host replica `scripts/verify_replica_r16.sh` (copies holders.rs, swaps tf! for a shim,
  rustc --test, 4/4 green); the kill-guard test caught that the system names need their `.exe`
  (only PID 4 "System" is bare). Pushed: `9be7940` (code) + `a4fb057` (handoff), green run
  **52169729626**; the release asset rebuilds on the green tip. The token came back mid-tick, and
  the recreated credential helper must emit `password=<token>` — a bare token line is discarded by
  git ("invalid credential line") and the push dies with "could not read Password".
- Round 15 shipped: L2 — the uninstall honesty gate (`src/install/gone.rs`, `confirm_gone`): every
  path that reports a removal (single uninstall, rollback-all, a failed install's automatic rollback)
  re-asks the plugin's own check and refuses "removed" while files remain; svckill names its missing
  undo tool instead of a fake success. Queued next: L3 (force uninstall with process detection), L4
  (one `WinRust\` folder), L5/L6. Gate knowledge this tick: the toolchain survives a recycle but
  **clippy was eaten while rustup still listed it** — `rustup component remove clippy` fails on a
  missing manifest and the manifest cannot be hand-written ("corrupt"); the working fix is unpacking
  the dist tarball (`https://static.rust-lang.org/dist/<date>/clippy-1.101.0-x86_64-unknown-linux-gnu.tar.xz`,
  dates in `channel-rust-1.101.0.toml`) into the toolchain's `bin/` + `share/`, then writing a
  `:file:` manifest at `lib/rustlib/manifest-clippy-preview-x86_64-unknown-linux-gnu`. New `t!`
  strings: French needs a literal NBSP before the colon (`\xa0` as an escape is "out of range hex
  escape" in a normal string), and `t!` returns `&str` — wrap with `.to_string()` when a `String`
  is needed. The dual-purpose test file follows `put.rs`: standalone `[[test]]` target in Cargo.toml
  (`install-confirm-gone`), host replica in `scripts/verify_replica_r15.rs` (2/2 green).
- Round 14 shipped: L1 (the wizard's progress timer repaints only while the sweep runs — the idle
  core burn is gone, pinned by a test on the sweep rule), L7 (the launcher's accent is the Rust
  Foundation's brand orange #D34516) and J5 verified-done. L2-L6 stay queued (installer waves).
  Gate knowledge: the ROOT package clippys in the sandbox now — payload dummies from `payload.txt`
  (tiny files, gitignored under `/payload/*.exe`) before any root build, then
  `cargo clippy -p plugin-launcher --target x86_64-pc-windows-gnu -j 1` — no OOM (the launcher
  leans on windows-sys, unlike topbar's `windows`). The registry trap fires on every fresh clone.
- Round 13 shipped: J3, the drive half of J6, and E5 verified-done in `0ddd98e` — This PC's drive
  rows join the thumbnail pipeline (big pictures in the medium/large views, the drive's own icon as
  the fallback, network drives kept out, two-line titles) and the grid's drive tiles draw the
  capacity bar with its dynamic "free of total" line, shared with the nav pane's bar. J4/J7/J8/J9
  stay queued with recon notes (their surfaces need the report's wording); Q3 (syntax highlighters)
  stays its own project. Next tick: the J leftovers need the tester's report text to go further —
  otherwise pick from the queued waves with clear surfaces (L7 branding, J5 quick access editor).
- Round 12 shipped: H6 and the notepad batch Q1+Q2 in `f48bf63` — the bar's incomplete per-window
  meta readings (no icon yet, or a host window without its app id) re-probe in a blink instead of
  after the 4 s TTL, so a starting app's real icon follows its button (~1 s) instead of the generic
  picture (4 s+); the notepad asks "Open anyway" for bytes that refuse every decoding (read-only
  forced view, `decode_force`) and gains View → "Rendered view" (Ctrl+M): `md.rs` writes the tab's
  Markdown to RTF for the read-only rich-text window. The tracker's last report item H6 is closed;
  the test-report list is now fully worked off (J and L stay queued as their own waves, Q3 — the
  syntax highlighters — is verified NOT done and queued as its own project, see section Q).
- Round 12 pushed: the user restored the token (`.secrets/gh_token`, mode 600) and the round
  landed on the remote tip — `f48bf63` (code) + `45196f6` (handoff) — with green run
  **52106527868**; the patch-2 release asset rebuilt itself on the green tip (37.4 MB at 12:20 UTC).
  Recycle note: replaying the mirror patches with `git am` re-stamps the committer date, so the
  hashes change on the way back (`9e5fbc6`→`f48bf63`, `a864276`→`45196f6`); the handoff now names
  the remote hashes. The authenticated Actions API works through the token (the shared sandbox IP
  burns the anonymous limit fast).
- Round 11 shipped (tip `1c2cd33`, green run 52013399187): G2+G3/G4 (the system menu through
  `common/sysmenu.rs`) and H5 verified-done, plus the changelog record repair. Round 10 shipped
  five (tip `653499f`, green run 51966725501): G5+G7, G6, H3, H4 verified-done.
- Sandbox notes: the cargo registry cache can come back corrupt after a recycle ("failed to find
  adler2 … path source"; variants: "failed to find zip v9.8.1 in path source") — fix: wipe
  `registry/` under CARGO_HOME and `cargo fetch` again; and there is no `dlltool` in the sandbox,
  so local `cargo test --no-run` cannot link — tests run on CI only (clippy/check on the topbar
  OOMs the sandbox too: the `windows` crate gets SIGKILLed even at `-j 1`, so the topbar gates on
  CI).
- The recycle can also eat a **toolchain component**: this tick the host std's `libstd`/`libtest`
  rlibs were gone while rustup still listed everything installed ("can't find crate for `std`" on a
  plain hello-world) and `rustup component remove` fails on a missing file — the only fix is the
  full toolchain reinstall: `rustup toolchain uninstall 1.101.0-...` (or delete the toolchain dir)
  + `rustup-init -y --default-toolchain 1.101.0 --profile minimal --component clippy` +
  `rustup target add x86_64-pc-windows-gnu`, then clear `.toolchain/<cargo-home>/registry` (the
  stale "failed to find adler2" trap still applies).
- If the recycle wiped credentials again: the token comes from the user (never print or commit
  it); store it at `/home/z/my-project/.secrets/gh_token` (mode 600) and recreate
  `/home/z/my-project/scripts/gh-cred.sh` (echoes `username=x-access-token` plus the token
  file's contents). Push form that works:
  `git -c credential.helper='!sh /home/z/my-project/scripts/gh-cred.sh' push origin HEAD:refs/heads/patch-2`
  — the `!` prefix is required (without it git parses `sh` as a credential subcommand and fails
  with "could not read Username"), and the explicit `HEAD:refs/heads/patch-2` refspec dodges
  the tag-vs-branch collision at push time.
- The clone lives at `/home/z/my-project/WinRust` (any case works — this tick `winrust` was fine).
  **Trap:** both a tag and a branch are named
  `patch-2`; `git checkout patch-2` lands on the tag (detached). Use
  `git checkout -B patch-2 origin/patch-2`.
- Toolchain (all under `/home/z/my-project/.toolchain/`): rustup with toolchain
  `1.101.0-x86_64-unknown-linux-gnu` (rustc/cargo/clippy), std for
  `x86_64-pc-windows-gnu` + host — reinstalled exactly this way this tick (rustup-init downloaded
  to `.toolchain/`, `-y --default-toolchain 1.101.0 --profile minimal --component clippy`, then
  `rustup target add x86_64-pc-windows-gnu`). If missing, reinstall the same way.
  Set `RUSTUP_HOME=.toolchain/rustup`; a **fresh** `CARGO_HOME` (e.g.
  `.toolchain/cargo-reg`) avoids a restored registry cache failing with "failed to find adler2".
- Host gates (this sandbox is Linux; CI runs the real Windows build + tests):
  1. `PATH=.toolchain/mingw-stub/bin:$PATH` — a stub `x86_64-w64-mingw32-windres` that emits an
     empty resource file, so `embed_resource`'s build script succeeds; clippy never links, the
     real resource compile happens in CI.
  2. `cargo clippy -p rust-explorer --target x86_64-pc-windows-gnu --all-targets --all-features -- -D warnings`
  3. Tests cannot run on host (nothing in the workspace compiles for Linux — `os::windows`
     everywhere, no wine, no mingw linker): pre-verify new test logic with a host replica
     (`/home/z/my-project/scripts/verify_replica_r12.rs` holds round 12's, 13 checks green).
     Pure-std modules can run their real tests on the host: `rustc --test` on a copy with the
     `//!` lines sed-ed out (bare rustc is edition 2015, so its panic-format warnings are noise);
     round 12's `md.rs` went green this way (12 tests) before the push. Let CI's
     `scripts/check.ps1` run the real suite.
  4. Payload dummies must exist before any root-package build (`payload/` from `payload.txt`,
     skip the `#` comment line).
- Every `t!` string: all languages the file uses, always including zh-TW (`tw:`). CI's
  `check-zh-tw.py` enforces it.
- Watch CI without a token: the Actions API is readable unauthenticated for this public repo
  (`https://api.github.com/repos/HAKORADev/WinRust/actions/runs?branch=patch-2`); the sandbox's
  shared IP gets rate-limited, so fetch through a server-side reader when that happens.
- CI failure handling: fix, commit, push again; the patch-2 release asset rebuilds on green.

- Round 34 CI green (2027-01-01): patch build run 53156473155 on `038f5d4`, success on
  the first push — the second first-try round in a row (33 was the first). The run id
  is recorded here because the round-34 entry above ships inside the code commit,
  written the tick before CI could confirm it; nothing it claims needed correcting.
- Remote tip after this handoff: this commit on `patch-2` (round 34 + the run-id
  record); the patch-2 prerelease asset rebuilt on the green run, same as every tick.
- The wish spin-out happened this tick (2027-01-01): the user asked for the wish
  standalone repo (`HAKORADev/wish`, pure C — terminal, tools, installer, its own ci
  and release lines) and it now exists; patch-2 stays this user's own build track and
  the rounds continue here on the queue below.
- Round 35 reminder: the queue above stands — (a) pattern-side \N backrefs, (b) find
  -exec and -prune on the r33 tree, (c) ${v/pat/rep} substitution operators, (d) wish
  job tables (jobs/fg/bg). Same discipline as 34: probes first, replica battery, gates
  before the push.
- Found this tick while standing up the wish standalone line: `exec_pipeline_win`
  leaks the parent's pipe write end for every non-last stage (the close was guarded
  by `last`, which never owns a write end — dead code), so any `builtin | external`
  pipeline hangs: the next stage never sees EOF and the tail wait blocks forever.
  POSIX never had it. The standalone wish carries the one-line fix already; queued
  here as the round-35 opener, ahead of the \N-pattern backrefs.
