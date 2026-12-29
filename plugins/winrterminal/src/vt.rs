//! vt.rs — the terminal screen: a grid of cells fed by the ConPTY output bytes (VT/ANSI).
//! Pure std on purpose: the host replica compiles this file with bare rustc
//! (`scripts/verify_replica_r23.sh`), so every test here runs on the Linux sandbox too.
//!
//! Supported (the set a shell session actually emits): C0 (CR LF BS TAB BEL), CSI cursor moves
//! (A B C D E F G H d f), erase (J K X), insert/delete (L M @ P), scroll (S T + DECSTBM regions),
//! SGR (bold, underline, reverse, 16/256/truecolor fg+bg, resets), modes (?1 app cursor keys,
//! ?25 cursor, ?2004 bracketed paste, ?1049/?47/?1047 alt screen), DECSC/DECRC (ESC 7/8),
//! RI/IND/NEL (ESC M/D/E), RIS (ESC c), OSC 0/2 window title, DSR/DA replies for the shell.
//! Unknown CSI finals, DCS and the rest are consumed and dropped, never mis-rendered.
//!
//! Wide (CJK/emoji) glyphs occupy two cells: the first carries the char with `wide` set,
//! the second is a '\0' continuation. A wide glyph at the last column leaves a blank and wraps.

pub const SCROLL_MAX: usize = 2000;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Color {
    Default,
    Idx(u8),
    Rgb(u8, u8, u8),
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Cell {
    pub ch: char,
    pub fg: Color,
    pub bg: Color,
    pub bold: bool,
    pub underline: bool,
    pub reverse: bool,
    pub wide: bool,
}

impl Cell {
    fn blank(fg: Color, bg: Color) -> Self {
        Cell { ch: ' ', fg, bg, bold: false, underline: false, reverse: false, wide: false }
    }
}

#[derive(Clone)]
pub struct Line {
    pub cells: Vec<Cell>,
}

#[derive(Clone, Copy, PartialEq)]
enum St {
    Ground,
    Esc,
    Csi,
    Osc,
    OscEsc, // saw ESC inside OSC/DCS: next '\' ends the string
    Str,    // DCS / SOS / PM / APC: swallow until ESC \ or BEL
    Charset,
}

struct Alt {
    grid: Vec<Line>,
    cx: usize,
    cy: usize,
}

pub struct Screen {
    pub cols: usize,
    pub rows: usize,
    pub grid: Vec<Line>,
    pub scrollback: Vec<Line>,
    pub cx: usize,
    pub cy: usize,
    fg: Color,
    bg: Color,
    bold: bool,
    underline: bool,
    reverse: bool,
    saved: (usize, usize),
    saved_attrs: (Color, Color, bool, bool, bool),
    alt: Option<Alt>,
    pub cursor_visible: bool,
    pub title: String,
    wrap_pending: bool,
    pub bracketed_paste: bool,
    pub app_cursor: bool,
    replies: Vec<String>,
    scroll_top: usize,
    scroll_bot: usize,
    st: St,
    params: Vec<String>,
    privm: bool,
    inters: Vec<u8>,
    osc: Vec<u8>,
    utf8: Vec<u8>,
    utf8_need: usize,
}

fn param(s: &str, i: usize, dflt: u32) -> u32 {
    s.split([':', ';'])
        .nth(i)
        .and_then(|p| p.parse::<u32>().ok())
        .unwrap_or(dflt)
}

/// Rough East-Asian wide check. Not a full Unicode width table: the ranges a terminal session
/// really prints (CJK, Hangul, Kana, fullwidth forms, emoji planes).
pub fn char_wide(c: char) -> bool {
    let u = c as u32;
    matches!(u,
        0x1100..=0x115F
        | 0x2329..=0x232A
        | 0x2E80..=0x303E
        | 0x3041..=0x33FF
        | 0x3400..=0x4DBF
        | 0x4E00..=0x9FFF
        | 0xA000..=0xA4CF
        | 0xAC00..=0xD7A3
        | 0xF900..=0xFAFF
        | 0xFE10..=0xFE19
        | 0xFE30..=0xFE6F
        | 0xFF00..=0xFF60
        | 0xFFE0..=0xFFE6
        | 0x1F300..=0x1F64F
        | 0x1F680..=0x1F6FF
        | 0x1F900..=0x1F9FF
        | 0x20000..=0x2FFFD
        | 0x30000..=0x3FFFD)
}

impl Screen {
    pub fn new(cols: usize, rows: usize) -> Self {
        let (cols, rows) = (cols.max(2), rows.max(2));
        let mut s = Screen {
            cols,
            rows,
            grid: Vec::new(),
            scrollback: Vec::new(),
            cx: 0,
            cy: 0,
            fg: Color::Default,
            bg: Color::Default,
            bold: false,
            underline: false,
            reverse: false,
            saved: (0, 0),
            saved_attrs: (Color::Default, Color::Default, false, false, false),
            alt: None,
            cursor_visible: true,
            title: String::new(),
            wrap_pending: false,
            bracketed_paste: false,
            app_cursor: false,
            replies: Vec::new(),
            scroll_top: 0,
            scroll_bot: rows - 1,
            st: St::Ground,
            params: Vec::new(),
            privm: false,
            inters: Vec::new(),
            osc: Vec::new(),
            utf8: Vec::new(),
            utf8_need: 0,
        };
        s.grid = (0..rows).map(|_| s.blank_line()).collect();
        s
    }

    fn blank_line(&self) -> Line {
        Line { cells: vec![Cell::blank(Color::Default, Color::Default); self.cols] }
    }

    fn cur_attrs(&self) -> Cell {
        let (fg, bg) = if self.reverse { (self.bg, self.fg) } else { (self.fg, self.bg) };
        Cell { ch: ' ', fg, bg, bold: self.bold, underline: self.underline, reverse: self.reverse, wide: false }
    }

    /// Resize: rebuild the grid, keep what fits (top-anchored), clamp the cursor. ConPTY repaints
    /// after a resize anyway, so no reflow.
    pub fn resize(&mut self, cols: usize, rows: usize) {
        let (cols, rows) = (cols.max(2), rows.max(2));
        if cols == self.cols && rows == self.rows {
            return;
        }
        self.cols = cols;
        self.rows = rows;
        let mut g: Vec<Line> = Vec::with_capacity(rows);
        for r in 0..rows {
            let mut line = self.blank_line();
            if let Some(old) = self.grid.get(r) {
                for c in 0..cols.min(old.cells.len()) {
                    line.cells[c] = old.cells[c];
                }
            }
            g.push(line);
        }
        self.grid = g;
        self.cx = self.cx.min(cols - 1);
        self.cy = self.cy.min(rows - 1);
        self.scroll_top = 0;
        self.scroll_bot = rows - 1;
        self.wrap_pending = false;
    }

    fn scroll_up(&mut self, n: usize) {
        let (top, bot) = (self.scroll_top, self.scroll_bot.min(self.rows - 1));
        if top > bot {
            return;
        }
        for _ in 0..n {
            let line = self.grid[top].clone();
            if top == 0 && self.alt.is_none() {
                self.scrollback.push(line);
                if self.scrollback.len() > SCROLL_MAX {
                    self.scrollback.remove(0);
                }
            }
            for r in top..bot {
                self.grid[r] = self.grid[r + 1].clone();
            }
            self.grid[bot] = self.blank_line();
        }
    }

    fn scroll_down(&mut self, n: usize) {
        let (top, bot) = (self.scroll_top, self.scroll_bot.min(self.rows - 1));
        if top > bot {
            return;
        }
        for _ in 0..n {
            for r in (top..bot).rev() {
                self.grid[r + 1] = self.grid[r].clone();
            }
            self.grid[top] = self.blank_line();
        }
    }

    fn newline(&mut self) {
        if self.cy == self.scroll_bot.min(self.rows - 1) {
            self.scroll_up(1);
        } else if self.cy + 1 < self.rows {
            self.cy += 1;
        }
    }

    fn put(&mut self, c: char) {
        let wide = char_wide(c);
        if self.wrap_pending {
            self.wrap_pending = false;
            self.cx = 0;
            self.newline();
        }
        if wide && self.cx + 1 >= self.cols {
            // does not fit: leave the last cell blank and wrap
            self.grid[self.cy].cells[self.cx] = self.cur_attrs();
            self.cx = 0;
            self.newline();
        }
        let mut cell = self.cur_attrs();
        cell.ch = c;
        cell.wide = wide;
        self.grid[self.cy].cells[self.cx] = cell;
        if wide && self.cx + 1 < self.cols {
            let mut cont = self.cur_attrs();
            cont.ch = '\0';
            self.grid[self.cy].cells[self.cx + 1] = cont;
            self.cx += 2;
        } else {
            self.cx += 1;
        }
        if self.cx >= self.cols {
            self.cx = self.cols - 1;
            self.wrap_pending = true;
        }
    }

    fn erase_line(&mut self, mode: u32) {
        let (fg, bg) = if self.reverse { (self.bg, self.fg) } else { (self.fg, self.bg) };
        let blank = Cell::blank(fg, bg);
        let line = &mut self.grid[self.cy];
        let n = self.cols;
        match mode {
            0 => for c in self.cx..n { line.cells[c] = blank; },
            1 => for c in 0..=self.cx.min(n - 1) { line.cells[c] = blank; },
            _ => for c in 0..n { line.cells[c] = blank; },
        }
    }

    fn erase_display(&mut self, mode: u32) {
        self.erase_line(mode);
        let (fg, bg) = if self.reverse { (self.bg, self.fg) } else { (self.fg, self.bg) };
        match mode {
            0 => for r in self.cy + 1..self.rows {
                self.grid[r] = Line { cells: vec![Cell::blank(fg, bg); self.cols] };
            },
            1 => for r in 0..self.cy {
                self.grid[r] = Line { cells: vec![Cell::blank(fg, bg); self.cols] };
            },
            _ => {
                for r in 0..self.rows {
                    self.grid[r] = Line { cells: vec![Cell::blank(fg, bg); self.cols] };
                }
                self.scrollback.clear();
            }
        }
    }

    // ---------- CSI handlers ----------

    fn csi_move(&mut self, dy: i32, dx: i32) {
        if dy < 0 {
            self.cy = self.cy.saturating_sub((-dy) as usize);
        } else {
            self.cy = (self.cy + dy as usize).min(self.rows - 1);
        }
        if dx < 0 {
            self.cx = self.cx.saturating_sub((-dx) as usize);
        } else {
            self.cx = (self.cx + dx as usize).min(self.cols - 1);
        }
        self.wrap_pending = false;
    }

    fn csi_col(&mut self, n: usize) {
        self.cx = (n.max(1) - 1).min(self.cols - 1);
        self.wrap_pending = false;
    }

    fn csi_row(&mut self, n: usize) {
        self.cy = (n.max(1) - 1).min(self.rows - 1);
        self.wrap_pending = false;
    }

    fn insert_lines(&mut self, n: usize) {
        if self.cy < self.scroll_top || self.cy > self.scroll_bot.min(self.rows - 1) {
            return;
        }
        let bot = self.scroll_bot.min(self.rows - 1);
        for _ in 0..n {
            for r in (self.cy..bot).rev() {
                self.grid[r + 1] = self.grid[r].clone();
            }
            self.grid[self.cy] = self.blank_line();
        }
    }

    fn delete_lines(&mut self, n: usize) {
        if self.cy < self.scroll_top || self.cy > self.scroll_bot.min(self.rows - 1) {
            return;
        }
        let bot = self.scroll_bot.min(self.rows - 1);
        for _ in 0..n {
            for r in self.cy..bot {
                self.grid[r] = self.grid[r + 1].clone();
            }
            self.grid[bot] = self.blank_line();
        }
    }

    fn insert_chars(&mut self, n: usize) {
        let blank = self.cur_attrs();
        let line = &mut self.grid[self.cy];
        for _ in 0..n {
            for c in (self.cx..self.cols - 1).rev() {
                line.cells[c + 1] = line.cells[c];
            }
            line.cells[self.cx] = blank;
        }
    }

    fn delete_chars(&mut self, n: usize) {
        let blank = self.cur_attrs();
        let line = &mut self.grid[self.cy];
        for _ in 0..n {
            for c in self.cx..self.cols - 1 {
                line.cells[c] = line.cells[c + 1];
            }
            line.cells[self.cols - 1] = blank;
        }
    }

    fn sgr(&mut self, raw: &[String]) {
        if raw.is_empty() {
            self.fg = Color::Default;
            self.bg = Color::Default;
            self.bold = false;
            self.underline = false;
            self.reverse = false;
            return;
        }
        // split each ;-param into its :-subparams ("38:5:196" style)
        let mut nums: Vec<Vec<u32>> = Vec::new();
        for p in raw {
            let v: Vec<u32> = p.split(':').map(|x| x.parse::<u32>().unwrap_or(0)).collect();
            nums.push(v);
        }
        let mut i = 0;
        while i < nums.len() {
            let first = *nums[i].first().unwrap_or(&0);
            match first {
                0 => {
                    self.fg = Color::Default;
                    self.bg = Color::Default;
                    self.bold = false;
                    self.underline = false;
                    self.reverse = false;
                }
                1 => self.bold = true,
                4 => self.underline = true,
                7 => self.reverse = true,
                22 => self.bold = false,
                24 => self.underline = false,
                27 => self.reverse = false,
                30..=37 => self.fg = Color::Idx((first - 30) as u8),
                39 => self.fg = Color::Default,
                40..=47 => self.bg = Color::Idx((first - 40) as u8),
                49 => self.bg = Color::Default,
                90..=97 => self.fg = Color::Idx((first - 90 + 8) as u8),
                100..=107 => self.bg = Color::Idx((first - 100 + 8) as u8),
                38 | 48 => {
                    let color = if nums[i].len() >= 3 {
                        match nums[i][1] {
                            5 => Some(Color::Idx(nums[i][2].min(255) as u8)),
                            2 if nums[i].len() >= 5 => {
                                Some(Color::Rgb(nums[i][2].min(255) as u8, nums[i][3].min(255) as u8, nums[i][4].min(255) as u8))
                            }
                            _ => None,
                        }
                    } else {
                        // semicolon form: 38;5;n / 38;2;r;g;b
                        match nums.get(i + 1).and_then(|v| v.first()).copied() {
                            Some(5) => {
                                let idx = nums.get(i + 2).and_then(|v| v.first()).copied().unwrap_or(0);
                                i += 2;
                                Some(Color::Idx(idx.min(255) as u8))
                            }
                            Some(2) => {
                                let get = |k: usize| nums.get(i + k).and_then(|v| v.first()).copied().unwrap_or(0);
                                let c = Color::Rgb(get(2).min(255) as u8, get(3).min(255) as u8, get(4).min(255) as u8);
                                i += 4;
                                Some(c)
                            }
                            _ => None,
                        }
                    };
                    if let Some(c) = color {
                        if first == 38 {
                            self.fg = c;
                        } else {
                            self.bg = c;
                        }
                    }
                }
                _ => {}
            }
            i += 1;
        }
    }

    fn csi_dispatch(&mut self, final_b: u8) {
        let params = std::mem::take(&mut self.params);
        let n = |i: usize, d: u32| params.get(i).map(|p| param(p, 0, d)).unwrap_or(d);
        match final_b {
            b'A' => self.csi_move(-(n(0, 1) as i32), 0),
            b'B' => self.csi_move(n(0, 1) as i32, 0),
            b'C' => self.csi_move(0, n(0, 1) as i32),
            b'D' => self.csi_move(0, -(n(0, 1) as i32)),
            b'E' => {
                self.csi_move(n(0, 1) as i32, 0);
                self.cx = 0;
            }
            b'F' => {
                self.csi_move(-(n(0, 1) as i32), 0);
                self.cx = 0;
            }
            b'G' => self.csi_col(n(0, 1) as usize),
            b'`' => self.csi_col(n(0, 1) as usize),
            b'H' | b'f' => {
                self.csi_row(n(0, 1) as usize);
                self.csi_col(n(1, 1) as usize);
            }
            b'd' => self.csi_row(n(0, 1) as usize),
            b'J' => self.erase_display(n(0, 0)),
            b'K' => self.erase_line(n(0, 0)),
            b'X' => {
                let cnt = (n(0, 1) as usize).min(self.cols - self.cx);
                for c in self.cx..self.cx + cnt {
                    self.grid[self.cy].cells[c] = self.cur_attrs();
                }
            }
            b'L' => self.insert_lines(n(0, 1) as usize),
            b'M' => self.delete_lines(n(0, 1) as usize),
            b'@' => self.insert_chars(n(0, 1) as usize),
            b'P' => self.delete_chars(n(0, 1) as usize),
            b'S' => self.scroll_up(n(0, 1) as usize),
            b'T' => self.scroll_down(n(0, 1) as usize),
            b'm' => self.sgr(&params),
            b'h' => self.set_mode(true, &params),
            b'l' => self.set_mode(false, &params),
            b'n' => match n(0, 0) {
                5 => self.replies.push("\x1b[0n".into()),
                6 => self.replies.push(format!("\x1b[{};{}R", self.cy + 1, self.cx + 1)),
                _ => {}
            },
            b'c' => self.replies.push("\x1b[?6c".into()),
            b's' => self.saved = (self.cx, self.cy),
            b'u' => {
                self.cx = self.saved.0.min(self.cols - 1);
                self.cy = self.saved.1.min(self.rows - 1);
                self.wrap_pending = false;
            }
            b'r' => {
                let top = n(0, 1).max(1) as usize;
                let bot = n(1, self.rows as u32).max(1) as usize;
                if top < bot && bot <= self.rows {
                    self.scroll_top = top - 1;
                    self.scroll_bot = bot - 1;
                    self.cx = 0;
                    self.cy = 0;
                }
            }
            b't' => {
                // window ops: report the size (18) so multiplexers do not hang
                if n(0, 0) == 18 {
                    self.replies.push(format!("\x1b[8;{};{}t", self.rows, self.cols));
                }
            }
            _ => {}
        }
    }

    fn set_mode(&mut self, on: bool, params: &[String]) {
        for p in params {
            let m = param(p, 0, 0);
            if self.privm {
                match m {
                    1 => self.app_cursor = on,
                    25 => self.cursor_visible = on,
                    2004 => self.bracketed_paste = on,
                    47 | 1047 | 1049 => self.alt_screen(on),
                    _ => {}
                }
            }
        }
    }

    fn alt_screen(&mut self, on: bool) {
        if on {
            if self.alt.is_none() {
                // the main grid is parked inside Alt while the alt screen is active
                let fresh: Vec<Line> = (0..self.rows).map(|_| self.blank_line()).collect();
                let main = std::mem::replace(&mut self.grid, fresh);
                self.alt = Some(Alt { grid: main, cx: self.cx, cy: self.cy });
                self.cx = 0;
                self.cy = 0;
                self.wrap_pending = false;
            }
        } else if let Some(a) = self.alt.take() {
            self.grid = a.grid;
            self.cx = a.cx.min(self.cols - 1);
            self.cy = a.cy.min(self.rows - 1);
            self.wrap_pending = false;
        }
    }

    fn osc_dispatch(&mut self) {
        let s = String::from_utf8_lossy(&self.osc).into_owned();
        let mut it = s.splitn(2, ';');
        match it.next().unwrap_or("").parse::<u32>() {
            Ok(0) | Ok(2) => {
                if let Some(t) = it.next() {
                    self.title = t.replace("\x07", "").chars().filter(|&c| c != '\0').collect();
                }
            }
            _ => {}
        }
    }

    fn full_reset(&mut self) {
        let (cols, rows) = (self.cols, self.rows);
        *self = Screen::new(cols, rows);
    }

    fn ground(&mut self, b: u8) {
        match b {
            b'\r' => {
                self.cx = 0;
                self.wrap_pending = false;
            }
            b'\n' | 0x0B | 0x0C => self.newline(),
            0x08 => {
                self.cx = self.cx.saturating_sub(1);
                self.wrap_pending = false;
            }
            b'\t' => {
                let next = ((self.cx / 8) + 1) * 8;
                self.cx = next.min(self.cols - 1);
            }
            _ => {} // BEL and the rest are noise
        }
    }

}

/// Feeds bytes into the screen. UTF-8 sequences split across calls are reassembled.
pub fn feed(s: &mut Screen, bytes: &[u8]) {
    for &b in bytes {
        match s.st {
            St::Ground => {
                if !s.utf8.is_empty() {
                    s.utf8.push(b);
                    if s.utf8.len() == s.utf8_need + 1 {
                        let bytes = std::mem::take(&mut s.utf8);
                        if let Ok(text) = std::str::from_utf8(&bytes) {
                            for c in text.chars() {
                                s.put(c);
                            }
                        }
                    }
                    continue;
                }
                if b == 0x1B {
                    s.st = St::Esc;
                } else {
                    let need = match b {
                        0xC2..=0xDF => 1,
                        0xE0..=0xEF => 2,
                        0xF0..=0xF4 => 3,
                        _ => 0,
                    };
                    if need > 0 {
                        s.utf8 = vec![b];
                        s.utf8_need = need;
                    } else if b < 0x20 || b == 0x7F {
                        s.ground(b); // C0: CR LF BS TAB and friends
                    } else {
                        s.put(b as char);
                    }
                }
            }
            St::Esc => match b {
                b'[' => {
                    s.params.clear();
                    s.privm = false;
                    s.inters.clear();
                    s.st = St::Csi;
                }
                b']' => {
                    s.osc.clear();
                    s.st = St::Osc;
                }
                b'P' | b'X' | b'^' | b'_' => s.st = St::Str,
                b'(' | b')' | b'*' | b'+' | b'%' | b'#' => s.st = St::Charset,
                b'7' => {
                    s.saved = (s.cx, s.cy);
                    s.saved_attrs = (s.fg, s.bg, s.bold, s.underline, s.reverse);
                    s.st = St::Ground;
                }
                b'8' => {
                    s.cx = s.saved.0.min(s.cols - 1);
                    s.cy = s.saved.1.min(s.rows - 1);
                    let (f, b2, bo, u, r) = s.saved_attrs;
                    s.fg = f;
                    s.bg = b2;
                    s.bold = bo;
                    s.underline = u;
                    s.reverse = r;
                    s.wrap_pending = false;
                    s.st = St::Ground;
                }
                b'D' => {
                    s.newline();
                    s.st = St::Ground;
                }
                b'M' => {
                    if s.cy == s.scroll_top {
                        s.scroll_down(1);
                    } else {
                        s.cy = s.cy.saturating_sub(1);
                    }
                    s.st = St::Ground;
                }
                b'E' => {
                    s.cx = 0;
                    s.newline();
                    s.st = St::Ground;
                }
                b'c' => {
                    s.full_reset();
                }
                _ => s.st = St::Ground,
            },
            St::Charset => s.st = St::Ground,
            St::Csi => match b {
                b'0'..=b'9' | b';' | b':' => {
                    if b == b';' || s.params.is_empty() {
                        s.params.push(String::new());
                    }
                    if b != b';' {
                        s.params.last_mut().unwrap().push(b as char);
                    }
                }
                b'?' | b'>' | b'<' | b'=' => {
                    if b == b'?' {
                        s.privm = true;
                    }
                }
                0x20..=0x2F => s.inters.push(b),
                0x40..=0x7E => {
                    s.csi_dispatch(b);
                    s.st = St::Ground;
                }
                _ => s.st = St::Ground,
            },
            St::Osc => match b {
                0x07 => {
                    s.osc_dispatch();
                    s.st = St::Ground;
                }
                0x1B => s.st = St::OscEsc,
                _ => {
                    if s.osc.len() < 4096 {
                        s.osc.push(b);
                    }
                }
            },
            St::OscEsc => {
                if b == b'\\' {
                    if s.osc.first() != Some(&b'P') {
                        s.osc_dispatch();
                    }
                    s.st = St::Ground;
                } else {
                    s.st = St::Str;
                }
            }
            St::Str => match b {
                0x07 => s.st = St::Ground,
                0x1B => s.st = St::OscEsc,
                _ => {}
            },
        }
    }
}

impl Screen {
    /// Answers the shell produced (DSR/DA/size): flush these to the pty input.
    pub fn take_replies(&mut self) -> Vec<String> {
        std::mem::take(&mut self.replies)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scr(cols: usize, rows: usize) -> Screen {
        Screen::new(cols, rows)
    }
    fn put_str(s: &mut Screen, t: &str) {
        feed(s, t.as_bytes());
    }
    fn at(s: &Screen, r: usize, c: usize) -> char {
        s.grid[r].cells[c].ch
    }

    #[test]
    fn plain_text_lands_at_the_cursor() {
        let mut s = scr(80, 24);
        put_str(&mut s, "hello");
        assert_eq!(at(&s, 0, 0), 'h');
        assert_eq!(at(&s, 0, 4), 'o');
        assert_eq!((s.cx, s.cy), (5, 0));
    }

    #[test]
    fn crlf_moves_down_and_home() {
        let mut s = scr(80, 24);
        put_str(&mut s, "a\r\nb");
        assert_eq!(at(&s, 1, 0), 'b');
    }

    #[test]
    fn wrap_at_the_right_edge() {
        let mut s = scr(4, 24);
        put_str(&mut s, "abcdefg");
        assert_eq!(at(&s, 0, 0), 'a');
        assert_eq!(at(&s, 1, 0), 'e');
        assert_eq!(at(&s, 1, 1), 'f');
        assert_eq!(at(&s, 1, 2), 'g');
    }

    #[test]
    fn sgr_basic_and_bright() {
        let mut s = scr(80, 24);
        put_str(&mut s, "\x1b[31m\x1b[1mX\x1b[91mY");
        assert_eq!(s.grid[0].cells[0].fg, Color::Idx(1));
        assert!(s.grid[0].cells[0].bold);
        assert_eq!(s.grid[0].cells[1].fg, Color::Idx(9));
    }

    #[test]
    fn sgr_256_and_rgb_and_colon_rgb() {
        let mut s = scr(80, 24);
        put_str(&mut s, "\x1b[38;5;196mX\x1b[48;2;10;20;30mY");
        assert_eq!(s.grid[0].cells[0].fg, Color::Idx(196));
        assert_eq!(s.grid[0].cells[1].bg, Color::Rgb(10, 20, 30));
        let mut s2 = scr(80, 24);
        put_str(&mut s2, "\x1b[38:2:1:2:3mZ");
        assert_eq!(s2.grid[0].cells[0].fg, Color::Rgb(1, 2, 3));
    }

    #[test]
    fn sgr_reset_restores_default() {
        let mut s = scr(80, 24);
        put_str(&mut s, "\x1b[32m\x1b[7mX\x1b[0mY");
        assert!(s.grid[0].cells[0].reverse);
        assert_eq!(s.grid[0].cells[1].fg, Color::Default);
        assert!(!s.grid[0].cells[1].reverse);
    }

    #[test]
    fn cursor_moves() {
        let mut s = scr(80, 24);
        put_str(&mut s, "\x1b[10;5HX\x1b[3AY\x1b[2DZ");
        assert_eq!(at(&s, 9, 4), 'X');
        assert_eq!(at(&s, 6, 5), 'Y');
        assert_eq!(at(&s, 6, 4), 'Z');
    }

    #[test]
    fn erase_line_and_display() {
        let mut s = scr(80, 24);
        put_str(&mut s, "abcdef\r\x1b[2KZ");
        assert_eq!(at(&s, 0, 0), 'Z');
        assert_eq!(at(&s, 0, 5), ' ');
        let mut s2 = scr(80, 24);
        put_str(&mut s2, "\r\nhello\x1b[2JQ");
        assert_eq!(at(&s2, 1, 0), ' '); // the whole display erased
        assert_eq!(at(&s2, 0, 0), ' ');
        assert_eq!(at(&s2, 1, 5), 'Q'); // ED2 does not home the cursor
    }

    #[test]
    fn scrolling_pushes_scrollback() {
        let mut s = scr(80, 3);
        put_str(&mut s, "l1\r\nl2\r\nl3\r\nl4");
        assert_eq!(s.scrollback.len(), 1);
        assert_eq!(at(&s, 0, 0), 'l');
        assert_eq!(at(&s, 2, 0), 'l'); // l4 on the last row
    }

    #[test]
    fn reverse_index_inserts_a_line_at_the_top() {
        let mut s = scr(80, 3);
        put_str(&mut s, "A\r\nB");
        put_str(&mut s, "\x1b[1;1H"); // home, so RI hits the region top
        feed(&mut s, b"\x1bM");
        assert_eq!(at(&s, 0, 0), ' '); // the fresh line inserted at the top
        assert_eq!(at(&s, 1, 0), 'A');
        assert_eq!(at(&s, 2, 0), 'B');
    }

    #[test]
    fn insert_and_delete_lines() {
        let mut s = scr(80, 5);
        put_str(&mut s, "1\r\n2\r\n3\x1b[1;1H\x1b[1L");
        assert_eq!(at(&s, 0, 0), ' ');
        assert_eq!(at(&s, 1, 0), '1');
        put_str(&mut s, "\x1b[1M");
        assert_eq!(at(&s, 1, 0), '2');
    }

    #[test]
    fn alt_screen_switches_and_restores() {
        let mut s = scr(80, 3);
        put_str(&mut s, "main");
        feed(&mut s, b"\x1b[?1049h");
        assert_eq!(at(&s, 0, 0), ' '); // fresh alt grid
        put_str(&mut s, "alt");
        feed(&mut s, b"\x1b[?1049l");
        assert_eq!(at(&s, 0, 0), 'm');
        assert_eq!(at(&s, 0, 3), 'n');
    }

    #[test]
    fn mode_flags() {
        let mut s = scr(80, 3);
        feed(&mut s, b"\x1b[?25l\x1b[?2004h\x1b[?1h");
        assert!(!s.cursor_visible);
        assert!(s.bracketed_paste);
        assert!(s.app_cursor);
        feed(&mut s, b"\x1b[?25h\x1b[?2004l");
        assert!(s.cursor_visible);
        assert!(!s.bracketed_paste);
    }

    #[test]
    fn dsr_produces_a_reply() {
        let mut s = scr(80, 3);
        feed(&mut s, b"\x1b[6n");
        assert_eq!(s.take_replies(), vec!["\x1b[1;1R".to_string()]);
        assert!(s.take_replies().is_empty());
    }

    #[test]
    fn titles_via_bel_and_st() {
        let mut s = scr(80, 3);
        feed(&mut s, b"\x1b]0;cmd title\x07");
        assert_eq!(s.title, "cmd title");
        feed(&mut s, b"\x1b]2;powershell\x1b\\");
        assert_eq!(s.title, "powershell");
    }

    #[test]
    fn utf8_split_across_feeds() {
        let mut s = scr(80, 3);
        feed(&mut s, &[0xC3]);
        feed(&mut s, &[0xA9]);
        assert_eq!(at(&s, 0, 0), 'é');
        let mut s2 = scr(80, 3);
        put_str(&mut s2, "\u{1F600}"); // 4-byte emoji
        assert_eq!(at(&s2, 0, 0), '\u{1F600}');
    }

    #[test]
    fn wide_char_occupies_two_cells() {
        let mut s = scr(80, 3);
        put_str(&mut s, "中");
        let c = s.grid[0].cells[0];
        assert_eq!(c.ch, '中');
        assert!(c.wide);
        assert_eq!(s.grid[0].cells[1].ch, '\0'); // continuation
        assert_eq!(s.cx, 2);
    }

    #[test]
    fn wide_char_at_the_last_column_wraps() {
        let mut s = scr(3, 3);
        put_str(&mut s, "ab中");
        assert_eq!(at(&s, 0, 2), ' '); // left blank, no half glyph
        assert_eq!(at(&s, 1, 0), '中');
        assert!(s.grid[1].cells[0].wide);
    }

    #[test]
    fn scroll_region_keeps_rows_outside() {
        let mut s = scr(80, 4);
        put_str(&mut s, "\x1b[2;4rline1\r\nline2\r\nline3\r\nline4\r\n");
        // the region is rows 2..4 (1-based): line1 sits outside it and stays;
        // the trailing newline scrolls only inside the region, so line2 is gone
        assert_eq!(at(&s, 0, 0), 'l'); // line1 untouched
        assert_eq!(s.grid[1].cells[0], s.grid[2].cells[0]); // line3 moved up over line2
        assert_eq!(s.grid[3].cells[0].ch, ' '); // the freed bottom row of the region
        assert_eq!(s.scrollback.len(), 0); // a region scroll does not feed history
    }

    #[test]
    fn resize_keeps_content_and_clamps() {
        let mut s = scr(80, 24);
        put_str(&mut s, "\x1b[24;70Hend");
        s.resize(40, 10);
        assert_eq!(s.grid[9].cells[39].ch, ' ');
        assert!(s.cx < 40 && s.cy < 10);
    }

    #[test]
    fn tab_and_backspace() {
        let mut s = scr(80, 3);
        put_str(&mut s, "a\tb");
        assert_eq!(at(&s, 0, 8), 'b');
        put_str(&mut s, "\x08");
        assert_eq!(s.cx, 8);
    }

    #[test]
    fn unknown_sequences_are_consumed_not_printed() {
        let mut s = scr(80, 3);
        put_str(&mut s, "\x1b[99z\x1bP1;2|data\x1b\\\x1b(BX");
        assert_eq!(at(&s, 0, 0), 'X');
    }

    #[test]
    fn erase_chars_and_insert_chars() {
        let mut s = scr(80, 3);
        put_str(&mut s, "abcdef\r\x1b[2XQ"); // ECH blanks in place
        assert_eq!(at(&s, 0, 0), 'Q');
        assert_eq!(at(&s, 0, 1), ' ');
        assert_eq!(at(&s, 0, 2), 'c');
        let mut s2 = scr(80, 3);
        put_str(&mut s2, "ab\x1b[1;1H\x1b[2@XY"); // ICH shifts right
        assert_eq!(at(&s2, 0, 0), 'X');
        assert_eq!(at(&s2, 0, 2), 'a');
    }
}
