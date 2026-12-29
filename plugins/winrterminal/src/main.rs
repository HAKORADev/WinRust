#![windows_subsystem = "windows"]
// winrterminal [--cwd "path"] [--profile "name"]    WinRust's terminal: a ConPTY wrapper on top of
// CMD and PowerShell (and the user's own profiles) with one tabbed interface.
// Keys: Ctrl+Shift+T new tab, Ctrl+Shift+W close tab, Ctrl+Tab / Ctrl+Shift+Tab next/previous,
// Ctrl+Shift+C copy (select by dragging), Ctrl+Shift+V paste, Ctrl+= / Ctrl+- font size,
// Ctrl+Shift+P the profile menu. Wheel scrolls the scrollback. Right-click anywhere: the menu.
// Settings live in %APPDATA%\winrterminal\config.txt: profiles ("profile <name> = <command>",
// e.g. a .bat that activates a Python env), font family/size, opacity, scrollback.
mod config;
mod pty;
mod vt;

use config::Config;
use pty::Pty;
use vt::{Color, Screen};
use winrust_common::t;

use std::{
    cell::RefCell,
    path::PathBuf,
    ptr::{null, null_mut},
    sync::atomic::{AtomicBool, Ordering},
};
use windows_sys::Win32::{
    Foundation::{COLORREF, HWND, LPARAM, LRESULT, POINT, RECT, SIZE, WPARAM},
    Graphics::Gdi::{
        BeginPaint, BitBlt, CreateCompatibleBitmap, CreateCompatibleDC, CreateFontW, CreateSolidBrush, DeleteDC,
        DeleteObject, EndPaint, ExtTextOutW, FillRect, GetDC, GetTextExtentPoint32W, InvalidateRect, PatBlt,
        SelectObject, SetBkColor, SetBkMode, SetTextColor, CLEARTYPE_QUALITY, CLIP_DEFAULT_PRECIS,
        ClientToScreen, DEFAULT_CHARSET, DSTINVERT, ETO_OPAQUE, FF_MODERN, FIXED_PITCH, FW_BOLD, FW_NORMAL,
        HFONT, HGDIOBJ, OUT_DEFAULT_PRECIS, PAINTSTRUCT, SRCCOPY, TRANSPARENT,
    },
    System::{
        DataExchange::{CloseClipboard, EmptyClipboard, GetClipboardData, OpenClipboard, SetClipboardData},
        LibraryLoader::GetModuleHandleW,
        Memory::{GlobalAlloc, GlobalLock, GlobalUnlock, GMEM_MOVEABLE},
        Ole::CF_UNICODETEXT,
    },
    UI::{
        HiDpi::GetDpiForSystem,
        Input::KeyboardAndMouse::{
            GetKeyState, VK_CONTROL, VK_DELETE, VK_DOWN, VK_END, VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_HOME,
            VK_LEFT, VK_NEXT, VK_PRIOR, VK_RIGHT, VK_SHIFT, VK_TAB, VK_UP,
        },
        WindowsAndMessaging::*,
    },
};

const TAB_H: i32 = 30;
const STRIP_BG: COLORREF = 0x00161618; // BGR of rgb(24,22,22), the shared graphite
const TERM_BG: COLORREF = 0x000e0c0c;  // BGR of rgb(12,12,14)
const FG_DEFAULT: COLORREF = 0x00cccccc;
const ACCENT: COLORREF = 0x00161fd3;   // BGR of the WinRust orange #d34516
const VK_C: u16 = 0x43;
const VK_T: u16 = 0x54;
const VK_V: u16 = 0x56;
const VK_W: u16 = 0x57;
const VK_P: u16 = 0x50;
const VK_OEM_PLUS: u16 = 0xBB;
const VK_OEM_MINUS: u16 = 0xBD;

static BLINK: AtomicBool = AtomicBool::new(true);

struct Tab {
    pty: Pty,
    screen: Screen,
    title: String,
    gone: bool, // the shell exited: the tab stays until Enter closes it
}

struct App {
    tabs: Vec<Tab>,
    active: usize,
    cfg: Config,
    cfg_path: PathBuf,
    font: HFONT,
    font_bold: HFONT,
    cw: i32,
    ch: i32,
    cols: usize,
    rows: usize,
    scroll: usize, // lines back from the bottom; 0 = live
    sel: Option<((usize, usize), (usize, usize))>, // ((virtual row, col), (virtual row, col))
    cwd: String,
}

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain([0]).collect()
}

fn config_path() -> PathBuf {
    let base = std::env::var_os("APPDATA").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("."));
    let dir = base.join("winrterminal");
    let _ = std::fs::create_dir_all(&dir);
    dir.join("config.txt")
}

fn load_config() -> (Config, PathBuf) {
    let path = config_path();
    let cfg = std::fs::read_to_string(&path).map(|t| Config::parse(&t)).unwrap_or_default();
    (cfg, path)
}

/// The 16 ANSI colors, Windows-Terminal-ish defaults. BGR COLORREFs.
fn ansi(i: u8) -> COLORREF {
    const TABLE: [COLORREF; 16] = [
        0x000c0c0c, 0x003e33c7, 0x0013a10e, 0x000c7975, 0x00cc3a13, 0x00881798, 0x00c19c00, 0x00cccccc,
        0x00767676, 0x004f6cff, 0x0016c60c, 0x0035d5e2, 0x00e77818, 0x00b4009e, 0x0029d8d6, 0x00f2f2f2,
    ];
    TABLE[i as usize % 16]
}

fn color_of(c: Color, dflt: COLORREF) -> COLORREF {
    match c {
        Color::Default => dflt,
        Color::Idx(i) => ansi(i),
        Color::Rgb(r, g, b) => (r as COLORREF) | ((g as COLORREF) << 8) | ((b as COLORREF) << 16),
    }
}

/// Bold text reads better on dark: pull the color toward white a little.
fn lighten(c: COLORREF) -> COLORREF {
    let ch = |v: COLORREF, s: u32| (((v >> s) & 0xff) * 5 / 4).min(255);
    ch(c, 0) | (ch(c, 8) << 8) | (ch(c, 16) << 16)
}

impl App {
    fn active_screen(&self) -> &Screen {
        &self.tabs[self.active].screen
    }

    /// Where the visible view starts, counted from the start of the scrollback: virtual rows
    /// [n-scroll .. n-scroll+rows) are on screen, so a selection anchored in virtual rows keeps
    /// pointing at the same text as more output arrives.
    fn vrow_of(&self, view_r: usize) -> usize {
        self.active_screen().scrollback.len() - self.scroll + view_r
    }

    /// A line of cells by virtual row: scrollback first, then the live grid.
    fn line_for_v(&self, v: usize) -> Option<&vt::Line> {
        let s = self.active_screen();
        let n = s.scrollback.len();
        if v < n {
            s.scrollback.get(v)
        } else {
            s.grid.get(v - n)
        }
    }

    fn save(&self) {
        let _ = std::fs::write(&self.cfg_path, self.cfg.serialize());
    }

    fn apply_opacity(&self, hwnd: HWND) {
        unsafe {
            if self.cfg.opacity < 255 {
                let ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE) as usize;
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (ex | WS_EX_LAYERED as usize) as isize);
                let _ = SetLayeredWindowAttributes(hwnd, 0, self.cfg.opacity, LWA_ALPHA);
            }
        }
    }

    fn resize_ptys(&mut self, hwnd: HWND) {
        let mut rc = RECT { left: 0, top: 0, right: 0, bottom: 0 };
        unsafe { GetClientRect(hwnd, &mut rc) };
        let cols = (((rc.right - rc.left) - 8) / self.cw).max(4) as usize;
        let rows = (((rc.bottom - rc.top) - TAB_H - 4) / self.ch).max(3) as usize;
        if cols == self.cols && rows == self.rows {
            return;
        }
        self.cols = cols;
        self.rows = rows;
        self.sel = None;
        self.scroll = 0;
        for t in &mut self.tabs {
            t.screen.resize(cols, rows);
            t.pty.resize(cols, rows);
        }
    }

    fn open_tab(&mut self, hwnd: HWND, profile_name: Option<&str>) {
        let idx = profile_name
            .and_then(|n| self.cfg.profiles.iter().position(|p| p.name.eq_ignore_ascii_case(n)))
            .unwrap_or(self.cfg.default_profile);
        let Some(p) = self.cfg.profiles.get(idx) else { return };
        let (name, cmd) = (p.name.clone(), p.cmd.clone());
        match Pty::spawn(self.cols, self.rows, &cmd, &self.cwd) {
            Ok(pty) => {
                let screen = Screen::new(self.cols, self.rows);
                self.tabs.push(Tab { pty, screen, title: name, gone: false });
                self.active = self.tabs.len() - 1;
                self.scroll = 0;
                self.sel = None;
                unsafe { InvalidateRect(hwnd, null(), 0) };
            }
            Err(e) => {
                let text = wide(&format!("{name}\r\n\r\n{e}"));
                let title = wide("WinRTerminal");
                unsafe { MessageBoxW(hwnd, text.as_ptr(), title.as_ptr(), MB_ICONWARNING) };
            }
        }
    }

    fn close_tab(&mut self, hwnd: HWND, i: usize) {
        if i < self.tabs.len() {
            self.tabs.remove(i);
            if self.active >= self.tabs.len() {
                self.active = self.tabs.len().saturating_sub(1);
            }
            if self.tabs.is_empty() {
                unsafe { DestroyWindow(hwnd) };
            } else {
                unsafe { InvalidateRect(hwnd, null(), 0) };
            }
        }
    }

    /// Drains every tab's pty into its screen; repaints when something changed.
    fn pump(&mut self, hwnd: HWND) {
        let mut changed = false;
        let mut titles: Vec<(usize, String)> = Vec::new();
        for (i, t) in self.tabs.iter_mut().enumerate() {
            if t.gone {
                continue;
            }
            let bytes = t.pty.drain();
            if !bytes.is_empty() {
                vt::feed(&mut t.screen, &bytes);
                let replies = t.screen.take_replies();
                if !replies.is_empty() {
                    let joined: String = replies.concat();
                    t.pty.write(joined.as_bytes());
                }
                if !t.screen.title.is_empty() && t.screen.title != t.title {
                    titles.push((i, t.screen.title.clone()));
                }
                changed = true;
            }
            if t.pty.exited().is_some() {
                t.gone = true;
                changed = true;
            }
        }
        for (i, title) in titles {
            self.tabs[i].title = title;
        }
        if changed {
            unsafe { InvalidateRect(hwnd, null(), 0) };
        }
    }

    fn cell_at(&self, x: i32, y: i32) -> (usize, usize) {
        let c = ((x - 4) / self.cw).clamp(0, self.cols as i32 - 1) as usize;
        let r = ((y - TAB_H) / self.ch).clamp(0, self.rows as i32 - 1) as usize;
        (self.vrow_of(r), c)
    }

    fn send_key(&mut self, seq: &str) {
        if let Some(t) = self.tabs.get_mut(self.active) {
            if !t.gone {
                t.pty.write(seq.as_bytes());
            }
        }
    }
}

unsafe extern "system" fn wnd_proc(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    match msg {
        WM_PAINT => {
            paint(hwnd);
            0
        }
        WM_TIMER => {
            APP.with(|app| {
                let mut a = app.borrow_mut();
                if wparam == 1 {
                    a.pump(hwnd);
                } else if wparam == 2 {
                    BLINK.fetch_xor(true, Ordering::Relaxed);
                    if a.tabs.get(a.active).is_some_and(|t| !t.gone) {
                        unsafe { InvalidateRect(hwnd, null(), 0) };
                    }
                }
            });
            0
        }
        WM_SIZE => {
            APP.with(|app| {
                let mut a = app.borrow_mut();
                a.resize_ptys(hwnd);
                unsafe { InvalidateRect(hwnd, null(), 0) };
            });
            0
        }
        WM_KEYDOWN => {
            APP.with(|app| {
                let mut a = app.borrow_mut();
                let ctrl = unsafe { GetKeyState(VK_CONTROL as i32) } < 0;
                let shift = unsafe { GetKeyState(VK_SHIFT as i32) } < 0;
                match wparam as u16 {
                    VK_TAB if ctrl && shift => {
                        a.active = if a.active == 0 { a.tabs.len().saturating_sub(1) } else { a.active - 1 };
                        a.scroll = 0;
                        unsafe { InvalidateRect(hwnd, null(), 0) };
                    }
                    VK_TAB if ctrl => {
                        a.active = if a.tabs.is_empty() { 0 } else { (a.active + 1) % a.tabs.len() };
                        a.scroll = 0;
                        unsafe { InvalidateRect(hwnd, null(), 0) };
                    }
                    VK_T if ctrl && shift => a.open_tab(hwnd, None),
                    VK_W if ctrl && shift => {
                        let i = a.active;
                        a.close_tab(hwnd, i);
                    }
                    VK_C if ctrl && shift => copy_selection(&a),
                    VK_V if ctrl && shift => paste(&mut a),
                    VK_P if ctrl && shift => show_menu(hwnd),
                    VK_OEM_PLUS if ctrl => change_font(hwnd, &mut a, 2),
                    VK_OEM_MINUS if ctrl => change_font(hwnd, &mut a, -2),
                    VK_UP => {
                        let app = a.active_screen().app_cursor;
                        a.send_key(if app { "\x1bOA" } else { "\x1b[A" });
                    }
                    VK_DOWN => {
                        let app = a.active_screen().app_cursor;
                        a.send_key(if app { "\x1bOB" } else { "\x1b[B" });
                    }
                    VK_RIGHT => {
                        let app = a.active_screen().app_cursor;
                        a.send_key(if app { "\x1bOC" } else { "\x1b[C" });
                    }
                    VK_LEFT => {
                        let app = a.active_screen().app_cursor;
                        a.send_key(if app { "\x1bOD" } else { "\x1b[D" });
                    }
                    VK_HOME => a.send_key("\x1b[H"),
                    VK_END => a.send_key("\x1b[F"),
                    VK_DELETE => a.send_key("\x1b[3~"),
                    VK_PRIOR => a.send_key("\x1b[5~"),
                    VK_NEXT => a.send_key("\x1b[6~"),
                    VK_F1 => a.send_key("\x1bOP"),
                    VK_F2 => a.send_key("\x1bOQ"),
                    VK_F3 => a.send_key("\x1bOR"),
                    VK_F4 => a.send_key("\x1bOS"),
                    VK_F5 => a.send_key("\x1b[15~"),
                    _ => {}
                }
            });
            0
        }
        WM_CHAR => {
            APP.with(|app| {
                let mut a = app.borrow_mut();
                let ch = wparam as u32;
                let gone = a.tabs.get(a.active).is_some_and(|t| t.gone);
                if gone {
                    if ch == 0x0D {
                        let i = a.active;
                        a.close_tab(hwnd, i);
                    }
                    return;
                }
                match ch {
                    0x01..=0x1F => a.send_key(&(ch as u8 as char).to_string()), // Ctrl+letter arrives pre-combined
                    0x7F => a.send_key("\x7f"),
                    _ => {
                        if let Some(c) = char::from_u32(ch) {
                            let mut buf = [0u8; 4];
                            a.send_key(c.encode_utf8(&mut buf));
                        }
                    }
                }
                a.scroll = 0;
            });
            0
        }
        WM_LBUTTONDOWN => {
            let (x, y) = unpack_pt(lparam);
            APP.with(|app| {
                let mut a = app.borrow_mut();
                if y < TAB_H {
                    match tab_hit(&a, x) {
                        Some(TAB_PLUS) => show_menu(hwnd),
                        Some(TAB_X) => {
                            let i = a.active;
                            a.close_tab(hwnd, i);
                        }
                        Some(i) => {
                            a.active = i;
                            a.scroll = 0;
                            a.sel = None;
                            unsafe { InvalidateRect(hwnd, null(), 0) };
                        }
                        None => {}
                    }
                } else {
                    let cell = a.cell_at(x, y);
                    a.sel = Some((cell, cell));
                }
            });
            0
        }
        WM_MOUSEMOVE => {
            let (x, y) = unpack_pt(lparam);
            APP.with(|app| {
                let mut a = app.borrow_mut();
                let cell = a.cell_at(x, y);
                if let Some(sel) = a.sel.as_mut() {
                    if y >= TAB_H {
                        sel.1 = cell;
                        unsafe { InvalidateRect(hwnd, null(), 0) };
                    }
                }
            });
            0
        }
        WM_LBUTTONUP => 0,
        WM_MOUSEWHEEL => {
            let delta = (wparam >> 16) as i16;
            APP.with(|app| {
                let mut a = app.borrow_mut();
                let len = a.active_screen().scrollback.len();
                let step = ((delta / 120) as i32).clamp(-3, 3);
                let ns = (a.scroll as i32 - step).clamp(0, len as i32);
                a.scroll = ns as usize;
                unsafe { InvalidateRect(hwnd, null(), 0) };
            });
            0
        }
        WM_RBUTTONUP => {
            let (x, y) = unpack_pt(lparam);
            let mut pt = POINT { x, y };
            unsafe { ClientToScreen(hwnd, &mut pt) };
            let cmd = APP.with(|app| {
                let a = app.borrow();
                let m = build_menu(&a);
                let r = unsafe { TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, null()) };
                unsafe { DestroyMenu(m) };
                r
            });
            APP.with(|app| {
                let mut a = app.borrow_mut();
                run_menu(hwnd, &mut a, cmd);
            });
            0
        }
        WM_COMMAND => {
            APP.with(|app| {
                let mut a = app.borrow_mut();
                run_menu(hwnd, &mut a, wparam as i32);
            });
            0
        }
        WM_SETFOCUS | WM_KILLFOCUS => {
            unsafe { InvalidateRect(hwnd, null(), 0) };
            0
        }
        WM_ERASEBKGND => 1,
        WM_DESTROY => {
            unsafe {
                KillTimer(hwnd, 1);
                KillTimer(hwnd, 2);
            }
            unsafe { PostQuitMessage(0) };
            0
        }
        _ => unsafe { DefWindowProcW(hwnd, msg, wparam, lparam) },
    }
}

const TAB_X: usize = usize::MAX - 1;
const TAB_PLUS: usize = usize::MAX - 2; // the "+" button opens the profile menu

fn tab_width(t: &Tab) -> i32 {
    (t.title.chars().count() as i32 * 7).max(60) + 26
}

fn tab_hit(a: &App, x: i32) -> Option<usize> {
    let mut cx = 4i32;
    for (i, t) in a.tabs.iter().enumerate() {
        let w = tab_width(t);
        if x >= cx && x < cx + w {
            return if x >= cx + w - 20 { Some(TAB_X) } else { Some(i) };
        }
        cx += w + 2;
    }
    if x >= cx && x <= cx + 28 {
        return Some(TAB_PLUS);
    }
    None
}

fn unpack_pt(lparam: LPARAM) -> (i32, i32) {
    ((lparam & 0xFFFF) as u16 as i16 as i32, ((lparam >> 16) & 0xFFFF) as u16 as i16 as i32)
}

// ---------- painting ----------

fn paint(hwnd: HWND) {
    APP.with(|app| {
        let a = app.borrow();
        unsafe {
            let mut ps: PAINTSTRUCT = std::mem::zeroed();
            let hdc = BeginPaint(hwnd, &mut ps);
            let mut rc = RECT { left: 0, top: 0, right: 0, bottom: 0 };
            GetClientRect(hwnd, &mut rc);
            let (w, h) = (rc.right - rc.left, rc.bottom - rc.top);
            if w <= 0 || h <= 0 {
                EndPaint(hwnd, &ps);
                return;
            }
            let mem = CreateCompatibleDC(hdc);
            let bmp = CreateCompatibleBitmap(hdc, w, h);
            let old_bmp = SelectObject(mem, bmp as HGDIOBJ);

            let bgb = CreateSolidBrush(TERM_BG);
            FillRect(mem, &rc, bgb);
            DeleteObject(bgb as HGDIOBJ);

            // the tab strip
            let strip = RECT { left: 0, top: 0, right: w, bottom: TAB_H };
            let sb = CreateSolidBrush(STRIP_BG);
            FillRect(mem, &strip, sb);
            DeleteObject(sb as HGDIOBJ);
            SelectObject(mem, a.font as HGDIOBJ);
            SetBkMode(mem, TRANSPARENT as i32);
            let mut cx = 4i32;
            for (i, t) in a.tabs.iter().enumerate() {
                let tw = tab_width(t);
                let on = i == a.active;
                let tab_bg = CreateSolidBrush(if on { ACCENT } else { 0x00282828 });
                let tr = RECT { left: cx, top: 3, right: cx + tw, bottom: TAB_H - 3 };
                FillRect(mem, &tr, tab_bg);
                DeleteObject(tab_bg as HGDIOBJ);
                let suffix = if t.gone { " * " } else { "" };
                let label = wide(&format!("{}{}", t.title, suffix));
                SetTextColor(mem, if on { 0x00ffffff } else { 0x00b4b4b4 });
                ExtTextOutW(mem, cx + 5, 8, 0, null(), label.as_ptr(), (label.len() - 1) as u32, null());
                let xmark = wide("x");
                SetTextColor(mem, 0x00d0d0d0);
                ExtTextOutW(mem, cx + tw - 16, 8, 0, null(), xmark.as_ptr(), (xmark.len() - 1) as u32, null());
                cx += tw + 2;
            }
            let plus = wide("+");
            SetTextColor(mem, 0x00e0e0e0);
            ExtTextOutW(mem, cx + 10, 6, 0, null(), plus.as_ptr(), (plus.len() - 1) as u32, null());

            // the terminal area
            SelectObject(mem, a.font as HGDIOBJ);
            let gone = a.tabs.get(a.active).is_some_and(|t| t.gone);
            for r in 0..a.rows {
                let v = a.vrow_of(r);
                let Some(line) = a.line_for_v(v) else { continue };
                let y = TAB_H + r as i32 * a.ch;
                let mut c = 0usize;
                while c < line.cells.len() {
                    let cell = line.cells[c];
                    if cell.ch == '\0' {
                        c += 1;
                        continue;
                    }
                    let span = if cell.wide { 2 } else { 1 };
                    let mut fg = color_of(cell.fg, FG_DEFAULT);
                    let mut bg = color_of(cell.bg, TERM_BG);
                    if cell.reverse {
                        std::mem::swap(&mut fg, &mut bg);
                    }
                    if cell.bold {
                        fg = lighten(fg);
                    }
                    let (r1, c1) = match a.sel {
                        Some((p1, p2)) => (p1.0.min(p2.0), p1.1.min(p2.1)),
                        None => (0, 0),
                    };
                    let (r2, c2) = match a.sel {
                        Some((p1, p2)) => (p1.0.max(p2.0), p1.1.max(p2.1)),
                        None => (0, 0),
                    };
                    let inside = a.sel.is_some() && v >= r1 && v <= r2 && c >= c1 && c <= c2;
                    if inside {
                        std::mem::swap(&mut fg, &mut bg);
                    }
                    SetBkColor(mem, bg);
                    SetTextColor(mem, fg);
                    if cell.bold {
                        SelectObject(mem, a.font_bold as HGDIOBJ);
                    }
                    let crect = RECT {
                        left: 4 + c as i32 * a.cw,
                        top: y,
                        right: 4 + (c + span) as i32 * a.cw,
                        bottom: y + a.ch,
                    };
                    let chbuf = [cell.ch as u16];
                    let _ = ExtTextOutW(mem, crect.left, y, ETO_OPAQUE, &crect, chbuf.as_ptr(), 1, null());                    if cell.bold {
                        SelectObject(mem, a.font as HGDIOBJ);
                    }
                    c += span;
                }
            }

            // the cursor: the live view only, only while the shell lives
            if a.scroll == 0 && !gone {
                if let Some(t) = a.tabs.get(a.active) {
                    if t.screen.cursor_visible && BLINK.load(Ordering::Relaxed) {
                        let cx0 = 4 + t.screen.cx as i32 * a.cw;
                        let cy0 = TAB_H + t.screen.cy as i32 * a.ch;
                        PatBlt(mem, cx0, cy0, a.cw, a.ch, DSTINVERT);
                    }
                }
            }

            if gone {
                SelectObject(mem, a.font as HGDIOBJ);
                SetTextColor(mem, 0x0090b0e0);
                let note = wide(t!("Процесс завершился — Enter закрывает вкладку", "Process exited — Enter closes the tab",
                    ja: "プロセスが終了しました — Enter でタブを閉じます", pt: "Processo encerrado — Enter fecha a aba",
                    zh: "进程已退出 — 按 Enter 关闭标签页", es: "Proceso terminado — Enter cierra la pestaña",
                    de: "Prozess beendet — Enter schließt die Registerkarte", fr: "Processus terminé — Entrée ferme l’onglet",
                    tr: "İşlem bitti — Enter sekmeyi kapatır", tw: "處理程序已結束 — 按 Enter 關閉索引標籤",
                    uk: "Процес завершився — Enter закриває вкладку"));
                let mut size: SIZE = std::mem::zeroed();
                let _ = GetTextExtentPoint32W(mem, note.as_ptr(), (note.len() - 1) as i32, &mut size);
                let ty = h - a.ch - 4;
                let nrect = RECT { left: 0, top: ty - 2, right: w, bottom: ty + a.ch + 2 };
                SetBkColor(mem, STRIP_BG);
                let _ = ExtTextOutW(mem, (w - size.cx) / 2, ty, ETO_OPAQUE, &nrect, note.as_ptr(), (note.len() - 1) as u32, null());
            }

            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old_bmp);
            DeleteObject(bmp as HGDIOBJ);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
        }
    });
}

// ---------- menus, clipboard, font ----------

fn build_menu(a: &App) -> HMENU {
    unsafe {
        let m = CreatePopupMenu();
        let new = wide(t!("Новая вкладка", "New tab", ja: "新しいタブ", pt: "Nova aba", zh: "新建标签页",
            es: "Nueva pestaña", de: "Neue Registerkarte", fr: "Nouvel onglet", tr: "Yeni sekme",
            tw: "新增索引標籤", uk: "Нова вкладка"));
        AppendMenuW(m, MF_STRING, 1usize, new.as_ptr());
        AppendMenuW(m, MF_SEPARATOR, 0, null());
        for (i, p) in a.cfg.profiles.iter().enumerate() {
            let pl = wide(&p.name);
            AppendMenuW(m, MF_STRING, (100 + i as i32) as usize, pl.as_ptr());
        }
        AppendMenuW(m, MF_SEPARATOR, 0, null());
        let copy = wide(t!("Копировать", "Copy", ja: "コピー", pt: "Copiar", zh: "复制", es: "Copiar",
            de: "Kopieren", fr: "Copier", tr: "Kopyala", tw: "複製", uk: "Копіювати"));
        AppendMenuW(m, MF_STRING, 2usize, copy.as_ptr());
        let paste = wide(t!("Вставить", "Paste", ja: "貼り付け", pt: "Colar", zh: "粘贴", es: "Pegar",
            de: "Einfügen", fr: "Coller", tr: "Yapıştır", tw: "貼上", uk: "Вставити"));
        AppendMenuW(m, MF_STRING, 3usize, paste.as_ptr());
        AppendMenuW(m, MF_SEPARATOR, 0, null());
        let bigger = wide(t!("Крупнее шрифт", "Bigger font", ja: "フォントを拡大", pt: "Fonte maior",
            zh: "放大字体", es: "Fuente más grande", de: "Größere Schrift", fr: "Police plus grande",
            tr: "Yazıyı büyüt", tw: "放大字型", uk: "Більший шрифт"));
        AppendMenuW(m, MF_STRING, 4usize, bigger.as_ptr());
        let smaller = wide(t!("Мельче шрифт", "Smaller font", ja: "フォントを縮小", pt: "Fonte menor",
            zh: "缩小字体", es: "Fuente más pequeña", de: "Kleinere Schrift", fr: "Police plus petite",
            tr: "Yazıyı küçült", tw: "縮小字型", uk: "Менший шрифт"));
        AppendMenuW(m, MF_STRING, 5usize, smaller.as_ptr());
        AppendMenuW(m, MF_SEPARATOR, 0, null());
        let op = t!("Непрозрачность", "Opacity", ja: "不透明度", pt: "Opacidade", zh: "不透明度",
            es: "Opacidad", de: "Deckkraft", fr: "Opacité", tr: "Opaklık", tw: "不透明度", uk: "Непрозорість");
        let opl = wide(op);
        let sub = make_opacity_menu();
        AppendMenuW(m, MF_STRING | MF_POPUP, sub as usize, opl.as_ptr());
        m
    }
}
fn make_opacity_menu() -> HMENU {
    unsafe {
        let m = CreatePopupMenu();
        for (i, (_alpha, label)) in [(255u8, "100%"), (230, "90%"), (204, "80%"), (178, "70%"), (153, "60%")].iter().enumerate() {
            let l = wide(label);
            AppendMenuW(m, MF_STRING, (20 + i as i32) as usize, l.as_ptr());
        }
        m
    }
}

fn run_menu(hwnd: HWND, a: &mut App, cmd: i32) {
    match cmd {
        1 => a.open_tab(hwnd, None),
        2 => copy_selection(a),
        3 => paste(a),
        4 => change_font(hwnd, a, 2),
        5 => change_font(hwnd, a, -2),
        20..=24 => {
            let alphas = [255u8, 230, 204, 178, 153];
            if let Some(v) = alphas.get((cmd - 20) as usize) {
                a.cfg.opacity = *v;
                a.save();
                a.apply_opacity(hwnd);
            }
        }
        100.. if ((cmd - 100) as usize) < a.cfg.profiles.len() => {
            let name = a.cfg.profiles[(cmd - 100) as usize].name.clone();
            a.open_tab(hwnd, Some(&name));
        }
        _ => {}
    }
}

fn show_menu(hwnd: HWND) {
    let mut pt = POINT { x: 4, y: TAB_H + 2 };
    unsafe { ClientToScreen(hwnd, &mut pt) };
    let cmd = APP.with(|app| {
        let a = app.borrow();
        let m = build_menu(&a);
        let r = unsafe { TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, null()) };
        unsafe { DestroyMenu(m) };
        r
    });
    APP.with(|app| {
        let mut a = app.borrow_mut();
        run_menu(hwnd, &mut a, cmd);
    });
}

fn copy_selection(a: &App) {
    let Some((p1, p2)) = a.sel else { return };
    let (r1, c1) = (p1.0.min(p2.0), p1.1.min(p2.1));
    let (r2, c2) = (p1.0.max(p2.0), p1.1.max(p2.1));
    let mut text = String::new();
    for v in r1..=r2 {
        let Some(line) = a.line_for_v(v) else { continue };
        for c in c1..=c2.min(line.cells.len().saturating_sub(1)) {
            let cell = line.cells[c];
            if cell.ch != '\0' {
                text.push(cell.ch);
            }
        }
        text.push_str("\r\n");
    }
    if text.is_empty() {
        return;
    }
    unsafe {
        if OpenClipboard(null_mut()) == 0 {
            return;
        }
        let _ = EmptyClipboard();
        let units: Vec<u16> = text.encode_utf16().chain([0]).collect();
        let h = GlobalAlloc(GMEM_MOVEABLE, units.len() * 2);
        if !h.is_null() {
            let p = GlobalLock(h) as *mut u16;
            if !p.is_null() {
                std::ptr::copy_nonoverlapping(units.as_ptr(), p, units.len());
                let _ = GlobalUnlock(h);
                SetClipboardData(CF_UNICODETEXT as u32, h as _);
            }
        }
        let _ = CloseClipboard();
    }
}

fn paste(a: &mut App) {
    unsafe {
        if OpenClipboard(null_mut()) == 0 {
            return;
        }
        let h = GetClipboardData(CF_UNICODETEXT as u32) as *const u16;
        let text = if !h.is_null() {
            let mut len = 0usize;
            while *h.add(len) != 0 {
                len += 1;
            }
            String::from_utf16_lossy(std::slice::from_raw_parts(h, len))
        } else {
            String::new()
        };
        let _ = CloseClipboard();
        if text.is_empty() {
            return;
        }
        let br = a.active_screen().bracketed_paste;
        let body = text.replace("\r\n", "\r").replace('\n', "\r");
        let out = if br { format!("\x1b[200~{body}\x1b[201~") } else { body };
        a.send_key(&out);
    }
}

fn change_font(hwnd: HWND, a: &mut App, delta: i32) {
    let np = (a.cfg.font_px as i32 + delta).clamp(10, 60) as u32;
    if np == a.cfg.font_px {
        return;
    }
    a.cfg.font_px = np;
    a.save();
    make_fonts(a, hwnd);
    a.resize_ptys(hwnd);
    unsafe { InvalidateRect(hwnd, null(), 0) };
}

fn make_fonts(a: &mut App, hwnd: HWND) {
    unsafe {
        if !a.font.is_null() {
            DeleteObject(a.font as HGDIOBJ);
        }
        if !a.font_bold.is_null() {
            DeleteObject(a.font_bold as HGDIOBJ);
        }
        let dpi = GetDpiForSystem().max(96) as i32;
        let height = -(a.cfg.font_px as i32 * dpi / 96);
        let fam = wide(&a.cfg.font_family);
        a.font = CreateFontW(
            height, 0, 0, 0, FW_NORMAL as i32, 0, 0, 0, DEFAULT_CHARSET as u32, OUT_DEFAULT_PRECIS as u32,
            CLIP_DEFAULT_PRECIS as u32, CLEARTYPE_QUALITY as u32, (FIXED_PITCH | FF_MODERN) as u32, fam.as_ptr(),
        );
        a.font_bold = CreateFontW(
            height, 0, 0, 0, FW_BOLD as i32, 0, 0, 0, DEFAULT_CHARSET as u32, OUT_DEFAULT_PRECIS as u32,
            CLIP_DEFAULT_PRECIS as u32, CLEARTYPE_QUALITY as u32, (FIXED_PITCH | FF_MODERN) as u32, fam.as_ptr(),
        );
        let hdc = GetDC(hwnd);
        let old = SelectObject(hdc, a.font as HGDIOBJ);
        let wbuf = wide("W");
        let mut size: SIZE = std::mem::zeroed();
        let _ = GetTextExtentPoint32W(hdc, wbuf.as_ptr(), 1, &mut size);
        SelectObject(hdc, old);
        a.cw = size.cx.max(6);
        a.ch = size.cy.max(10) + 1;
    }
}

thread_local! {
    static APP: RefCell<App> = RefCell::new(App::default());
}

impl Default for App {
    fn default() -> Self {
        let (cfg, path) = load_config();
        App {
            tabs: Vec::new(),
            active: 0,
            cfg,
            cfg_path: path,
            font: null_mut(),
            font_bold: null_mut(),
            cw: 9,
            ch: 18,
            cols: 80,
            rows: 24,
            scroll: 0,
            sel: None,
            cwd: String::new(),
        }
    }
}

fn arg_value(args: &[String], flag: &str) -> Option<String> {
    args.iter().position(|a| a.eq_ignore_ascii_case(flag)).and_then(|i| args.get(i + 1).cloned())
}

fn main() {
    unsafe { SetProcessDPIAware() };
    let args: Vec<String> = std::env::args().skip(1).collect();
    let cwd = arg_value(&args, "--cwd").unwrap_or_default();
    let profile = arg_value(&args, "--profile");

    unsafe {
        let hinstance = GetModuleHandleW(null());
        let class = wide("winrterminal");
        let mut wc: WNDCLASSW = std::mem::zeroed();
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = Some(wnd_proc);
        wc.hInstance = hinstance;
        wc.hCursor = LoadCursorW(null_mut(), IDC_ARROW);
        wc.lpszClassName = class.as_ptr();
        RegisterClassW(&wc);
        let title = wide("WinRTerminal");
        let hwnd = CreateWindowExW(
            0,
            class.as_ptr(),
            title.as_ptr(),
            WS_OVERLAPPEDWINDOW | WS_VISIBLE,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            1000,
            640,
            null_mut(),
            null_mut(),
            hinstance,
            null(),
        );
        if hwnd.is_null() {
            return;
        }
        APP.with(|app| {
            let mut a = app.borrow_mut();
            a.cwd = cwd;
            make_fonts(&mut a, hwnd);
            a.apply_opacity(hwnd);
            a.resize_ptys(hwnd);
            a.open_tab(hwnd, profile.as_deref());
            SetTimer(hwnd, 1, 15, None);
            SetTimer(hwnd, 2, 530, None);
        });
        let mut msg: MSG = std::mem::zeroed();
        while GetMessageW(&mut msg, null_mut(), 0, 0) > 0 {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}
