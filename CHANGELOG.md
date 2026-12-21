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

### common (winrust-common)

- New `times` module: `time_text` (a SYSTEMTIME in the user's short-time format, with or without
  seconds) and `stamp_display` (a stored history stamp shown in the user's time format, date left
  ISO, junk passes through unchanged). Used by the Event Viewer and the App history page.
