//! The title-bar menu for the windows that paint their own caption (the mod and app stores): a right-click
//! on the painted title shows the standard system menu — the same rows, Windows' own labels and enable
//! states that a real title bar answers with — and the pick travels to the window as WM_SYSCOMMAND, so the
//! window's own handling (minimize, close) does the work and nothing is duplicated here. Windows with a
//! real frame get all of this from Windows and never come through here; the recorder's pill and the
//! clipboard panel answer with menus of their own and are deliberately left out.
use windows_sys::Win32::Foundation::{HWND, LPARAM};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    GetSystemMenu, PostMessageW, TrackPopupMenu, TPM_NONOTIFY, TPM_RETURNCMD, TPM_RIGHTBUTTON, WM_SYSCOMMAND,
};

/// What a menu pick becomes: the command to post as WM_SYSCOMMAND, or nothing when the pointer left the
/// menu without picking (TrackPopupMenu answers 0 there), so a dismissed menu moves nothing.
pub fn dispatch(pick: u32) -> Option<usize> {
    (pick != 0).then_some(pick as usize)
}

/// The right-click arm of a painted title bar; `lp` is WM_NCRBUTTONUP's lParam, the screen point of the
/// click, where the menu opens.
///
/// # Safety
/// `h` must be a live top-level window, and this must run on the thread that owns it (a window
/// procedure's arm qualifies), because TrackPopupMenu runs its own message loop for it.
pub unsafe fn open(h: HWND, lp: LPARAM) {
    unsafe {
        let menu = GetSystemMenu(h, 0);
        if menu.is_null() {
            return;
        }
        let (x, y) = ((lp & 0xffff) as i16 as i32, ((lp >> 16) & 0xffff) as i16 as i32);
        let pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, x, y, 0, h, std::ptr::null());
        if let Some(cmd) = dispatch(pick as u32) {
            PostMessageW(h, WM_SYSCOMMAND, cmd, 0);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows_sys::Win32::UI::WindowsAndMessaging::{SC_CLOSE, SC_MAXIMIZE, SC_MINIMIZE, SC_MOVE, SC_RESTORE};

    #[test]
    fn a_dismissed_menu_posts_nothing() {
        assert_eq!(dispatch(0), None);
    }

    #[test]
    fn every_pick_travels_as_the_same_command() {
        assert_eq!(dispatch(SC_CLOSE), Some(SC_CLOSE as usize));
        assert_eq!(dispatch(SC_RESTORE), Some(SC_RESTORE as usize));
        assert_eq!(dispatch(SC_MOVE), Some(SC_MOVE as usize));
        assert_eq!(dispatch(SC_MINIMIZE), Some(SC_MINIMIZE as usize));
        assert_eq!(dispatch(SC_MAXIMIZE), Some(SC_MAXIMIZE as usize));
    }
}
