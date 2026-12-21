# WinRust patch log

WinRust moves in patches, not versions: every fix lands as a patch, and every change of a patch is
written down here while it is made, so the record and the code cannot drift apart. The newest patch
is on top.

## Patch 1 — 2026-12-22 (in progress)

Focus: the rough edges of daily use — clipboard, task manager numbers, keyboard handling, context
menus, time formats, window sizes and the bar's own menu. One line per change; every change of this
patch is listed.

### topbar (the bar)

- The bar's right-click menu no longer offers **"Remove Windows junk (irreversible)"** — the junk
  remover stays where it belongs, in the installer's own settings (`plugins/purge`, untouched).
  Its `available()` row dimming and the launch helpers for it are gone with it (`launch.rs`).
- The bar's right-click menu no longer offers **"Close the bar"**. Clicking it never actually closed
  the bar (the row only closed the menu), so the whole "close the bar" machinery is removed with the
  row: the menu item, its danger styling (menu and the bar settings' editor), the handoff engine's
  real-system glue (`close_bar`, `RealCloseEnv`, `stop_with_arg`, `wait_exit`, `EXPLORER_WAIT_TICKS`),
  the `CLOSE_HOST` window message and the `CLOSING` guards. The tray host teardown the bar needs on
  exit stays (`release_host` from `WM_DESTROY`), and a saved `topbar-barmenu.txt` that still names
  `purge` or `close` skips those lines as unknown.
- The bar menu's default breaks follow the shorter catalog (two dividers instead of four), and the
  catalog is 13 items. The opacity row stays and is hidden or removed with the same ✕ chip in the
  bar settings' menu editor as every other row.
- **Clipboard panel (Win+V)**: pinned text entries now survive the bar. They are saved to
  `%APPDATA%\topbar-clipboard-pins.txt` (one entry per line, `\n` / `\r` / `\\` escaped) on every pin
  change, unpin, remove and delete, and are read back when the bar starts. Unpinned history and
  images stay in memory only, and copies a password manager marks private never reach the file (they
  never reached the history). Round-trip tests included.

### wintools (Event Viewer)

- Event timestamps follow the system's short-time format: a 12-hour locale shows
  `2026-12-14 1:11:12 PM` instead of the hardcoded `13:11:12`. The date stays ISO.

### rtaskmgr-win32 (Task Manager)

- The **App history** page shows its time column in the user's own time format instead of the
  hardcoded 24-hour `13:11`. The stored history file keeps its sortable 24-hour format.
- **Compressed memory** is read now: the store process is looked up by its real name
  (`MemCompression`) as well as the display name, so the memory page's "In use (compressed)" line
  actually appears instead of staying at 0.
- **Slots used** now counts the SMBIOS type 17 structures (one per physical memory position, empty
  or not) instead of summing the type 16 device counts, which some boards overstate — the row
  matched the real slot count again (the type 16 sum stays as the fallback for tables without any
  type 17, as on some VMs).
- The Speed page no longer lies after a reinstall: groups whose undo files are gone but whose
  artifacts are still on the system show **"already set, not from here"** instead of a blind Off.
  Detection reads the real state per group — the hosts block marker, the known updater services
  sitting disabled, the Defender exclusion paths in the registry (registry groups were covered by
  `tweaks::already_set` before; these three were not). The markers search has a host test.

### rust-settings (Settings)

- **The arrow keys scroll now**: up and down roll the page's rows (two rows per press), the way the
  wheel does. Before, up and down switched pages.
- **Left and right switch tabs** — with or without Tab held (patch 1: they did nothing on a page).
- **A visible scrollbar** stands on the right edge of a page whose rows do not fit: a thin track and
  thumb the mouse can use — grab the thumb to drag, click the track to page half a view. It shares
  the same scroll position as the wheel and the arrows; it hides while everything fits and while a
  dialog, a list or a confirmation holds the page.

### topbar (the bar), continued

- **Airplane mode has its own tray icon now**: while airplane mode is on, the network spot in the
  bar draws the same airplane glyph the quick-settings tile uses, instead of reading the turned-off
  radio as "no network".

### common (winrust-common)

- New `times` module: `time_text` (a SYSTEMTIME in the user's short-time format, with or without
  seconds) and `stamp_display` (a stored history stamp shown in the user's time format, date left
  ISO, junk passes through unchanged). Used by the Event Viewer and the App history page.

### Still to do in this patch

The rest of the patch 1 list, not started yet (the changelog grows with every change, in place):

- **Explorer**: the context menu does not show the system-registered entries (NVIDIA Control Panel,
  Lock Hunter and friends) and has no option for them; per-folder sort defaults instead of an
  explorer-wide one; sorting by date must stop pinning folders to the top; the selection highlight
  should end with the file's visible text, not run the whole row; the grid/details button of the
  This PC disk area does nothing and has to support both views; the Quick access and This PC sidebar
  groups should collapse; the sidebar itself and the "Map network drive..." button should be
  switchable; "Show more options" becomes "System menu"; the system menu must not stall the
  explorer while it opens.
- **All WinRust windows**: the slider behaviour fix and resizable/maximizable windows instead of
  fixed resolutions.

Cross-check status: `winrust-common`, `rtaskmgr-win32`, `rust-settings` and `wintools` compile clean
for `x86_64-pc-windows-msvc` (this sandbox's cross-check); `topbar` cannot be checked here — its
`windows` crate needs more memory than the machine has, so its changes wait for a Windows build.
