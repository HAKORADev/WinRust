//! Win+V without Explorer (#171): the bar listens to the clipboard and keeps the last texts and images copied;
//! Win+V opens a Windows 11-style clipboard panel with multi-line text cards, image previews, pin/unpin,
//! individual remove, and clear all (preserving pinned entries). The pinned text entries survive the bar
//! (`%APPDATA%\topbar-clipboard-pins.txt`, read back at startup, saved on every pin change); unpinned history
//! and images stay in memory only, and copies a password manager marks as private are not kept.
use std::{
    cell::{Cell, RefCell},
    mem::{size_of, zeroed},
    path::PathBuf,
    ptr::{null, null_mut},
    sync::{Mutex, atomic::{AtomicBool, AtomicIsize, Ordering}},
};
use windows_sys::Win32::{
    Foundation::*,
    Graphics::{Dwm::*, Gdi::*},
    System::{DataExchange::*, LibraryLoader::GetModuleHandleW, Memory::*},
    UI::{Input::KeyboardAndMouse::*, WindowsAndMessaging::*},
};

const MAX: usize = 25;
const CF_DIB: u32 = 8;
const CF_HDROP: u32 = 15;   // files copied in Explorer: an image file shows as an image card
const CF_DIBV5: u32 = 17;   // browsers' "copy image" often puts only the V5 header
const CF_UNICODETEXT: u32 = 13;
const MAX_IMAGE_BYTES: usize = 24 * 1024 * 1024;
const MAX_TOTAL_IMAGE_BYTES: usize = 64 * 1024 * 1024;
const MAX_TEXT_UNITS: usize = 1024 * 1024; // UTF-16 units; a longer copy is left out of history, not cut

// Panel layout in logical pixels (scaled by crate::sc).
const PANEL_W: i32 = 356;
const PANEL_MAX_H: i32 = 474;
const HEAD_H: i32 = 64;
const PAD_X: i32 = 14;
const CARD_GAP: i32 = 8;
const TEXT_CARD_H: i32 = 76;
const IMG_CARD_H: i32 = 108;
const BTN_SZ: i32 = 26;
const EMPTY_H: i32 = 168;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Content {
    Text(String),
    Image { dib: Vec<u8>, w: i32, h: i32 },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    pub content: Content,
    pub pinned: bool,
}

impl Entry {
    fn image_bytes(&self) -> usize {
        match &self.content {
            Content::Image { dib, .. } => dib.len(),
            Content::Text(_) => 0,
        }
    }

    fn card_height(&self) -> i32 {
        match self.content {
            Content::Text(_) => TEXT_CARD_H,
            Content::Image { .. } => IMG_CARD_H,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Hit {
    Close,
    Clear,
    Filter,
    FilterPick(u8),
    Thumb,
    Card(usize),
    Remove(usize),
    Pin(usize),
}

struct PanelState {
    hwnd: HWND,
    bar: HWND,
    target: HWND,
    scroll: i32,
    sel: usize,
    hover: Option<Hit>,
    tracking: bool,
    dragging: bool,
    thumb_grab: Option<i32>, // pointer offset inside the scrollbar thumb while it is dragged
    clear_armed: bool,       // the first press on Clear all asks for the second one
    filter: u8,              // 0 all, 1 pinned, 2 text, 3 images
    filter_open: bool,       // the filter drop-down is unfolded
}

thread_local! {
    static HIST: RefCell<Vec<Entry>> = const { RefCell::new(Vec::new()) };
    static PANEL: RefCell<Option<PanelState>> = const { RefCell::new(None) };
    static CLASS_READY: Cell<bool> = const { Cell::new(false) };
}

/// Starts listening (WM_CLIPBOARDUPDATE comes to `bar`) and brings the pins of the last session back.
pub unsafe fn init(bar: HWND) {
    AddClipboardFormatListener(bar);
    load_pins();
}

pub unsafe fn invalidate() {
    PANEL.with_borrow(|p| {
        if let Some(s) = p.as_ref() {
            InvalidateRect(s.hwnd, null(), 0);
        }
    });
}

/// True while the no-activate panel is open; the keyboard hook thread calls this to decide
/// whether to route navigation keys to it instead of the focused window underneath.
pub fn is_open() -> bool {
    PANEL_HW.load(Ordering::SeqCst) != 0
}

/// Forward a navigation key to the panel (called from the hook thread). Returns true if the
/// panel is open, so the hook eats the key instead of letting it reach the focused window.
pub unsafe fn forward_key(vk: u16) -> bool {
    let hw = PANEL_HW.load(Ordering::SeqCst) as HWND;
    if hw.is_null() {
        return false;
    }
    PostMessageW(hw, KEY, vk as usize, 0);
    true
}

fn empty_hint(snip: winrust_common::shortcuts::Shortcut) -> String {
    if snip.is_none() {
        winrust_common::t!("Скопируйте текст или сделайте скриншот, чтобы сохранить изображение", "Copy text or take a screenshot to save an image", ja: "テキストのコピーやスクリーンショットで画像を保存できます", pt: "Copie texto ou faça uma captura de tela para salvar uma imagem", zh: "复制文本或截图以保存图片", es: "Copia texto o haz una captura de pantalla para guardar una imagen", de: "Text kopieren oder einen Screenshot für ein Bild machen", fr: "Copiez du texte ou faites une capture d’écran pour une image", tr: "Metin kopyala veya görsel kaydetmek için ekran görüntüsü al", tw: "複製文字或擷取螢幕畫面以儲存圖片", uk: "Скопіюйте текст або зробіть знімок екрана, щоб зберегти зображення").into()
    } else {
        winrust_common::tf!("Скопируйте текст или сделайте скриншот ({})", "Copy text or press {} to save an image", ja: "テキストのコピーや {} で画像を保存できます", pt: "Copie texto ou use {} para salvar uma imagem", zh: "复制文本或按 {} 截取图片", es: "Copia texto o pulsa {} para guardar una imagen", de: "Text kopieren oder {} für ein Bild drücken", fr: "Copiez du texte ou utilisez {} pour une image", tr: "Metin kopyala veya {} ile görsel yakala", tw: "複製文字或按 {} 擷取圖片", uk: "Скопіюйте текст або зробіть знімок екрана ({})", snip.format())
    }
}

fn dib_dims(dib: &[u8]) -> Option<(i32, i32)> {
    if dib.len() < 40 {
        return None;
    }
    let header_size = u32::from_le_bytes(dib[0..4].try_into().ok()?);
    if header_size < 40 {
        return None;
    }
    let w = i32::from_le_bytes(dib[4..8].try_into().ok()?);
    let h = i32::from_le_bytes(dib[8..12].try_into().ok()?).saturating_abs();
    (w > 0 && h > 0).then_some((w, h))
}

fn dib_pixel_offset(dib: &[u8]) -> Option<usize> {
    if dib.len() < 40 {
        return None;
    }
    let header_size = u32::from_le_bytes(dib[0..4].try_into().ok()?) as usize;
    let bpp = u16::from_le_bytes(dib[14..16].try_into().ok()?);
    let compression = u32::from_le_bytes(dib[16..20].try_into().ok()?);
    let clr_used = u32::from_le_bytes(dib[32..36].try_into().ok()?) as usize;
    let mut off = header_size;
    // BI_BITFIELDS (3) on a 40-byte BITMAPINFOHEADER stores 3 DWORD color masks right after the header.
    if header_size == 40 && compression == 3 {
        off += 12;
    }
    let palette = if clr_used != 0 {
        clr_used * 4
    } else if bpp <= 8 {
        (1usize << bpp) * 4
    } else {
        0
    };
    off = off.checked_add(palette)?;
    (off < dib.len()).then_some(off)
}

/// Are all the pixels the header promises really there? Any program can put a header on the clipboard that claims more,
/// and drawing it would read past the buffer. Only uncompressed and bitfield DIBs are taken.
fn dib_complete(dib: &[u8]) -> bool {
    let (Some((w, h)), Some(off)) = (dib_dims(dib), dib_pixel_offset(dib)) else { return false };
    let bpp = u16::from_le_bytes([dib[14], dib[15]]);
    let compression = u32::from_le_bytes([dib[16], dib[17], dib[18], dib[19]]);
    let stride = (w as u64 * bpp as u64).div_ceil(32) * 4;
    matches!(bpp, 1 | 4 | 8 | 16 | 24 | 32) && matches!(compression, 0 | 3) && stride.saturating_mul(h as u64) <= (dib.len() - off) as u64
}

/// Microsoft's `CanIncludeInClipboardHistory` format carries a DWORD: 0 forbids saving, non-zero allows it.
fn allows_history(dword_bytes: Option<&[u8]>) -> bool {
    match dword_bytes {
        Some(b) if b.len() >= 4 => u32::from_le_bytes([b[0], b[1], b[2], b[3]]) != 0,
        _ => true,
    }
}

fn trim(v: &mut Vec<Entry>) {
    // Keep pinned entries intact while enforcing MAX on unpinned history.
    while v.len() > MAX {
        if let Some(pos) = v.iter().rposition(|e| !e.pinned) {
            v.remove(pos);
        } else {
            v.truncate(MAX);
            break;
        }
    }
    // Bound total in-memory image bytes by dropping oldest unpinned images first.
    let mut total: usize = v.iter().map(Entry::image_bytes).sum();
    while total > MAX_TOTAL_IMAGE_BYTES {
        if let Some(pos) = v.iter().rposition(|e| !e.pinned && matches!(e.content, Content::Image { .. })) {
            total -= v[pos].image_bytes();
            v.remove(pos);
        } else {
            break;
        }
    }
}

/// The newest copy goes on top; a repeat moves up instead of appearing twice while keeping its pin state.
pub fn push(v: &mut Vec<Entry>, content: Content) {
    match &content {
        Content::Text(s) if s.trim().is_empty() => return,
        Content::Image { dib, w, h } if dib.is_empty() || dib.len() > MAX_IMAGE_BYTES || *w <= 0 || *h <= 0 => return,
        _ => {}
    }
    let was_pinned = if let Some(pos) = v.iter().position(|e| e.content == content) {
        v.remove(pos).pinned
    } else {
        false
    };
    v.insert(0, Entry { content, pinned: was_pinned });
    trim(v);
}

/// Toggles pin on `idx` in place without reordering the list.
pub fn toggle_pin(v: &mut [Entry], idx: usize) {
    if let Some(entry) = v.get_mut(idx) {
        entry.pinned = !entry.pinned;
    }
}

/// Removes a single entry by index.
pub fn remove(v: &mut Vec<Entry>, idx: usize) {
    if idx < v.len() {
        v.remove(idx);
    }
}

/// Clears all unpinned entries, leaving pinned items untouched (matches Windows 11).
pub fn clear(v: &mut Vec<Entry>) {
    v.retain(|e| e.pinned);
}

/// Where the pinned text entries live between runs of the bar.
fn pins_file() -> PathBuf {
    PathBuf::from(std::env::var_os("APPDATA").unwrap_or_default()).join("topbar-clipboard-pins.txt")
}

/// One pinned text as a file line: backslash, newline and carriage return escaped, so an entry with
/// line breaks still occupies exactly one line of the file.
fn escape_entry(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            _ => out.push(c),
        }
    }
    out
}

/// The inverse of [`escape_entry`]; an unknown escape stands as it was written.
fn unescape_entry(l: &str) -> String {
    let mut out = String::with_capacity(l.len());
    let mut it = l.chars();
    while let Some(c) = it.next() {
        if c == '\\' {
            match it.next() {
                Some('n') => out.push('\n'),
                Some('r') => out.push('\r'),
                Some('\\') => out.push('\\'),
                Some(other) => {
                    out.push('\\');
                    out.push(other);
                }
                None => out.push('\\'),
            }
        } else {
            out.push(c);
        }
    }
    out
}

/// The file's text: the pinned text entries, newest first, one per line. Images and unpinned entries
/// are not saved: images are big and the unpinned history belongs to the session, like Windows 11's
/// history belongs to its store while the pinned ones outlive it.
fn serialize_pins(v: &[Entry]) -> String {
    let mut s = String::new();
    for e in v {
        if e.pinned {
            if let Content::Text(t) = &e.content {
                s.push_str(&escape_entry(t));
                s.push('\n');
            }
        }
    }
    s
}

/// The pinned text entries of a saved file, newest first. Blank lines and lines that could not have
/// come from the history (empty, or longer than the copy cap) are left out.
fn parse_pins(text: &str) -> Vec<Entry> {
    text.lines().filter(|l| !l.is_empty()).filter_map(|l| {
        let t = unescape_entry(l);
        (!t.trim().is_empty() && t.chars().count() <= MAX_TEXT_UNITS).then_some(Entry { content: Content::Text(t), pinned: true })
    }).collect()
}

/// Saves the pinned text entries of the current history. Called after every change of the pin set.
fn persist() {
    HIST.with_borrow(|v| {
        let _ = std::fs::write(pins_file(), serialize_pins(v));
    });
}

/// The pins of the last session come back when the bar starts; a copy already in the history wins.
fn load_pins() {
    let Ok(text) = std::fs::read_to_string(pins_file()) else { return };
    let pins = parse_pins(&text);
    HIST.with_borrow_mut(|v| {
        for e in pins {
            if !v.iter().any(|x| x.content == e.content) {
                v.push(e);
            }
        }
    });
}

fn format(name: &str) -> u32 {
    let w: Vec<u16> = name.encode_utf16().chain([0]).collect();
    unsafe { RegisterClipboardFormatW(w.as_ptr()) }
}

/// Posted to the bar when a copy has been read: `read_done` keeps it.
pub const READ: u32 = WM_APP + 61;
/// A navigation key forwarded from the low-level hook. The panel is WS_EX_NOACTIVATE and never takes the focus,
/// so it cannot receive WM_KEYDOWN itself; the hook posts this instead (same trick as the Alt+Tab switcher).
pub const KEY: u32 = WM_APP + 62;
/// Panel hwnd exposed to the hook thread; the panel state itself is thread-local on the UI thread.
static PANEL_HW: AtomicIsize = AtomicIsize::new(0);
const CLOSE_TIMER: usize = 1;
static READING: AtomicBool = AtomicBool::new(false);
static AGAIN: AtomicBool = AtomicBool::new(false);
static READ_OUT: Mutex<Vec<Content>> = Mutex::new(Vec::new());

/// WM_CLIPBOARDUPDATE. Asking for the data can wait for the app that copied it (it may render it only when asked), and a
/// busy one held the bar meanwhile: the clipboard is read on a thread of its own, one copy after the other.
pub unsafe fn on_update(bar: HWND) {
    AGAIN.store(true, Ordering::SeqCst);
    if READING.swap(true, Ordering::SeqCst) {
        return; // the reader looks again when it is done
    }
    let bar = bar as usize;
    let started = std::thread::Builder::new().name("clipboard".into()).spawn(move || loop {
        while AGAIN.swap(false, Ordering::SeqCst) {
            if let Some(c) = unsafe { read() } {
                READ_OUT.lock().unwrap_or_else(|e| e.into_inner()).push(c);
                unsafe { PostMessageW(bar as HWND, READ, 0, 0) };
            }
        }
        READING.store(false, Ordering::SeqCst);
        // a copy that came in between the last look and now
        if !AGAIN.load(Ordering::SeqCst) || READING.swap(true, Ordering::SeqCst) {
            break;
        }
    });
    if started.is_err() {
        READING.store(false, Ordering::SeqCst);
    }
}

/// The copies the reader has kept go into the history, on the bar's thread.
pub unsafe fn read_done() {
    let fresh = std::mem::take(&mut *READ_OUT.lock().unwrap_or_else(|e| e.into_inner()));
    if fresh.is_empty() {
        return;
    }
    HIST.with_borrow_mut(|v| fresh.into_iter().for_each(|c| push(v, c)));
    if let Some(hw) = PANEL.with_borrow(|p| p.as_ref().map(|s| s.hwnd)) {
        resize_and_repaint(hw);
    }
}

/// Windows' own clipboard history joins the panel the first time it opens (patch 1): the shell's recent
/// texts merge in, and a copy already here keeps its place and pin (`push` dedupes). Images stay ours:
/// the shell keeps them as streams we would have to decode a second time. Runs off the bar's thread, and
/// the results arrive the way a copy does (`READ`). A no-op when the shell's history is switched off.
fn import_system_history(bar: usize) {
    use windows::ApplicationModel::DataTransfer::Clipboard;
    let _ = unsafe { windows::Win32::System::Com::CoInitializeEx(None, windows::Win32::System::Com::COINIT_MULTITHREADED) };
    let Ok(op) = Clipboard::GetHistoryItemsAsync() else { return };
    // the shell answers fast: wait by polling the results themselves (no async-status types needed)
    let mut res = None;
    for _ in 0..10 {
        std::thread::sleep(std::time::Duration::from_millis(120));
        if let Ok(r) = op.GetResults() { res = Some(r); break; }
    }
    let Some(res) = res else { return };
    let items = res.Items();
    let Ok(items) = items else { return };
    let mut fresh: Vec<(i64, Content)> = vec![];
    for i in 0..items.Size().unwrap_or(0) {
        let Ok(item) = items.GetAt(i) else { break };
        let (Ok(view), Ok(when)) = (item.Content(), item.Timestamp()) else { continue };
        let Ok(true) = view.Contains(&windows::core::HSTRING::from("Text")) else { continue };
        let Ok(top) = view.GetTextAsync() else { continue };
        let mut got = None;
        for _ in 0..10 {
            std::thread::sleep(std::time::Duration::from_millis(120));
            if let Ok(t) = top.GetResults() { got = Some(t); break; }
        }
        let Some(text) = got else { continue };
        let s = text.to_string_lossy().to_string();
        if s.trim().is_empty() {
            continue;
        }
        fresh.push((when.UniversalTime, Content::Text(s)));
    }
    fresh.sort_by_key(|(t, _)| *t);
    for (_, c) in fresh.into_iter().rev() {
        READ_OUT.lock().unwrap_or_else(|e| e.into_inner()).push(c);
    }
    unsafe { PostMessageW(bar as HWND, READ, 0, 0) };
}

/// The new text or image, unless the copying app asked clipboard history not to keep it.
unsafe fn read() -> Option<Content> {
    let excluded = ["ExcludeClipboardContentFromMonitorProcessing", "Clipboard Viewer Ignore"].iter().any(|f| IsClipboardFormatAvailable(format(f)) != 0);
    let has_text = IsClipboardFormatAvailable(CF_UNICODETEXT) != 0;
    let has_dib = IsClipboardFormatAvailable(CF_DIB) != 0;
    let has_dibv5 = IsClipboardFormatAvailable(CF_DIBV5) != 0;
    let has_hdrop = IsClipboardFormatAvailable(CF_HDROP) != 0;
    if excluded || (!has_text && !has_dib && !has_dibv5 && !has_hdrop) {
        return None;
    }
    // it may be open elsewhere for a moment
    if !(0..5).any(|i| {
        if i > 0 {
            std::thread::sleep(std::time::Duration::from_millis(30));
        }
        OpenClipboard(null_mut()) != 0
    }) {
        return None;
    }
    let can_include_fmt = format("CanIncludeInClipboardHistory");
    let mut allowed = true;
    if IsClipboardFormatAvailable(can_include_fmt) != 0 {
        let h = GetClipboardData(can_include_fmt);
        if !h.is_null() {
            let len = GlobalSize(h as _);
            let p = GlobalLock(h as _) as *const u8;
            if !p.is_null() {
                allowed = allows_history(Some(std::slice::from_raw_parts(p, len.min(4))));
                GlobalUnlock(h as _);
            }
        }
    }
    let mut captured = None;
    if allowed && has_text {
        let h = GetClipboardData(CF_UNICODETEXT);
        if !h.is_null() {
            let p = GlobalLock(h as _) as *const u16;
            if !p.is_null() {
                let n = (0..(GlobalSize(h as _) / 2).min(MAX_TEXT_UNITS + 1)).take_while(|&i| *p.add(i) != 0).count();
                let s = if n <= MAX_TEXT_UNITS { String::from_utf16_lossy(std::slice::from_raw_parts(p, n)) } else { String::new() };
                GlobalUnlock(h as _);
                if !s.trim().is_empty() {
                    captured = Some(Content::Text(s));
                }
            }
        }
    }
    if allowed && captured.is_none() && has_dib {
        let h = GetClipboardData(CF_DIB);
        if !h.is_null() {
            let len = GlobalSize(h as _);
            if (40..=MAX_IMAGE_BYTES).contains(&len) {
                let p = GlobalLock(h as _) as *const u8;
                if !p.is_null() {
                    let bytes = std::slice::from_raw_parts(p, len).to_vec();
                    GlobalUnlock(h as _);
                    if let Some((w, h)) = dib_dims(&bytes).filter(|_| dib_complete(&bytes)) {
                        captured = Some(Content::Image { dib: bytes, w, h });
                    }
                }
            }
        }
    }
    if allowed && captured.is_none() && !has_dib && has_dibv5 {
        // the V5 header is a superset of BITMAPINFOHEADER: the same preview and paste-back
        // path consumes it as long as it is uncompressed (dib_complete only takes those)
        let h = GetClipboardData(CF_DIBV5);
        if !h.is_null() {
            let len = GlobalSize(h as _);
            if (124..=MAX_IMAGE_BYTES).contains(&len) {
                let p = GlobalLock(h as _) as *const u8;
                if !p.is_null() {
                    let bytes = std::slice::from_raw_parts(p, len).to_vec();
                    GlobalUnlock(h as _);
                    if let Some((w, hh)) = dib_dims(&bytes).filter(|_| dib_complete(&bytes)) {
                        captured = Some(Content::Image { dib: bytes, w, h: hh });
                    }
                }
            }
        }
    }
    if allowed && captured.is_none() && !has_text && !has_dib && !has_dibv5 && has_hdrop {
        // an image file copied in Explorer: the shell history shows it, so does the panel now
        if let Some(c) = image_from_hdrop() {
            captured = Some(c);
        }
    }
    CloseClipboard();
    captured
}

/// The first image file on an HDROP copy, decoded into the panel's DIB shape.
unsafe fn image_from_hdrop() -> Option<Content> {
    let h = GetClipboardData(CF_HDROP);
    if h.is_null() {
        return None;
    }
    let len = GlobalSize(h as _);
    if len < 20 {
        return None;
    }
    let p = GlobalLock(h as _) as *const u8;
    if p.is_null() {
        return None;
    }
    let bytes = std::slice::from_raw_parts(p, len);
    let pfiles = u32::from_le_bytes(bytes[0..4].try_into().ok()?) as usize;
    let fwide = u32::from_le_bytes(bytes[16..20].try_into().ok()?) != 0;
    let mut names: Vec<String> = Vec::new();
    if fwide && pfiles < len && pfiles % 2 == 0 {
        let rest = std::slice::from_raw_parts(p.add(pfiles) as *const u16, (len - pfiles) / 2);
        let mut s = rest;
        loop {
            let nul = s.iter().position(|&c| c == 0)?;
            let name = String::from_utf16_lossy(&s[..nul]);
            s = &s[nul + 1..];
            if name.is_empty() {
                break;
            }
            names.push(name);
            if names.len() >= 64 {
                break;
            }
        }
    }
    GlobalUnlock(h as _);
    let picked = names
        .into_iter()
        .find(|n| {
            image_ext(std::path::Path::new(n))
                && std::fs::metadata(n).map(|m| m.len() <= MAX_IMAGE_BYTES as u64 && m.is_file()).unwrap_or(false)
        })
        .and_then(|n| unsafe { dib_from_image_file(&n) })
        .map(|(dib, w, h)| Content::Image { dib, w, h });
    picked
}

fn image_ext(p: &std::path::Path) -> bool {
    matches!(
        p.extension().and_then(|e| e.to_str()).map(|e| e.to_ascii_lowercase()).as_deref(),
        Some("bmp" | "gif" | "jpg" | "jpeg" | "jfif" | "png" | "tif" | "tiff")
    )
}

fn gdiplus_start() {
    use windows_sys::Win32::Graphics::GdiPlus::{GdiplusStartup, GdiplusStartupInput};
    static ON: std::sync::Once = std::sync::Once::new();
    ON.call_once(|| unsafe {
        let mut input: GdiplusStartupInput = zeroed();
        input.GdiplusVersion = 1;
        let mut token = 0usize;
        GdiplusStartup(&mut token, &input, null_mut());
    });
}

/// GDI+ decode of an image file into the same bytes a CF_DIB copy gives: a 40-byte
/// BITMAPINFOHEADER followed by bottom-up BGRA pixels, so the preview and the paste-back
/// keep one code path.
unsafe fn dib_from_image_file(path: &str) -> Option<(Vec<u8>, i32, i32)> {
    use windows_sys::Win32::Graphics::GdiPlus::{GdipCreateHBITMAPFromBitmap, GdipDisposeImage, GdipLoadImageFromFile, GpImage};
    gdiplus_start();
    let wide: Vec<u16> = path.encode_utf16().chain(std::iter::once(0)).collect();
    let mut img: *mut GpImage = null_mut();
    if GdipLoadImageFromFile(wide.as_ptr(), &mut img) != 0 || img.is_null() {
        return None;
    }
    let mut bmp: HBITMAP = null_mut();
    let ok = GdipCreateHBITMAPFromBitmap(img as *mut _, &mut bmp, 0xFF00_0000u32) == 0 && !bmp.is_null();
    GdipDisposeImage(img);
    if !ok {
        return None;
    }
    let out = (|| {
        let mut b: BITMAP = zeroed();
        if GetObjectW(bmp as _, size_of::<BITMAP>() as i32, &mut b as *mut _ as *mut _) == 0 {
            return None;
        }
        let (w, hh) = (b.bmWidth, b.bmHeight);
        if w <= 0 || hh <= 0 {
            return None;
        }
        let mut bi: BITMAPINFO = zeroed();
        bi.bmiHeader = BITMAPINFOHEADER { biSize: size_of::<BITMAPINFOHEADER>() as u32, biWidth: w, biHeight: -hh, biPlanes: 1, biBitCount: 32, ..zeroed() };
        let mut px = vec![0u8; w as usize * hh as usize * 4];
        let dc = GetDC(null_mut());
        let lines = GetDIBits(dc, bmp, 0, hh as u32, px.as_mut_ptr().cast(), &mut bi, DIB_RGB_COLORS);
        ReleaseDC(null_mut(), dc);
        if lines != hh {
            return None;
        }
        // top-down rows flipped to bottom-up under a plain 40-byte header
        let stride = w as usize * 4;
        let mut hdr: BITMAPINFOHEADER = zeroed();
        hdr.biSize = 40;
        hdr.biWidth = w;
        hdr.biHeight = hh;
        hdr.biPlanes = 1;
        hdr.biBitCount = 32;
        hdr.biSizeImage = px.len() as u32;
        let mut out = Vec::with_capacity(40 + px.len());
        out.extend_from_slice(std::slice::from_raw_parts(&hdr as *const BITMAPINFOHEADER as *const u8, 40));
        for row in (0..hh as usize).rev() {
            out.extend_from_slice(&px[row * stride..(row + 1) * stride]);
        }
        Some((out, w, hh))
    })();
    DeleteObject(bmp);
    out
}

unsafe fn set_bytes(bar: HWND, fmt: u32, bytes: &[u8]) -> bool {
    let g = GlobalAlloc(GMEM_MOVEABLE, bytes.len());
    if g.is_null() {
        return false;
    }
    let p = GlobalLock(g) as *mut u8;
    std::ptr::copy_nonoverlapping(bytes.as_ptr(), p, bytes.len());
    GlobalUnlock(g);
    if OpenClipboard(bar) == 0 {
        GlobalFree(g);
        return false;
    }
    EmptyClipboard();
    let ok = !SetClipboardData(fmt, g as _).is_null(); // the clipboard owns the memory from here on
    CloseClipboard();
    if !ok {
        GlobalFree(g);
    }
    ok
}

/// Reads up to `max_chars` characters of Unicode clipboard text without allocating unbounded buffers.
pub(crate) unsafe fn get_text_capped(hw: HWND, max_chars: usize) -> Option<String> {
    if max_chars == 0 || IsClipboardFormatAvailable(CF_UNICODETEXT) == 0 || OpenClipboard(hw) == 0 {
        return None;
    }
    let h = GetClipboardData(CF_UNICODETEXT);
    let mut s = None;
    if !h.is_null() {
        let p = GlobalLock(h as _) as *const u16;
        if !p.is_null() {
            // Allow up to 2 UTF-16 code units per requested char for surrogate pairs.
            let cap = (GlobalSize(h as _) / 2).min(max_chars.saturating_mul(2));
            let n = (0..cap).take_while(|&i| *p.add(i) != 0).count();
            s = Some(String::from_utf16_lossy(std::slice::from_raw_parts(p, n)).chars().take(max_chars).collect());
            GlobalUnlock(h as _);
        }
    }
    CloseClipboard();
    s
}

pub(crate) unsafe fn set_text(bar: HWND, s: &str) -> bool {
    let w: Vec<u16> = s.encode_utf16().chain([0]).collect();
    let bytes = std::slice::from_raw_parts(w.as_ptr() as *const u8, w.len() * 2);
    set_bytes(bar, CF_UNICODETEXT, bytes)
}

unsafe fn set_entry(bar: HWND, entry: &Entry) -> bool {
    match &entry.content {
        Content::Text(s) => set_text(bar, s),
        Content::Image { dib, .. } => set_bytes(bar, CF_DIB, dib),
    }
}

/// Text preview formatted cleanly for multi-line card display (collapses excessive blank lines/tabs).
fn preview_text(s: &str) -> String {
    let mut lines = Vec::new();
    for line in s.lines() {
        let trimmed = line.trim();
        if !trimmed.is_empty() {
            lines.push(trimmed.split_whitespace().collect::<Vec<_>>().join(" "));
            if lines.len() == 4 {
                break;
            }
        }
    }
    let joined = if lines.is_empty() {
        s.split_whitespace().collect::<Vec<_>>().join(" ")
    } else {
        lines.join("\n")
    };
    if joined.chars().count() > 240 {
        format!("{}…", joined.chars().take(240).collect::<String>())
    } else {
        joined
    }
}

/// Scales `(w, h)` proportionally to fit inside `(max_w, max_h)`.
fn fit_image(w: i32, h: i32, max_w: i32, max_h: i32) -> (i32, i32) {
    if w <= 0 || h <= 0 || max_w <= 0 || max_h <= 0 {
        return (max_w.max(1), max_h.max(1));
    }
    let s = (max_w as f32 / w as f32).min(max_h as f32 / h as f32).min(1.0);
    (((w as f32 * s).round() as i32).max(1), ((h as f32 * s).round() as i32).max(1))
}

/// Clamps a `(w, h)` popup into the monitor's work area `work` with an 8px margin.
fn clamp_to_work(x: i32, y: i32, w: i32, h: i32, work: RECT) -> (i32, i32) {
    let min_x = work.left + 8;
    let max_x = (work.right - w - 8).max(min_x);
    let min_y = work.top + 8;
    let max_y = (work.bottom - h - 8).max(min_y);
    (x.clamp(min_x, max_x), y.clamp(min_y, max_y))
}

/// Logical height of all cards stacked, and panel logical height.
fn content_and_panel_h(v: &[Entry]) -> (i32, i32) {
    if v.is_empty() {
        return (0, HEAD_H + EMPTY_H);
    }
    let cards: i32 = v.iter().map(|e| e.card_height() + CARD_GAP).sum::<i32>() + 6;
    let total = (HEAD_H + cards).clamp(HEAD_H + TEXT_CARD_H + 18, PANEL_MAX_H);
    (cards, total)
}

fn max_scroll(v: &[Entry], panel_h: i32) -> i32 {
    let (content_h, _) = content_and_panel_h(v);
    let view_h = (panel_h - HEAD_H).max(0);
    (content_h - view_h).max(0)
}

fn rc(l: i32, t: i32, r: i32, b: i32) -> RECT {
    RECT { left: crate::sc(l), top: crate::sc(t), right: crate::sc(r), bottom: crate::sc(b) }
}

fn pt_in(r: RECT, x: i32, y: i32) -> bool {
    x >= r.left && x < r.right && y >= r.top && y < r.bottom
}

fn close_btn_rect() -> RECT {
    rc(PANEL_W - 34, 6, PANEL_W - 10, 26)
}

/// Right edge aligns flush with the clipboard cards (`PANEL_W - PAD_X`).
fn clear_btn_rect() -> RECT {
    rc(PANEL_W - PAD_X - 88, 30, PANEL_W - PAD_X, 56)
}

/// Logical `(top, bottom)` of each card inside the scroll container (before scroll offset).
fn card_spans(v: &[Entry]) -> Vec<(i32, i32)> {
    let mut y = 2;
    v.iter()
        .map(|e| {
            let h = e.card_height();
            let span = (y, y + h);
            y += h + CARD_GAP;
            span
        })
        .collect()
}

// ------------------------------------------------------------- the filter ---

fn filter_btn_rect() -> RECT {
    rc(PANEL_W - PAD_X - 124, 30, PANEL_W - PAD_X - 94, 56)
}

/// The unfolded filter drop-down, and the rect of each of its four rows.
fn filter_popup_rect() -> RECT {
    rc(PANEL_W - PAD_X - 170, 60, PANEL_W - PAD_X - 94, 60 + 4 * 30)
}

fn filter_item_rects() -> Vec<RECT> {
    let base = filter_popup_rect();
    (0..4)
        .map(|k| RECT { top: base.top + k * crate::sc(30), bottom: base.top + (k + 1) * crate::sc(30), ..base })
        .collect()
}

fn filter_of() -> u8 {
    PANEL.with_borrow(|p| p.as_ref().map_or(0, |s| s.filter))
}

fn filter_open() -> bool {
    PANEL.with_borrow(|p| p.as_ref().is_some_and(|s| s.filter_open))
}

/// The visible slice of the history as real indices (0 all, 1 pinned, 2 text, 3 images).
fn view_indices(v: &[Entry], filter: u8) -> Vec<usize> {
    match filter {
        1 => v.iter().enumerate().filter(|(_, e)| e.pinned).map(|(i, _)| i).collect(),
        2 => v.iter().enumerate().filter(|(_, e)| matches!(e.content, Content::Text(_))).map(|(i, _)| i).collect(),
        3 => v.iter().enumerate().filter(|(_, e)| matches!(e.content, Content::Image { .. })).map(|(i, _)| i).collect(),
        _ => (0..v.len()).collect(),
    }
}

fn view_content_and_panel_h(view: &[usize], v: &[Entry]) -> (i32, i32) {
    let cards: i32 = view.iter().map(|&i| v[i].card_height() + CARD_GAP).sum::<i32>() + 6;
    let total = (HEAD_H + cards).clamp(HEAD_H + TEXT_CARD_H + 18, PANEL_MAX_H);
    (cards, total)
}

fn view_max_scroll(view: &[usize], v: &[Entry], panel_h: i32) -> i32 {
    let (content_h, _) = view_content_and_panel_h(view, v);
    let view_h = (panel_h - HEAD_H).max(0);
    (content_h - view_h).max(0)
}

/// Card spans over the filtered view.
fn view_card_spans(view: &[usize], v: &[Entry]) -> Vec<(i32, i32)> {
    let mut y = 2;
    view.iter()
        .map(|&i| {
            let h = v[i].card_height();
            let span = (y, y + h);
            y += h + CARD_GAP;
            span
        })
        .collect()
}

/// Device-px scrollbar thumb; the single source both the paint and the drag use.
fn thumb_rect(view: &[usize], v: &[Entry], panel_h: i32, scroll: i32) -> Option<RECT> {
    let ms = view_max_scroll(view, v, panel_h);
    if ms <= 0 {
        return None;
    }
    let (content_h, _) = view_content_and_panel_h(view, v);
    let track_t = crate::sc(HEAD_H) + crate::sc(4);
    let track_h = (crate::sc(panel_h) - crate::sc(6) - track_t - crate::sc(4)).max(1);
    let view_h = crate::sc(panel_h - HEAD_H);
    let thumb_h = ((track_h as f32 * view_h as f32 / content_h.max(1) as f32) as i32).clamp(crate::sc(24), track_h);
    let thumb_y = track_t + ((track_h - thumb_h) as f32 * (scroll as f32 / ms as f32)) as i32;
    Some(RECT { left: crate::sc(PANEL_W) - crate::sc(6), top: thumb_y, right: crate::sc(PANEL_W) - crate::sc(3), bottom: thumb_y + thumb_h })
}

fn card_rects(top: i32, bottom: i32, scroll: i32) -> (RECT, RECT, RECT) {
    let t = HEAD_H + top - scroll;
    let b = HEAD_H + bottom - scroll;
    let card = rc(PAD_X, t, PANEL_W - PAD_X, b);
    let rx = PANEL_W - PAD_X - 8 - BTN_SZ;
    let rem = rc(rx, t + 8, rx + BTN_SZ, t + 8 + BTN_SZ);
    let pin = rc(rx, b - 8 - BTN_SZ, rx + BTN_SZ, b - 8);
    (card, rem, pin)
}

fn hit_test(v: &[Entry], scroll: i32, panel_h: i32, x: i32, y: i32) -> Option<Hit> {
    if pt_in(close_btn_rect(), x, y) {
        return Some(Hit::Close);
    }
    if filter_open() {
        // while the drop-down is up, only it and the button itself are clickable;
        // a click anywhere else closes it (handled on BUTTONDOWN) and hits nothing
        if pt_in(filter_btn_rect(), x, y) {
            return Some(Hit::Filter);
        }
        for (k, fr) in filter_item_rects().into_iter().enumerate() {
            if pt_in(fr, x, y) {
                return Some(Hit::FilterPick(k as u8));
            }
        }
        return None;
    }
    if pt_in(filter_btn_rect(), x, y) {
        return Some(Hit::Filter);
    }
    if v.iter().any(|e| !e.pinned) && pt_in(clear_btn_rect(), x, y) {
        return Some(Hit::Clear);
    }
    let filter = filter_of();
    let view = view_indices(v, filter);
    if let Some(bar) = thumb_rect(&view, v, panel_h, scroll) {
        // a wide grab strip: the drawn thumb is 3 px, a thumb that cannot be caught is worse
        if x >= bar.left - crate::sc(8) && y >= bar.top - 2 && y < bar.bottom + 2 {
            return Some(Hit::Thumb);
        }
    }
    let view_top = crate::sc(HEAD_H);
    let view_bot = crate::sc(panel_h);
    if y < view_top || y >= view_bot {
        return None;
    }
    for (i, (top, bottom)) in view_card_spans(&view, v).into_iter().enumerate() {
        let ri = view[i]; // hits carry the real history index, not the filtered position
        let (card, rem, pin) = card_rects(top, bottom, scroll);
        if card.bottom <= view_top || card.top >= view_bot {
            continue;
        }
        if pt_in(rem, x, y) {
            return Some(Hit::Remove(ri));
        }
        if pt_in(pin, x, y) {
            return Some(Hit::Pin(ri));
        }
        if pt_in(card, x, y) {
            return Some(Hit::Card(ri));
        }
    }
    None
}

unsafe fn mk_font(px: i32, weight: i32, face: &str) -> HFONT {
    let mut lf: LOGFONTW = zeroed();
    lf.lfHeight = -crate::sc(px);
    lf.lfWeight = weight;
    lf.lfQuality = CLEARTYPE_QUALITY;
    for (dst, src) in lf.lfFaceName.iter_mut().zip(face.encode_utf16()) {
        *dst = src;
    }
    CreateFontIndirectW(&lf)
}

/// Spawns near the mouse cursor, clamped to that cursor's monitor work area (multi-monitor safe).
unsafe fn cursor_origin(pw: i32, ph: i32) -> (i32, i32) {
    let mut pt = POINT { x: 0, y: 0 };
    GetCursorPos(&mut pt);
    let mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    let mut mi: MONITORINFO = zeroed();
    mi.cbSize = size_of::<MONITORINFO>() as u32;
    let want_x = pt.x - pw / 2;
    let want_y = pt.y + crate::sc(14);
    if GetMonitorInfoW(mon, &mut mi) != 0 {
        clamp_to_work(want_x, want_y, pw, ph, mi.rcWork)
    } else {
        (want_x.max(8), want_y.max(8))
    }
}

unsafe fn close_panel() {
    PANEL_HW.store(0, Ordering::SeqCst);
    if let Some(st) = PANEL.take() {
        if !st.hwnd.is_null() {
            KillTimer(st.hwnd, CLOSE_TIMER);
            DestroyWindow(st.hwnd);
        }
    }
}

unsafe fn apply_window_style(hw: HWND, pw_px: i32, ph_px: i32) {
    let st = crate::style();
    let dark: i32 = (!st.light()) as i32;
    let _ = DwmSetWindowAttribute(hw, 20, &dark as *const i32 as _, 4);
    let corner: i32 = if st.square() { 1 } else { 2 }; // DWMWCP_DONOTROUND / DWMWCP_ROUND
    let dwm = DwmSetWindowAttribute(hw, 33, &corner as *const i32 as _, 4) == 0;
    if st.square() || dwm {
        SetWindowRgn(hw, null_mut(), 1);
    } else {
        SetWindowRgn(hw, CreateRoundRectRgn(0, 0, pw_px + 1, ph_px + 1, crate::sc(14), crate::sc(14)), 1);
    }
    let border = crate::pal().line;
    let _ = DwmSetWindowAttribute(hw, 34, &border as *const u32 as _, 4);
}

/// Resizes the panel in place, preserving any position the user dragged it to (only clamping if growth overflows).
unsafe fn resize_and_repaint(hw: HWND) {
    let ph = HIST.with_borrow(|v| {
        let view = view_indices(v, filter_of());
        let (_, ph) = view_content_and_panel_h(&view, v);
        PANEL.with_borrow_mut(|p| {
            let Some(st) = p.as_mut() else { return };
            let ms = view_max_scroll(&view, v, ph);
            st.scroll = st.scroll.clamp(0, ms);
            if v.is_empty() {
                st.sel = 0;
            } else {
                st.sel = st.sel.min(v.len() - 1);
            }
        });
        ph
    });
    let (pw_px, ph_px) = (crate::sc(PANEL_W), crate::sc(ph));
    let mut wr: RECT = zeroed();
    if GetWindowRect(hw, &mut wr) != 0 {
        let pt = POINT { x: (wr.left + wr.right) / 2, y: (wr.top + wr.bottom) / 2 };
        let mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        let mut mi: MONITORINFO = zeroed();
        mi.cbSize = size_of::<MONITORINFO>() as u32;
        if GetMonitorInfoW(mon, &mut mi) != 0 {
            let (cx, cy) = clamp_to_work(wr.left, wr.top, pw_px, ph_px, mi.rcWork);
            if cx != wr.left || cy != wr.top {
                SetWindowPos(hw, HWND_TOPMOST, cx, cy, pw_px, ph_px, SWP_NOACTIVATE);
            } else {
                SetWindowPos(hw, HWND_TOPMOST, 0, 0, pw_px, ph_px, SWP_NOMOVE | SWP_NOACTIVATE);
            }
        } else {
            SetWindowPos(hw, HWND_TOPMOST, 0, 0, pw_px, ph_px, SWP_NOMOVE | SWP_NOACTIVATE);
        }
    } else {
        SetWindowPos(hw, HWND_TOPMOST, 0, 0, pw_px, ph_px, SWP_NOMOVE | SWP_NOACTIVATE);
    }
    apply_window_style(hw, pw_px, ph_px);
    InvalidateRect(hw, null(), 0);
}

unsafe fn ensure_visible(sel: usize) {
    HIST.with_borrow(|v| {
        let spans = card_spans(v);
        let Some(&(top, bottom)) = spans.get(sel) else { return };
        let (_, ph) = content_and_panel_h(v);
        let view_h = ph - HEAD_H;
        let ms = max_scroll(v, ph);
        PANEL.with_borrow_mut(|p| {
            let Some(st) = p.as_mut() else { return };
            if top < st.scroll {
                st.scroll = top.max(0);
            } else if bottom > st.scroll + view_h {
                st.scroll = (bottom - view_h).clamp(0, ms);
            }
        });
    });
}

unsafe fn paste_index(idx: usize) {
    let picked = HIST.with_borrow(|v| v.get(idx).cloned());
    let ctx = PANEL.with_borrow(|p| p.as_ref().map(|s| (s.bar, s.target)));
    close_panel();
    if let (Some(entry), Some((bar, target))) = (picked, ctx) {
        if set_entry(bar, &entry) && !target.is_null() {
            crate::force_fg(target);
            crate::keys(&[VK_CONTROL, b'V' as u16]);
        }
    }
}

/// Win+V: opens (or toggles closed) the Windows 11-style clipboard history panel near the mouse cursor.
pub unsafe fn show(bar: HWND, _cx: i32) {
    if PANEL.with_borrow(|p| p.is_some()) {
        close_panel();
        return;
    }
    let target = GetForegroundWindow();
    let hi = GetModuleHandleW(null());
    let cls = crate::wide("WinRustClipboard");
    if !CLASS_READY.replace(true) {
        let wc = WNDCLASSW {
            lpfnWndProc: Some(proc),
            hInstance: hi,
            hCursor: LoadCursorW(null_mut(), IDC_ARROW),
            lpszClassName: cls.as_ptr(),
            ..zeroed()
        };
        RegisterClassW(&wc);
    }
    let (_, ph) = HIST.with_borrow(|v| {
        let view = view_indices(v, filter_of());
        view_content_and_panel_h(&view, v)
    });
    let (pw_px, ph_px) = (crate::sc(PANEL_W), crate::sc(ph));
    let (x, y) = cursor_origin(pw_px, ph_px);
    let hw = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        cls.as_ptr(),
        null(),
        WS_POPUP | WS_CLIPCHILDREN,
        x,
        y,
        pw_px,
        ph_px,
        null_mut(),
        null_mut(),
        hi,
        null(),
    );
    if hw.is_null() {
        return;
    }
    apply_window_style(hw, pw_px, ph_px);

    PANEL.set(Some(PanelState { hwnd: hw, bar, target, scroll: 0, sel: 0, hover: None, tracking: false, dragging: false, thumb_grab: None, clear_armed: false, filter: 0, filter_open: false }));
    PANEL_HW.store(hw as isize, Ordering::SeqCst);
    ShowWindow(hw, SW_SHOWNOACTIVATE); // never take the foreground: Start (or any input window) stays active
    SetTimer(hw, CLOSE_TIMER, 120, None); // a no-activate panel gets no WA_INACTIVE: watch outside clicks instead
    InvalidateRect(hw, null(), 0);
    // the shell's own history joins once per open: a slow query never holds the panel back (patch 1)
    let bar_id = bar as usize;
    let _ = std::thread::Builder::new().name("clipboard-history".into()).spawn(move || import_system_history(bar_id));
}

unsafe fn draw_card_border(dc: HDC, r: RECT, fill_c: u32, border_c: u32, border_px: i32, rad: i32) {
    if crate::style().light() && !crate::style().square() {
        crate::fill(dc, RECT { top: r.top + crate::sc(1), bottom: r.bottom + crate::sc(2), ..r }, crate::mix(crate::pal().bg, crate::pal().dim, 0.16), rad);
    }
    crate::fill(dc, r, border_c, rad);
    let inner = RECT {
        left: r.left + border_px,
        top: r.top + border_px,
        right: r.right - border_px,
        bottom: r.bottom - border_px,
    };
    if inner.right > inner.left && inner.bottom > inner.top {
        crate::fill(dc, inner, fill_c, (rad - border_px).max(0));
    }
}

unsafe fn draw_dib_preview(dc: HDC, dib: &[u8], w: i32, h: i32, dst: RECT) {
    let Some(px_off) = dib_pixel_offset(dib) else { return };
    let (dw, dh) = fit_image(w, h, dst.right - dst.left, dst.bottom - dst.top);
    let left = dst.left;
    let top = dst.top + ((dst.bottom - dst.top) - dh) / 2;
    let img_rc = RECT { left, top, right: left + dw, bottom: top + dh };

    let saved = SaveDC(dc);
    if !crate::style().square() {
        let rgn = CreateRoundRectRgn(img_rc.left, img_rc.top, img_rc.right + 1, img_rc.bottom + 1, crate::sc(8), crate::sc(8));
        if !rgn.is_null() {
            ExtSelectClipRgn(dc, rgn, RGN_AND);
            DeleteObject(rgn);
        }
    }
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, null_mut());
    StretchDIBits(
        dc,
        img_rc.left,
        img_rc.top,
        dw,
        dh,
        0,
        0,
        w,
        h,
        dib.as_ptr().add(px_off) as *const _,
        dib.as_ptr() as *const BITMAPINFO,
        DIB_RGB_COLORS,
        SRCCOPY,
    );
    RestoreDC(dc, saved);
}

unsafe fn paint(hw: HWND) {
    let mut ps: PAINTSTRUCT = zeroed();
    let wdc = BeginPaint(hw, &mut ps);
    let mut cr: RECT = zeroed();
    GetClientRect(hw, &mut cr);
    let (w, h) = (cr.right.max(1), cr.bottom.max(1));

    let dc = CreateCompatibleDC(wdc);
    let bmp = CreateCompatibleBitmap(wdc, w, h);
    let old_bmp = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT as i32);

    let p = crate::pal();
    let light = crate::style().light();
    let bg = p.bg;
    let card_bg = winrust_common::style::card();
    let card_hover = if light { crate::mix(card_bg, p.accent, 0.06) } else { crate::mix(card_bg, p.text, 0.05) };
    let card_edge = if light { crate::mix(bg, p.line, 0.9) } else { crate::mix(card_bg, p.text, 0.08) };

    let outer_edge = if light { crate::mix(bg, p.dim, 0.3) } else { crate::mix(bg, p.text, 0.12) };
    crate::fill(dc, cr, outer_edge, 0);
    let inner_cr = RECT { left: 1, top: 1, right: (w - 1).max(1), bottom: (h - 1).max(1) };
    crate::fill(dc, inner_cr, bg, 0);
    winrust_common::style::backdrop(dc, inner_cr, crate::sc(100) as f32 / 100.0);

    let ui = winrust_common::style::ui_face();
    let ico = winrust_common::style::icon_face();
    let f_title = mk_font(15, FW_SEMIBOLD as i32, ui);
    let f_body = mk_font(13, FW_NORMAL as i32, ui);
    let f_small = mk_font(11, FW_NORMAL as i32, ui);
    let f_btn = mk_font(12, FW_MEDIUM as i32, ui);
    let f_glyph = mk_font(13, FW_NORMAL as i32, ico);
    let f_glyph_lg = mk_font(16, FW_NORMAL as i32, ico);

    let (scroll, sel, hover) = PANEL.with_borrow(|st| st.as_ref().map_or((0, 0, None), |s| (s.scroll, s.sel, s.hover)));

    // Top drag pill handle (matches Windows 11 clipboard flyout).
    crate::fill(dc, rc(PANEL_W / 2 - 18, 10, PANEL_W / 2 + 18, 13), crate::mix(bg, p.dim, 0.45), crate::sc(3));

    // Close × button at top-right.
    let close_rc = close_btn_rect();
    if hover == Some(Hit::Close) {
        crate::fill(dc, close_rc, crate::mix(bg, p.text, 0.10), crate::sc(6));
    }
    SelectObject(dc, f_glyph);
    crate::text(dc, "\u{E711}", close_rc, if hover == Some(Hit::Close) { p.text } else { p.dim }, DT_CENTER);

    // Header row: Clipboard icon + title on left, "Clear all" flush with card right edge.
    SelectObject(dc, f_glyph_lg);
    crate::text(dc, "\u{E77F}", rc(PAD_X, 30, PAD_X + 22, 56), p.accent, DT_CENTER);
    SelectObject(dc, f_title);
    let title = winrust_common::t!("Буфер обмена", "Clipboard", ja: "クリップボード", pt: "Área de transferência", zh: "剪贴板", es: "Portapapeles", de: "Zwischenablage", fr: "Presse-papiers", tr: "Pano", tw: "剪貼簿", uk: "Буфер обміну");
    crate::text(dc, title, rc(PAD_X + 26, 30, PANEL_W - PAD_X - 128, 56), p.text, DT_LEFT);

    // the filter button: a small funnel in the header, tinted while a filter is active
    let f_on = filter_of() != 0;
    let flt_rc = filter_btn_rect();
    let flt_hot = hover == Some(Hit::Filter);
    if flt_hot || filter_open() {
        crate::fill(dc, flt_rc, crate::mix(bg, p.text, 0.10), crate::sc(6));
    }
    SelectObject(dc, f_glyph);
    crate::text(dc, "\u{E71C}", flt_rc, if f_on { p.accent } else if flt_hot { p.text } else { p.dim }, DT_CENTER);

    HIST.with_borrow(|v| {
        let filter = filter_of();
        let view = view_indices(v, filter);
        let armed = PANEL.with_borrow(|p| p.as_ref().is_some_and(|s| s.clear_armed));
        if !v.is_empty() {
            let clr_rc = clear_btn_rect();
            let has_unpinned = v.iter().any(|e| !e.pinned);
            let clr_label = if armed {
                winrust_common::t!("Ещё раз — очистить", "Click again to clear", ja: "もう一度でクリア", pt: "Clique de novo para limpar", zh: "再次点击以清除", es: "Pulsa otra vez para borrar", de: "Erneut klicken zum Leeren", fr: "Recliquer pour effacer", tr: "Temizlemek için tekrar tıkla", tw: "再次點擊以清除", uk: "Ще раз — очистити")
            } else {
                winrust_common::t!("Очистить всё", "Clear all", ja: "すべてクリア", pt: "Limpar tudo", zh: "全部清除", es: "Borrar todo", de: "Alle löschen", fr: "Tout effacer", tr: "Hepsini temizle", tw: "全部清除", uk: "Очистити все")
            };
            let hot = has_unpinned && hover == Some(Hit::Clear);
            let cfill = if armed { crate::mix(card_bg, crate::BAD, 0.22) } else if hot { crate::mix(card_bg, p.text, 0.08) } else { card_bg };
            draw_card_border(dc, clr_rc, cfill, if armed { crate::BAD } else { card_edge }, if armed { 2 } else { 1 }, crate::sc(6));
            SelectObject(dc, f_btn);
            crate::text(dc, clr_label, clr_rc, if armed { crate::BAD } else if has_unpinned { p.text } else { p.dim }, DT_CENTER);
        }

        let (_, panel_h) = view_content_and_panel_h(&view, v);
        if view.is_empty() {
            SelectObject(dc, f_glyph_lg);
            crate::text(dc, "\u{E77F}", rc(0, HEAD_H + 30, PANEL_W, HEAD_H + 62), p.dim, DT_CENTER);
            SelectObject(dc, f_title);
            let empty_t = if v.is_empty() {
                winrust_common::t!("Буфер обмена пуст", "Nothing here yet", ja: "履歴は空です", pt: "Nada aqui ainda", zh: "剪贴板为空", es: "El portapapeles está vacío", de: "Zwischenablage ist leer", fr: "Presse-papiers vide", tr: "Pano geçmişi boş", tw: "剪貼簿是空的", uk: "Буфер обміну порожній")
            } else {
                winrust_common::t!("Под фильтр ничего не подошло", "Nothing matches the filter", ja: "フィルタに一致なし", pt: "Nada corresponde ao filtro", zh: "没有符合筛选的内容", es: "Nada coincide con el filtro", de: "Nichts passt zum Filter", fr: "Rien ne correspond au filtre", tr: "Filtreyle eşleşen yok", tw: "沒有符合篩選的內容", uk: "Під фільтр нічого не підходить")
            };
            crate::text(dc, empty_t, rc(PAD_X, HEAD_H + 66, PANEL_W - PAD_X, HEAD_H + 92), p.text, DT_CENTER);
            if v.is_empty() {
                SelectObject(dc, f_small);
                let empty_s = empty_hint(winrust_common::shortcuts::get(winrust_common::shortcuts::Action::BarSnip));
                let sr = rc(PAD_X + 12, HEAD_H + 96, PANEL_W - PAD_X - 12, HEAD_H + 146);
                winrust_common::dwrite::draw_text(dc, &empty_s, sr, p.dim, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
            }
            return;
        }

        // Clip card list strictly below the header so scrolling never bleeds over the title.
        let view_top = crate::sc(HEAD_H);
        let view_bot = h - crate::sc(6);
        let saved = SaveDC(dc);
        IntersectClipRect(dc, 0, view_top, w, view_bot);

        for (i, (top, bottom)) in view_card_spans(&view, v).into_iter().enumerate() {
            let ri = view[i];
            let (card, rem_rc, pin_rc) = card_rects(top, bottom, scroll);
            if card.bottom <= view_top || card.top >= view_bot {
                continue;
            }
            let entry = &v[ri];
            let is_sel = ri == sel;
            let is_hot = matches!(hover, Some(Hit::Card(j) | Hit::Remove(j) | Hit::Pin(j)) if j == ri);
            let bg_c = if is_hot { card_hover } else { card_bg };
            let (b_col, b_px) = if is_sel { (p.accent, crate::sc(2).max(2)) } else { (card_edge, 1) };
            draw_card_border(dc, card, bg_c, b_col, b_px, crate::sc(10));

            let content_r = RECT {
                left: card.left + crate::sc(12),
                top: card.top + crate::sc(9),
                right: rem_rc.left - crate::sc(8),
                bottom: card.bottom - crate::sc(9),
            };
            match &entry.content {
                Content::Text(s) => {
                    SelectObject(dc, f_body);
                    winrust_common::dwrite::draw_text(dc, &preview_text(s), content_r, p.text, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
                Content::Image { dib, w: iw, h: ih } => {
                    let img_area = RECT { bottom: content_r.bottom - crate::sc(16), ..content_r };
                    draw_dib_preview(dc, dib, *iw, *ih, img_area);
                    SelectObject(dc, f_small);
                    let dim_rc = RECT { top: content_r.bottom - crate::sc(15), ..content_r };
                    let tag = winrust_common::t!("Изображение", "Image", ja: "画像", pt: "Imagem", zh: "图片", es: "Imagen", de: "Bild", fr: "Image", tr: "Görsel", tw: "圖片", uk: "Зображення");
                    crate::text(dc, &format!("{tag} · {iw}×{ih}"), dim_rc, p.dim, DT_LEFT);
                }
            }

            // Right-column action buttons: Remove (×) on top, Pin on bottom (matching Win11 layout).
            let rem_hot = hover == Some(Hit::Remove(i));
            if rem_hot {
                crate::fill(dc, rem_rc, crate::mix(bg_c, crate::BAD, 0.22), crate::sc(6));
            }
            SelectObject(dc, f_glyph);
            crate::text(dc, "\u{E711}", rem_rc, if rem_hot { crate::BAD } else { p.dim }, DT_CENTER);

            let pin_hot = hover == Some(Hit::Pin(i));
            if entry.pinned {
                crate::fill(dc, pin_rc, crate::mix(bg_c, p.accent, if pin_hot { 0.28 } else { 0.16 }), crate::sc(6));
            } else if pin_hot {
                crate::fill(dc, pin_rc, crate::mix(bg_c, p.text, 0.10), crate::sc(6));
            }
            // \u{E718} = Pin (angled), \u{E840} = Pinned (solid/upright) in Segoe MDL2 / Fluent Icons.
            crate::text(dc, if entry.pinned { "\u{E840}" } else { "\u{E718}" }, pin_rc, if entry.pinned { p.accent } else if pin_hot { p.text } else { p.dim }, DT_CENTER);
        }

        // Subtle scrollbar thumb when content exceeds viewport.
        if let Some(bar_rc) = thumb_rect(&view, v, panel_h, scroll) {
            crate::fill(dc, bar_rc, crate::mix(bg, p.dim, 0.55), crate::sc(3));
        }

        RestoreDC(dc, saved);
    });

    // the unfolded filter drop-down: drawn last so it sits on top of the cards
    if filter_open() {
        let pop = filter_popup_rect();
        draw_card_border(dc, pop, bg, card_edge, 1, crate::sc(8));
        let labels = [
            winrust_common::t!("Все", "All", ja: "すべて", pt: "Tudo", zh: "全部", es: "Todo", de: "Alle", fr: "Tout", tr: "Tümü", tw: "全部", uk: "Усі"),
            winrust_common::t!("Закреплённые", "Pinned", ja: "ピン留め", pt: "Fixados", zh: "已固定", es: "Fijados", de: "Angepinnt", fr: "Épinglés", tr: "Sabitlenenler", tw: "已釘選", uk: "Закріплені"),
            winrust_common::t!("Текст", "Text", ja: "テキスト", pt: "Texto", zh: "文本", es: "Texto", de: "Text", fr: "Texte", tr: "Metin", tw: "文字", uk: "Текст"),
            winrust_common::t!("Изображения", "Images", ja: "画像", pt: "Imagens", zh: "图片", es: "Imágenes", de: "Bilder", fr: "Images", tr: "Görseller", tw: "圖片", uk: "Зображення"),
        ];
        SelectObject(dc, f_btn);
        for (k, (fr, label)) in filter_item_rects().into_iter().zip(labels).enumerate() {
            let active = filter_of() as usize == k;
            if hover == Some(Hit::FilterPick(k as u8)) {
                crate::fill(dc, fr, crate::mix(bg, p.text, 0.08), 0);
            }
            crate::text(dc, label, RECT { left: fr.left + crate::sc(10), right: fr.right - crate::sc(10), ..fr }, if active { p.accent } else { p.text }, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    }

    BitBlt(wdc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    for f in [f_title, f_body, f_small, f_btn, f_glyph, f_glyph_lg] {
        DeleteObject(f as _);
    }
    SelectObject(dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(hw, &ps);
}

unsafe fn current_hit(x: i32, y: i32) -> Option<Hit> {
    HIST.with_borrow(|v| {
        let (_, ph) = content_and_panel_h(v);
        let scroll = PANEL.with_borrow(|p| p.as_ref().map_or(0, |s| s.scroll));
        hit_test(v, scroll, ph, x, y)
    })
}

unsafe fn on_key(hw: HWND, vk: u16) {
    let len = HIST.with_borrow(Vec::len);
    match vk {
        VK_ESCAPE => close_panel(),
        VK_UP if len > 0 => {
            let next = PANEL.with_borrow_mut(|p| {
                let st = p.as_mut()?;
                st.sel = st.sel.saturating_sub(1);
                Some(st.sel)
            });
            if let Some(s) = next {
                ensure_visible(s);
                InvalidateRect(hw, null(), 0);
            }
        }
        VK_DOWN if len > 0 => {
            let next = PANEL.with_borrow_mut(|p| {
                let st = p.as_mut()?;
                st.sel = (st.sel + 1).min(len - 1);
                Some(st.sel)
            });
            if let Some(s) = next {
                ensure_visible(s);
                InvalidateRect(hw, null(), 0);
            }
        }
        VK_RETURN if len > 0 => {
            if let Some(s) = PANEL.with_borrow(|p| p.as_ref().map(|st| st.sel)) {
                paste_index(s);
            }
        }
        VK_DELETE if len > 0 => {
            if let Some(s) = PANEL.with_borrow(|p| p.as_ref().map(|st| st.sel)) {
                HIST.with_borrow_mut(|v| remove(v, s));
                persist();
                resize_and_repaint(hw);
            }
        }
        _ => {}
    }
}

unsafe extern "system" fn proc(hw: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    let x = (lp & 0xffff) as i16 as i32;
    let y = ((lp >> 16) & 0xffff) as i16 as i32;
    match msg {
        WM_ERASEBKGND => 1,
        WM_PAINT => {
            paint(hw);
            0
        }
        WM_MOUSEACTIVATE => MA_NOACTIVATE as LRESULT, // a click (or hover activation) must never focus us
        WM_TIMER if wp == CLOSE_TIMER => {
            // A no-activate panel never gets WA_INACTIVE, so light-dismiss by polling for a click
            // outside our rect. Skip while dragging: the pointer legitimately leaves the rect then.
            let dragging = PANEL.with_borrow(|p| p.as_ref().is_some_and(|s| s.dragging));
            if !dragging && GetAsyncKeyState(VK_LBUTTON as i32) < 0 {
                let mut pt: POINT = zeroed();
                let mut rc: RECT = zeroed();
                if GetCursorPos(&mut pt) != 0 && GetWindowRect(hw, &mut rc) != 0 && PtInRect(&rc, pt) == 0 {
                    close_panel();
                }
            }
            0
        }
        KEY => {
            on_key(hw, wp as u16);
            0
        }
        WM_MOUSEMOVE => {
            // a thumb drag moves the scroll with the pointer (device px here, logical ms below)
            let thumb_drag = PANEL.with_borrow(|p| p.as_ref().is_some_and(|s| s.thumb_grab.is_some()));
            if thumb_drag && (wp & 0x0001) != 0 { // MK_LBUTTON
                PANEL.with_borrow_mut(|p| {
                    if let Some(st) = p.as_mut() {
                        let grab = st.thumb_grab.unwrap_or(0);
                        HIST.with_borrow(|v| {
                            let view = view_indices(v, st.filter);
                            let (_, ph) = view_content_and_panel_h(&view, v);
                            let ms = view_max_scroll(&view, v, ph);
                            if let Some(bar) = thumb_rect(&view, v, ph, st.scroll) {
                                let track_t = crate::sc(HEAD_H) + crate::sc(4);
                                let track_h = (crate::sc(ph) - crate::sc(6) - track_t - crate::sc(4)).max(1);
                                let th = (bar.bottom - bar.top).max(1);
                                let ratio = ((y - track_t - grab) as f32 / (track_h - th).max(1) as f32).clamp(0.0, 1.0);
                                st.scroll = (ratio * ms as f32) as i32;
                            }
                        });
                    }
                });
                InvalidateRect(hw, null(), 0);
                return 0;
            }
            let hit = current_hit(x, y);
            let mut need_paint = false;
            PANEL.with_borrow_mut(|p| {
                if let Some(st) = p.as_mut() {
                    if !st.tracking {
                        let mut tme = TRACKMOUSEEVENT { cbSize: size_of::<TRACKMOUSEEVENT>() as u32, dwFlags: TME_LEAVE, hwndTrack: hw, dwHoverTime: 0 };
                        TrackMouseEvent(&mut tme);
                        st.tracking = true;
                    }
                    if st.hover != hit {
                        st.hover = hit;
                        need_paint = true;
                    }
                }
            });
            if need_paint {
                InvalidateRect(hw, null(), 0);
            }
            0
        }
        crate::WM_MOUSELEAVE => {
            PANEL.with_borrow_mut(|p| {
                if let Some(st) = p.as_mut() {
                    st.tracking = false;
                    st.hover = None;
                }
            });
            InvalidateRect(hw, null(), 0);
            0
        }
        WM_LBUTTONDOWN => {
            let hit = current_hit(x, y);
            // the scrollbar thumb: capture the pointer and follow it until the button goes up
            if hit == Some(Hit::Thumb) {
                PANEL.with_borrow_mut(|p| {
                    if let Some(st) = p.as_mut() {
                        HIST.with_borrow(|v| {
                            let view = view_indices(v, st.filter);
                            let (_, ph) = view_content_and_panel_h(&view, v);
                            if let Some(bar) = thumb_rect(&view, v, ph, st.scroll) {
                                st.thumb_grab = Some(y - bar.top);
                                st.dragging = true; // hold the light-dismiss off while dragging
                            }
                        });
                    }
                });
                SetCapture(hw);
                return 0;
            }
            if filter_open() {
                // any click that is not the drop-down itself closes it and hits nothing else
                if !matches!(hit, Some(Hit::FilterPick(_)) | Some(Hit::Filter)) {
                    PANEL.with_borrow_mut(|p| {
                        if let Some(st) = p.as_mut() {
                            st.filter_open = false;
                        }
                    });
                    InvalidateRect(hw, null(), 0);
                }
                return 0;
            }
            // Clicking empty space in the header lets the user drag the panel smoothly.
            if hit.is_none() && y < crate::sc(HEAD_H) {
                ReleaseCapture();
                PANEL.with_borrow_mut(|p| {
                    if let Some(st) = p.as_mut() {
                        st.dragging = true;
                    }
                });
                SendMessageW(hw, WM_NCLBUTTONDOWN, HTCAPTION as WPARAM, 0); // modal until the drag ends
                PANEL.with_borrow_mut(|p| {
                    if let Some(st) = p.as_mut() {
                        st.dragging = false;
                    }
                });
            }
            0
        }
        WM_LBUTTONUP => {
            if PANEL.with_borrow(|p| p.as_ref().is_some_and(|s| s.thumb_grab.is_some())) {
                ReleaseCapture();
                PANEL.with_borrow_mut(|p| {
                    if let Some(st) = p.as_mut() {
                        st.thumb_grab = None;
                        st.dragging = false;
                    }
                });
                InvalidateRect(hw, null(), 0);
                return 0;
            }
            let hit = current_hit(x, y);
            // any interaction that is not the Clear button itself disarms the double-check
            if !matches!(hit, Some(Hit::Clear)) {
                PANEL.with_borrow_mut(|p| {
                    if let Some(st) = p.as_mut() {
                        st.clear_armed = false;
                    }
                });
            }
            match hit {
                Some(Hit::Close) => close_panel(),
                Some(Hit::Filter) => {
                    PANEL.with_borrow_mut(|p| {
                        if let Some(st) = p.as_mut() {
                            st.filter_open = !st.filter_open;
                        }
                    });
                    InvalidateRect(hw, null(), 0);
                }
                Some(Hit::FilterPick(k)) => {
                    PANEL.with_borrow_mut(|p| {
                        if let Some(st) = p.as_mut() {
                            st.filter_open = false;
                            st.filter = k;
                            st.scroll = 0;
                        }
                    });
                    resize_and_repaint(hw);
                }
                Some(Hit::Clear) => {
                    let armed = PANEL.with_borrow(|p| p.as_ref().is_some_and(|s| s.clear_armed));
                    if !armed {
                        PANEL.with_borrow_mut(|p| {
                            if let Some(st) = p.as_mut() {
                                st.clear_armed = true; // the first press only asks: the button turns red
                            }
                        });
                        InvalidateRect(hw, null(), 0);
                    } else {
                        PANEL.with_borrow_mut(|p| {
                            if let Some(st) = p.as_mut() {
                                st.clear_armed = false;
                            }
                        });
                        HIST.with_borrow_mut(clear); // clear() keeps the pinned entries
                        resize_and_repaint(hw);
                    }
                }
                Some(Hit::Remove(i)) => {
                    HIST.with_borrow_mut(|v| remove(v, i));
                    persist();
                    resize_and_repaint(hw);
                }
                Some(Hit::Pin(i)) => {
                    HIST.with_borrow_mut(|v| toggle_pin(v, i));
                    persist();
                    resize_and_repaint(hw);
                }
                Some(Hit::Card(i)) => paste_index(i),
                _ => {}
            }
            0
        }
        WM_CAPTURECHANGED => {
            // the drag lost the capture (a window opened over us): stop following the pointer
            PANEL.with_borrow_mut(|p| {
                if let Some(st) = p.as_mut() {
                    st.thumb_grab = None;
                    st.dragging = false;
                }
            });
            InvalidateRect(hw, null(), 0);
            0
        }
        WM_RBUTTONUP => {
            if let Some(Hit::Card(i) | Hit::Pin(i) | Hit::Remove(i)) = current_hit(x, y) {
                HIST.with_borrow_mut(|v| toggle_pin(v, i));
                persist();
                resize_and_repaint(hw);
            }
            0
        }
        WM_MBUTTONUP => {
            if let Some(Hit::Card(i) | Hit::Pin(i) | Hit::Remove(i)) = current_hit(x, y) {
                HIST.with_borrow_mut(|v| remove(v, i));
                persist();
                resize_and_repaint(hw);
            }
            0
        }
        WM_MOUSEWHEEL => {
            let delta = (wp >> 16) as i16 as i32;
            HIST.with_borrow(|v| {
                let view = view_indices(v, filter_of());
                let (_, ph) = view_content_and_panel_h(&view, v);
                let ms = view_max_scroll(&view, v, ph);
                PANEL.with_borrow_mut(|p| {
                    if let Some(st) = p.as_mut() {
                        st.scroll = (st.scroll - delta / 3).clamp(0, ms);
                    }
                });
            });
            InvalidateRect(hw, null(), 0);
            0
        }
        winrust_common::touch::WM_GESTURENOTIFY => {
            winrust_common::touch::allow_vertical_pan(hw);
            DefWindowProcW(hw, msg, wp, lp)
        }
        winrust_common::touch::WM_GESTURE => {
            if let Some(dy) = winrust_common::touch::vertical_pan_logical(hw, lp, crate::sc(96).max(96) as u32) {
                if dy != 0 {
                    HIST.with_borrow(|v| {
                        let view = view_indices(v, filter_of());
                        let (_, ph) = view_content_and_panel_h(&view, v);
                        let ms = view_max_scroll(&view, v, ph);
                        PANEL.with_borrow_mut(|p| {
                            if let Some(st) = p.as_mut() {
                                st.scroll = st.scroll.saturating_add(dy).clamp(0, ms);
                            }
                        });
                    });
                    InvalidateRect(hw, null(), 0);
                }
                0
            } else {
                DefWindowProcW(hw, msg, wp, lp)
            }
        }
        WM_KEYDOWN => {
            on_key(hw, wp as u16);
            0
        }
        WM_DESTROY => {
            PANEL.with_borrow_mut(|p| {
                if p.as_ref().is_some_and(|s| s.hwnd == hw) {
                    *p = None;
                    PANEL_HW.store(0, Ordering::SeqCst);
                }
            });
            0
        }
        _ => DefWindowProcW(hw, msg, wp, lp),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fake_dib(w: i32, h: i32, fill: u8) -> Vec<u8> {
        let mut b = vec![0u8; 64];
        b[0..4].copy_from_slice(&40u32.to_le_bytes());
        b[4..8].copy_from_slice(&w.to_le_bytes());
        b[8..12].copy_from_slice(&h.to_le_bytes());
        b[14..16].copy_from_slice(&32u16.to_le_bytes());
        b[40..].fill(fill);
        b
    }

    #[test]
    fn history_keeps_newest_first_without_repeats() {
        let mut v = vec![];
        for s in ["a", "b", "a", " ", "c"] {
            push(&mut v, Content::Text(s.to_string()));
        }
        let texts: Vec<&str> = v.iter().map(|e| match &e.content { Content::Text(s) => s.as_str(), _ => "" }).collect();
        assert_eq!(texts, ["c", "a", "b"]);
        for i in 0..40 {
            push(&mut v, Content::Text(i.to_string()));
        }
        assert_eq!(v.len(), 25);
        assert_eq!(v[0].content, Content::Text("39".into()));
        assert_eq!(preview_text("x\n  y\tz"), "x\ny z");
        assert!(preview_text(&"й".repeat(300)).ends_with('…'));
    }

    #[test]
    fn dib_must_hold_the_pixels_it_claims() {
        assert!(dib_complete(&fake_dib(2, -3, 1))); // 24 bytes of pixels after the header
        assert!(!dib_complete(&fake_dib(10000, 10000, 1)));
        assert!(!dib_complete(&fake_dib(2, 4, 1)));
        assert!(!dib_complete(&[0u8; 10]));
    }

    #[test]
    fn images_are_stored_deduplicated_and_parsed() {
        let mut v = vec![];
        let d1 = fake_dib(1920, -1080, 1);
        let d2 = fake_dib(800, 600, 2);
        assert_eq!(dib_dims(&d1), Some((1920, 1080)));
        assert_eq!(dib_dims(&d2), Some((800, 600)));
        assert_eq!(dib_dims(&[0u8; 10]), None);
        assert_eq!(dib_pixel_offset(&d1), Some(40));
        assert_eq!(fit_image(1920, 1080, 200, 100), (178, 100));

        push(&mut v, Content::Image { dib: d1.clone(), w: 1920, h: 1080 });
        push(&mut v, Content::Text("hello".into()));
        push(&mut v, Content::Image { dib: d1.clone(), w: 1920, h: 1080 });
        assert_eq!(v.len(), 2);
        assert_eq!(v[0].content, Content::Image { dib: d1, w: 1920, h: 1080 });
    }

    #[test]
    fn pin_stays_in_place_and_clear_never_wipes_pinned_items() {
        let mut v = vec![];
        push(&mut v, Content::Text("one".into()));
        push(&mut v, Content::Text("two".into()));
        push(&mut v, Content::Text("three".into()));
        // Order: three (0), two (1), one (2) -> pin "one" stays at index 2
        toggle_pin(&mut v, 2);
        assert!(v[2].pinned);
        assert_eq!(v[0].content, Content::Text("three".into()));
        assert_eq!(v[2].content, Content::Text("one".into()));

        // New copy goes to index 0; pinned "one" shifts down naturally and stays pinned
        push(&mut v, Content::Text("four".into()));
        assert_eq!(v[0].content, Content::Text("four".into()));
        assert_eq!(v[3].content, Content::Text("one".into()));
        assert!(v[3].pinned);

        // Remove "four"
        remove(&mut v, 0);
        assert_eq!(v[0].content, Content::Text("three".into()));

        // Clear removes unpinned items and NEVER wipes pinned items even if clicked again
        clear(&mut v);
        assert_eq!(v.len(), 1);
        assert_eq!(v[0].content, Content::Text("one".into()));
        clear(&mut v);
        assert_eq!(v.len(), 1);
        assert_eq!(v[0].content, Content::Text("one".into()));
    }

    #[test]
    fn filter_view_slices_and_hits_carry_real_indices() {
        let mut v = vec![];
        push(&mut v, Content::Text("t1".into())); // 0
        push(&mut v, Content::Image { dib: vec![1, 2, 3], w: 1, h: 1 }); // 1
        push(&mut v, Content::Text("t2".into())); // 2
        toggle_pin(&mut v, 1);
        assert_eq!(view_indices(&v, 0), vec![0, 1, 2]);
        assert_eq!(view_indices(&v, 1), vec![1]); // pinned: the image card
        assert_eq!(view_indices(&v, 2), vec![0, 2]); // text only
        assert_eq!(view_indices(&v, 3), vec![1]); // images only
        // the panel height follows the filtered slice, not the whole history
        assert_eq!(view_content_and_panel_h(&view_indices(&v, 1), &v), content_and_panel_h(&v[1..2]));
        // an unknown filter value degrades to the full list rather than an empty panel
        assert_eq!(view_indices(&v, 9), vec![0, 1, 2]);
    }

    #[test]
    fn can_include_in_clipboard_history_respects_dword_value() {
        assert!(!allows_history(Some(&0u32.to_le_bytes())));
        assert!(allows_history(Some(&1u32.to_le_bytes())));
        assert!(allows_history(None));
        assert!(allows_history(Some(&[0, 0])));
    }

    #[test]
    fn clamp_to_work_keeps_panel_on_cursor_monitor() {
        // Secondary monitor to the right: x = 1920..3840, y = 0..1040
        let work = RECT { left: 1920, top: 0, right: 3840, bottom: 1040 };
        assert_eq!(clamp_to_work(2500, 400, 356, 300, work), (2500, 400));
        assert_eq!(clamp_to_work(3700, 900, 356, 300, work), (3476, 732));
        assert_eq!(clamp_to_work(1900, -20, 356, 300, work), (1928, 8));
    }

    #[test]
    fn empty_hint_follows_snip_shortcut() {
        use winrust_common::shortcuts::{Action, MOD_ALT, MOD_SHIFT, NONE, Shortcut};
        assert!(empty_hint(Action::BarSnip.default()).contains("Win+Shift+S"));
        assert!(empty_hint(Shortcut::new(MOD_ALT | MOD_SHIFT, b'A' as u32)).contains("Alt+Shift+A"));
        let off = empty_hint(NONE);
        assert!(!off.contains("Win+Shift+S") && !off.contains("none"), "{off}");
    }

    #[test]
    fn a_pinned_text_survives_the_pins_file_round_trip() {
        let e = |t: &str| Entry { content: Content::Text(t.into()), pinned: true };
        let v = vec![e("one"), e("two\nlines with \\ backslash\rand \"quotes\" — ünïcode"), e("tab\there")];
        let text = serialize_pins(&v);
        assert_eq!(text.lines().count(), 3); // line breaks are escaped: every entry is one line
        let back = parse_pins(&text);
        assert_eq!(back.len(), 3);
        for (a, b) in v.iter().zip(&back) {
            assert_eq!(a.content, b.content);
            assert!(b.pinned);
        }
    }

    #[test]
    fn only_pinned_texts_reach_the_pins_file() {
        let v = vec![
            Entry { content: Content::Text("pinned".into()), pinned: true },
            Entry { content: Content::Text("unpinned".into()), pinned: false },
            Entry { content: Content::Image { dib: vec![0; 40], w: 1, h: 1 }, pinned: true },
        ];
        assert_eq!(serialize_pins(&v), "pinned\n");
    }

    #[test]
    fn parse_pins_leaves_out_blank_and_empty_lines() {
        assert!(parse_pins("\n \n\n").is_empty()); // a line of a space unescapes to an empty-trim text
        let back = parse_pins("kept");
        assert_eq!(back.len(), 1);
        assert_eq!(back[0].content, Content::Text("kept".into()));
        assert!(back[0].pinned);
    }
}
