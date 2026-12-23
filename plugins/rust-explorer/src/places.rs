//! rust-explorer: wallpaper, the saved window place and where the desktop icons may go.
//! (split out of main.rs; shares its items through `super::*`).

use super::*;

thread_local! {
    pub(super) static WALL_STAMP: std::cell::RefCell<Option<(Option<PathBuf>, Option<std::time::SystemTime>)>> = const { std::cell::RefCell::new(None) };
}

/// The desktop's icon list covers every monitor (#125); the icons then keep to the monitors' areas (desk::Grid).
pub(super) fn place_desk_list(list: HWND) {
    let (.., vw, vh) = virt();
    unsafe { MoveWindow(list, 0, 0, vw, vh, 1) };
    desk::relayout(list); // the bar's strips or a monitor changed
}

/// Renders the wallpaper for the current monitor layout (at start and when monitors change), freeing the old one.
pub(super) fn reload_wall() {
    let (vx, vy, cw, ch) = virt();
    let old = WALL.replace((wall::load(vx, vy, cw, ch), cw, ch)).0;
    if old != 0 { unsafe { windows_sys::Win32::Graphics::Gdi::DeleteObject(old as _) }; }
}

/// Repaints the desktop when the wallpaper was changed (#188). Without explorer a change is not always announced, so the
/// desktop's 2 s timer asks too. The first call only remembers what is there.
pub(super) fn follow_wallpaper(h: HWND) {
    let now = winrust_common::wallpaper::stamp();
    if WALL_STAMP.replace(Some(now.clone())).is_some_and(|old| old != now) {
        winrust_common::wallpaper::bmp(true);
        reload_wall();
        unsafe { InvalidateRect(h, ptr::null(), 1) };
        let list = ST.with_borrow(|st| st.list);
        unsafe { desk_alpha::invalidate_wallpaper(list); InvalidateRect(list, ptr::null(), 1); }
    }
}

/// Where the file manager window was when it last closed: %APPDATA%\rust-explorer\window.txt, `max|normal left top right bottom`
/// (the restored rectangle, so un-maximizing goes back to the size it had).
pub(super) fn place_file() -> PathBuf {
    PathBuf::from(env::var_os("APPDATA").unwrap_or_default()).join(r"rust-explorer\window.txt")
}

pub(super) fn parse_place(s: &str) -> Option<(bool, RECT)> {
    let mut it = s.split_whitespace();
    let max = match it.next()? { "max" => true, "normal" => false, _ => return None };
    let n: Vec<i32> = it.map(str::parse).collect::<Result<_, _>>().ok()?;
    let [left, top, right, bottom] = n[..] else { return None };
    (right - left >= 200 && bottom - top >= 150).then_some((max, RECT { left, top, right, bottom })) // junk or a collapsed window: default size
}

pub(super) fn save_place(h: HWND) {
    let mut wp: WINDOWPLACEMENT = unsafe { std::mem::zeroed() };
    wp.length = size_of::<WINDOWPLACEMENT>() as u32;
    if unsafe { GetWindowPlacement(h, &mut wp) } == 0 { return; }
    let r = wp.rcNormalPosition;
    let f = place_file();
    let _ = fs::create_dir_all(f.parent().unwrap_or(&f));
    let _ = fs::write(f, format!("{} {} {} {} {}", if wp.showCmd == SW_SHOWMAXIMIZED as u32 { "max" } else { "normal" }, r.left, r.top, r.right, r.bottom));
    let _ = fs::write(sort_file(), format!("{} {}", SORT_COL.load(Relaxed), SORT_ASC.load(Relaxed) as u8));
}

/// The file manager's sort order: %APPDATA%\rust-explorer\sort.txt, `column ascending` (columns of sort_rows, 1 = ascending).
pub(super) fn sort_file() -> PathBuf { place_file().with_file_name("sort.txt") }

/// Saved width (in DIP) of the left navigation pane: %APPDATA%\rust-explorer\nav.txt.
pub(super) fn nav_file() -> PathBuf { place_file().with_file_name("nav.txt") }

pub(super) fn load_nav_w() -> Option<i32> {
    fs::read_to_string(nav_file()).ok()?.trim().parse().ok()
}

pub(super) fn save_nav_w(w: i32) {
    let f = nav_file();
    let _ = fs::create_dir_all(f.parent().unwrap_or(&f));
    let _ = fs::write(f, w.to_string());
}

/// The tabs the last window had open: %APPDATA%\rust-explorer\open-tabs.txt, `active=N` then one
/// `tab=folder` line per tab in bar order (patch 2: a bare start comes back as that session).
pub(super) fn tabs_file() -> PathBuf { place_file().with_file_name("open-tabs.txt") }

pub(super) fn render_tabs(dirs: &[String], active: usize) -> String {
    let mut t = format!("active={active}\n");
    for d in dirs { if !d.is_empty() { t += &format!("tab={d}\n"); } }
    t
}

/// A remembered tab still opens: shell and portable addresses as they are, real folders only while
/// they exist; network shares are kept without probing (a dead server must not slow the start).
fn tab_opens(dir: &Path) -> bool {
    let s = dir.to_string_lossy();
    s.starts_with("::") || s.starts_with("shell:") || !dir.is_absolute() || s.starts_with(r"\\") || dir.is_dir()
}

/// (folders in bar order, the tab that was active); tabs whose folder is gone are dropped first,
/// so the active index is clamped to what really comes back.
pub(super) fn parse_tabs(s: &str) -> Option<(Vec<PathBuf>, usize)> {
    let mut active = 0usize;
    let mut dirs: Vec<PathBuf> = vec![];
    for line in s.lines() {
        if let Some(a) = line.strip_prefix("active=") { active = a.trim().parse().unwrap_or(0); }
        else if let Some(d) = line.strip_prefix("tab=") { if !d.trim().is_empty() { dirs.push(PathBuf::from(d)); } }
    }
    let dirs: Vec<PathBuf> = dirs.into_iter().filter(|d| tab_opens(d)).collect();
    (!dirs.is_empty()).then(|| (dirs.clone(), active.min(dirs.len() - 1)))
}

pub(super) fn write_tabs(dirs: &[String], active: usize) {
    let f = tabs_file();
    let _ = fs::create_dir_all(f.parent().unwrap_or(&f));
    let _ = fs::write(f, render_tabs(dirs, active));
}

pub(super) fn read_tabs() -> Option<(Vec<PathBuf>, usize)> {
    parse_tabs(&fs::read_to_string(tabs_file()).ok()?)
}

pub(super) fn parse_sort(s: &str) -> Option<(usize, bool)> {
    let (c, a) = s.trim().split_once(' ')?;
    let c: usize = c.parse().ok()?;
    (c <= 3).then_some((c, a == "1"))
}

/// The saved place, if it is still on a monitor (one may have been unplugged since).
pub(super) fn saved_place() -> Option<(bool, RECT)> {
    use windows_sys::Win32::Graphics::Gdi::{MONITOR_DEFAULTTONULL, MonitorFromRect};
    let (max, r) = parse_place(&fs::read_to_string(place_file()).ok()?)?;
    (!unsafe { MonitorFromRect(&r, MONITOR_DEFAULTTONULL) }.is_null()).then_some((max, r))
}

/// The bar's actual edge wins over a stale work area left by its previous position.
/// A bar temporarily slid offscreen for a fullscreen window still reserves its thickness.
pub(super) fn bar_strips(side: winrust_common::style::Side, theme: winrust_common::style::Style, autohide: bool, b: RECT, sh: i32) -> (i32, i32) {
    use winrust_common::style::{Side, Style};
    if autohide || (theme == Style::Dock && side == Side::Bottom) { return (0, 0); }
    let thick = b.bottom - b.top;
    let valid_thick = thick > 0 && thick <= (sh / 4).max(1);
    if side == Side::Top || (side == Side::Bottom && theme == Style::Tiling) {
        if valid_thick && b.top <= sh / 4 && b.bottom >= 0 { (b.bottom.max(thick), 0) } else { (0, 0) }
    } else if side == Side::Bottom {
        if valid_thick && b.bottom >= sh * 3 / 4 && b.top <= sh { (0, (sh - b.top).max(thick)) } else { (0, 0) }
    } else {
        (0, 0)
    }
}

/// What a non-autohide left/right bar reserves on the primary monitor, including when slid offscreen for fullscreen.
pub(super) fn bar_side_strips(side: winrust_common::style::Side, autohide: bool, b: RECT, sw: i32) -> (i32, i32) {
    use winrust_common::style::Side;
    if autohide { return (0, 0); }
    let thick = b.right - b.left;
    if thick <= 0 || thick > (sw / 4).max(1) { return (0, 0); }
    match side {
        Side::Left if b.left <= sw / 4 && b.right >= 0 => (b.right.max(thick), 0),
        Side::Right if b.right >= sw * 3 / 4 && b.left <= sw => (0, (sw - b.left).max(thick)),
        _ => (0, 0),
    }
}

/// What the bar reserves at the top and bottom of the screen.
pub(super) fn work_strips() -> (i32, i32) {
    let mut r: RECT = unsafe { std::mem::zeroed() };
    if unsafe { SystemParametersInfoW(SPI_GETWORKAREA, 0, &mut r as *mut _ as *mut _, 0) } == 0 { return (0, 0); }
    let sh = unsafe { GetSystemMetrics(SM_CYSCREEN) };
    let fallback = (r.top.clamp(0, (sh / 4).max(0)), (sh - r.bottom).clamp(0, (sh / 4).max(0)));
    let bar = unsafe { FindWindowW(w("topbar").as_ptr(), ptr::null()) };
    if bar.is_null() { return fallback; }
    use winrust_common::style::{self, Side, Style};
    let mut b: RECT = unsafe { std::mem::zeroed() };
    if unsafe { GetWindowRect(bar, &mut b) } == 0 { return fallback; }
    let (side, theme) = (style::side(), style::style());
    let floats = theme == Style::Mac && (style::glass_cfg().fill || !style::dock_apps().is_empty());
    let autohide = style::autohide() || floats;
    let bar_s = bar_strips(side, theme, autohide, b, sh);
    if bar_s == (0, 0) && !autohide && !(theme == Style::Dock && side == Side::Bottom) {
        if side == Side::Top || (side == Side::Bottom && theme == Style::Tiling) {
            return (fallback.0, 0);
        } else if side == Side::Bottom {
            return (0, fallback.1);
        }
    }
    bar_s
}

/// What a side bar covers on the left and right (#295), including a small breathing gap.
pub(super) fn desk_sides() -> (i32, i32) {
    use winrust_common::style::{self, Side};
    let sw = unsafe { GetSystemMetrics(SM_CXSCREEN) };
    let mut r: RECT = unsafe { std::mem::zeroed() };
    let fallback = if unsafe { SystemParametersInfoW(SPI_GETWORKAREA, 0, &mut r as *mut _ as *mut _, 0) } != 0 {
        (r.left.clamp(0, (sw / 4).max(0)), (sw - r.right).clamp(0, (sw / 4).max(0)))
    } else {
        (0, 0)
    };
    let pad = |(l, r): (i32, i32)| {
        let g = ui::sc(4);
        (if l > 0 { l + g } else { 0 }, if r > 0 { r + g } else { 0 })
    };
    let bar = unsafe { FindWindowW(w("topbar").as_ptr(), ptr::null()) };
    if bar.is_null() { return pad(fallback); }
    if style::autohide() { return (0, 0); }
    let mut b: RECT = unsafe { std::mem::zeroed() };
    if unsafe { GetWindowRect(bar, &mut b) } == 0 { return pad(fallback); }
    let side = style::side();
    let bar_s = bar_side_strips(side, false, b, sw);
    let raw = match side {
        Side::Left => (bar_s.0.max(fallback.0), 0),
        Side::Right => (0, bar_s.1.max(fallback.1)),
        _ => (0, 0),
    };
    pad(raw)
}

/// Margins of the desktop's icon list, from the bar's real size: its reserved strip (any height, top or bottom).
/// The dock style reserves nothing but floats over the bottom edge, so it gets a fixed gap while topbar runs.
pub(super) fn desk_top() -> i32 { work_strips().0 + ui::sc(8) }

pub(super) fn desk_bottom() -> i32 {
    let (top, reserved) = work_strips();
    if reserved > 0 { return reserved + ui::sc(4); }
    if top > 0 { return 0; } // a top bar leaves the bottom edge available for desktop icons
    let bar_up = unsafe { !FindWindowW(w("topbar").as_ptr(), ptr::null()).is_null() };
    if bar_up && matches!(winrust_common::style::style(), winrust_common::style::Style::Dock | winrust_common::style::Style::Mac) { ui::sc(52) } else { ui::sc(8) }
}

#[cfg(test)]
mod tab_tests {
    use super::*;

    #[test]
    fn the_tab_session_round_trips() {
        // parse_tabs keeps only folders that exist, so the fixtures have to: two real temp folders and a shell address
        let (a, b) = (env::temp_dir().join("rust-explorer-tabs-a-2143"), env::temp_dir().join("rust-explorer-tabs-b-2143"));
        let _ = fs::create_dir_all(&a);
        let _ = fs::create_dir_all(&b);
        let s = render_tabs(&[a.to_string_lossy().into_owned(), b.to_string_lossy().into_owned(), "shell:MyComputerFolder".into()], 1);
        let (dirs, active) = parse_tabs(&s).expect("the file has tabs");
        assert_eq!(dirs[0], a);
        assert_eq!(dirs[1], b);
        assert_eq!(dirs[2], PathBuf::from("shell:MyComputerFolder"));
        assert_eq!(active, 1);
    }

    #[test]
    fn blank_lines_and_a_wild_active_index_are_tolerated() {
        let (dirs, active) = parse_tabs("active=9\ntab=D:\\a\n\njunk\n").expect("one kept tab");
        assert_eq!(dirs.len(), 1);
        assert_eq!(active, 0); // clamped to the one tab that is really there
    }

    #[test]
    fn folders_that_vanished_are_dropped_but_shell_addresses_stay() {
        let s = format!("active=0\ntab={}\ntab={}\ntab=shell:MyComputerFolder\n", env::temp_dir().join("rust-explorer-no-such-dir-2143").display(), r"\\dead-server\share");
        let (dirs, active) = parse_tabs(&s).expect("shell and network tabs remain");
        assert_eq!(dirs.len(), 2);
        assert_eq!(dirs[0], PathBuf::from(r"\\dead-server\share"));
        assert_eq!(dirs[1], PathBuf::from("shell:MyComputerFolder"));
        assert_eq!(active, 0); // the gone folder was first, the clamp keeps 0
    }

    #[test]
    fn an_empty_or_garbage_file_restores_nothing() {
        assert_eq!(parse_tabs(""), None);
        assert_eq!(parse_tabs("active=1\n"), None);
    }
}
