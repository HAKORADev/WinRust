//! Markdown to RTF for notepad's rendered view: the common block set (headings, paragraphs, bullet and
//! numbered lists, block quotes, fenced code, a rule) and the inline set (bold, italic, `code`,
//! images by their alt text, [links](url) by their text). A preview must never drop words, so anything
//! the renderer does not know stays as its plain text, and the stream stays pure ASCII (`\uN` for the
//! rest) so it can go to RichEdit through EM_SETTEXTEX as an RTF byte string.

const PREAMBLE: &str = "{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0\\fswiss Segoe UI;}{\\f1\\fmodern Consolas;}}";
/// Heading sizes (\fs is half-points), above the control's own base text size.
const FS_H1: u32 = 32;
const FS_H2: u32 = 28;
const FS_H3: u32 = 24;
const CODE_GROUP: &str = "{\\f1\\fs20 ";
const BULLET: char = '\u{2022}'; // •
const RULE: char = '\u{2500}'; // ─

/// The markdown text as a self-contained RTF document.
pub fn md_to_rtf(src: &str) -> String {
    let mut out = String::from(PREAMBLE);
    let mut para: Vec<String> = Vec::new();
    let mut code: Vec<String> = Vec::new();
    let mut in_fence = false;
    for raw in src.lines() {
        let line = raw.trim_start();
        if line.starts_with("```") {
            flush_para(&mut out, &mut para);
            in_fence = !in_fence;
            if !code.is_empty() {
                flush_code(&mut out, &mut code); // a fence that closes; an empty buffer on open is nothing
            }
            continue;
        }
        if in_fence {
            code.push(esc(line));
            continue;
        }
        if let Some((depth, text)) = heading(line) {
            flush_para(&mut out, &mut para);
            let fs = match depth {
                1 => FS_H1,
                2 => FS_H2,
                _ => FS_H3,
            };
            out.push_str(&format!("{{\\b\\fs{fs}\\sa80 {}\\par}}", rich_inline(text)));
            continue;
        }
        if is_rule(line) {
            flush_para(&mut out, &mut para);
            let line = RULE.to_string().repeat(20);
            out.push_str(&format!("{{\\sa80 {}\\par}}", esc(&line)));
            continue;
        }
        if let Some(item) = line.strip_prefix("- ").or_else(|| line.strip_prefix("* ")).or_else(|| line.strip_prefix("+ ")) {
            flush_para(&mut out, &mut para);
            out.push_str(&format!("{{\\li360\\fi-180\\sa60 {} {}\\par}}", esc(&BULLET.to_string()), rich_inline(item)));
            continue;
        }
        if let Some((n, item)) = numbered(line) {
            flush_para(&mut out, &mut para);
            out.push_str(&format!("{{\\li360\\fi-180\\sa60 {n}. {}\\par}}", rich_inline(item)));
            continue;
        }
        if let Some(q) = line.strip_prefix("> ") {
            flush_para(&mut out, &mut para);
            out.push_str(&format!("{{\\i\\li360\\sa60 {}\\par}}", rich_inline(q)));
            continue;
        }
        if line == ">" {
            flush_para(&mut out, &mut para);
            out.push_str("{\\i\\li360\\sa60 \\par}");
            continue;
        }
        if line.trim().is_empty() {
            flush_para(&mut out, &mut para);
            continue;
        }
        para.push(line.to_string());
    }
    if !code.is_empty() {
        flush_code(&mut out, &mut code); // a fence left open at the end still shows its lines
    }
    flush_para(&mut out, &mut para);
    out.push('}');
    out
}

fn heading(line: &str) -> Option<(usize, &str)> {
    let hashes = line.chars().take_while(|&c| c == '#').count();
    if (1..=6).contains(&hashes) {
        let rest = &line[hashes..];
        rest.starts_with(' ').then(|| (hashes, rest.trim_start()))
    } else {
        None
    }
}

fn numbered(line: &str) -> Option<(&str, &str)> {
    let digits: usize = line.chars().take_while(|c| c.is_ascii_digit()).count();
    if digits == 0 || digits > 9 {
        return None;
    }
    let (n, rest) = line.split_at(digits);
    let item = rest.strip_prefix(". ").or_else(|| rest.strip_prefix(") "))?;
    Some((n, item))
}

fn is_rule(line: &str) -> bool {
    let t = line.trim();
    t.len() >= 3 && t.chars().all(|c| c == '-' || c == '*' || c == '_' || c == ' ')
}

fn flush_para(out: &mut String, para: &mut Vec<String>) {
    if para.is_empty() {
        return;
    }
    let text = para.join(" ");
    para.clear();
    out.push_str(&format!("{{\\sa80 {}\\par}}", rich_inline(&text)));
}

fn flush_code(out: &mut String, code: &mut Vec<String>) {
    out.push_str(CODE_GROUP);
    out.push_str("\\sa80 ");
    for (i, line) in code.iter().enumerate() {
        if i > 0 {
            out.push_str("\\line ");
        }
        out.push_str(line);
    }
    out.push_str("\\par}");
    code.clear();
}

/// Bold, italic, code, links. The text the earlier tiers left behind is already escaped, so the later
/// tiers only wrap; depth is one level (bold inside italic or the reverse stays as its inner text).
pub fn rich_inline(s: &str) -> String {
    let mut out = String::new();
    for seg in code_split(s) {
        match seg {
            Seg::Code(c) => out.push_str(&format!("{CODE_GROUP}{}\\b0}}", esc(&c))), // \b0: code stays upright after a preceding bold group
            Seg::Text(t) => {
                let t = links(&t);
                let t = pair(&t, "**", false, |x| format!("{{\\b {x}}}"));
                let t = pair(&t, "__", true, |x| format!("{{\\b {x}}}"));
                let t = pair(&t, "*", false, |x| format!("{{\\i {x}}}"));
                let t = pair(&t, "_", true, |x| format!("{{\\i {x}}}"));
                out.push_str(&t);
            }
        }
    }
    out
}

enum Seg {
    Code(String),
    Text(String),
}

/// `code spans` come out first, so their content reaches no other tier.
fn code_split(s: &str) -> Vec<Seg> {
    let mut segs = Vec::new();
    let mut rest = s;
    while let Some(i) = rest.find('`') {
        if let Some(j) = rest[i + 1..].find('`') {
            if i > 0 {
                segs.push(Seg::Text(rest[..i].to_string()));
            }
            segs.push(Seg::Code(rest[i + 1..i + 1 + j].to_string()));
            rest = &rest[i + 1 + j + 1..];
        } else {
            break; // a lone backtick is text
        }
    }
    if !rest.is_empty() {
        segs.push(Seg::Text(rest.to_string()));
    }
    segs
}

/// ![alt](url) shows its alt text, [text](url) its underlined text. The whole text goes out escaped
/// first, so the scan works on a string whose brackets are the real ones and the link text is ready.
fn links(s: &str) -> String {
    let e = esc(s);
    let mut out = String::new();
    let mut rest = e.as_str();
    loop {
        let Some(i) = rest.find('[') else {
            out.push_str(rest);
            break;
        };
        match find_link(&rest[i..]) {
            Some((close, after)) => {
                // the pair came back in the substring's index space; lift it before slicing
                let (close, after) = (close + i, after + i);
                let text = &rest[i + 1..close];
                if i > 0 && rest[..i].ends_with('!') {
                    out.push_str(&rest[..i - 1]); // the image's exclamation mark goes with it
                    out.push_str(&format!("[{text}]"));
                } else {
                    out.push_str(&rest[..i]);
                    out.push_str(&format!("{{\\ul {text}}}"));
                }
                rest = &rest[after..];
            }
            None => {
                out.push_str(&rest[..i + 1]); // a bracket that opens no link stays itself
                rest = &rest[i + 1..];
            }
        }
    }
    out
}

/// The `]` and the `(url)` of a link that opens at the first character; None when it does not close as one.
fn find_link(s: &str) -> Option<(usize, usize)> {
    let close = s.find(']')?;
    if !s[close + 1..].starts_with('(') {
        return None;
    }
    let end = s[close + 2..].find(')')? + close + 2;
    Some((close, end + 1))
}

/// Wraps every `mark`...`mark` pair. `guard`: a mark flanked by words on both sides (snake_case) stays
/// literal. The text is already escaped, so only the wrap happens.
fn pair(s: &str, mark: &str, guard: bool, wrap: impl Fn(&str) -> String) -> String {
    let mut out = String::new();
    let mut rest = s;
    while let Some(i) = find_mark(rest, mark, guard) {
        match rest[i + mark.len()..].find(mark) {
            Some(k) => {
                let j = i + mark.len() + k;
                out.push_str(&rest[..i]);
                out.push_str(&wrap(&rest[i + mark.len()..j]));
                rest = &rest[j + mark.len()..];
            }
            None => {
                out.push_str(&rest[..i + mark.len()]);
                rest = &rest[i + mark.len()..];
            }
        }
    }
    out.push_str(rest);
    out
}

/// The first `mark` that may open emphasis: for a guarded mark, not between two word characters.
fn find_mark(s: &str, mark: &str, guard: bool) -> Option<usize> {
    let mut from = 0;
    while let Some(i) = s[from..].find(mark) {
        let i = from + i;
        if !guard || !in_word(s, i, mark.len()) {
            return Some(i);
        }
        from = i + mark.len();
    }
    None
}

fn in_word(s: &str, i: usize, len: usize) -> bool {
    let word = |c: char| c.is_alphanumeric() || c == '_';
    let before = s[..i].chars().next_back().is_some_and(word);
    let after = s[i + len..].chars().next().is_some_and(word);
    before && after
}

/// The characters RTF treats as its own go out escaped, tabs widen, everything non-ASCII goes as `\uN?`.
pub fn esc(s: &str) -> String {
    let mut out = String::new();
    for c in s.chars() {
        match c {
            '\\' | '{' | '}' => {
                out.push('\\');
                out.push(c);
            }
            '\t' => out.push_str("    "),
            '\r' => {}
            c if (c as u32) < 128 => out.push(c),
            c => push_unicode(&mut out, c),
        }
    }
    out
}

fn push_unicode(out: &mut String, c: char) {
    let cp = c as u32;
    if cp > 0xFFFF {
        let v = cp - 0x1_0000;
        let hi = 0xD800 + (v >> 10);
        let lo = 0xDC00 + (v & 0x3FF);
        out.push_str(&format!("\\u{}?\\u{}?", (hi as u16) as i16, (lo as u16) as i16));
    } else {
        out.push_str(&format!("\\u{}?", (cp as u16) as i16));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The braces of the stream are only the structural ones (text braces go out escaped), so the
    /// document is balanced and RichEdit never truncates it at an unmatched brace.
    fn balanced(rtf: &str) -> bool {
        let mut depth = 0i32;
        let mut escaped = false;
        for c in rtf.chars() {
            if escaped {
                escaped = false;
                continue;
            }
            match c {
                '\\' => escaped = true,
                '{' => depth += 1,
                '}' => depth -= 1,
                _ => {}
            }
            if depth < 0 {
                return false;
            }
        }
        depth == 0 && !escaped
    }

    fn check(src: &str) -> String {
        let rtf = md_to_rtf(src);
        assert!(balanced(&rtf), "unbalanced: {rtf}");
        assert!(rtf.is_ascii(), "non-ascii: {rtf}");
        assert!(rtf.starts_with("{\\rtf1") && rtf.ends_with('}'));
        rtf
    }

    #[test]
    fn headings_bigger_and_bold() {
        let rtf = check("# Title\n\n## Sub\n\n### Third\n\nbody");
        assert!(rtf.contains("{\\b\\fs32\\sa80 Title\\par}"), "{rtf}");
        assert!(rtf.contains("{\\b\\fs28\\sa80 Sub\\par}"), "{rtf}");
        assert!(rtf.contains("{\\b\\fs24\\sa80 Third\\par}"), "{rtf}");
        assert!(rtf.contains("{\\sa80 body\\par}"), "{rtf}");
    }

    #[test]
    fn emphasis_and_code_wrap() {
        let rtf = check("a **bold** and *ital* and `c*d*` end");
        assert!(rtf.contains("{\\b bold}"), "{rtf}");
        assert!(rtf.contains("{\\i ital}"), "{rtf}");
        assert!(rtf.contains(&format!("{CODE_GROUP}c*d*\\b0}}")), "{rtf}"); // the code's own stars stay stars
    }

    #[test]
    fn snake_case_stays_literal_but_standalone_underscores_italicize() {
        let rtf = check("some_var_name here");
        assert!(!rtf.contains("\\i "), "{rtf}");
        let rtf = check("an _idea_ grows");
        assert!(rtf.contains("{\\i idea}"), "{rtf}");
    }

    #[test]
    fn links_show_text_images_show_alt() {
        let rtf = check("see [the docs](https://x.y/a) and ![logo](a.png)");
        assert!(rtf.contains("{\\ul the docs}"), "{rtf}");
        assert!(!rtf.contains("x.y"), "{rtf}"); // the url is not drawn
        assert!(rtf.contains("[logo]"), "{rtf}");
    }

    #[test]
    fn lists_quotes_rules() {
        let rtf = check("- one\n- two\n\n3. third\n\n> quoted\n\n---\n");
        assert!(rtf.contains("\\u8226? one"), "{rtf}");
        assert!(rtf.contains("3. third"), "{rtf}");
        assert!(rtf.contains("{\\i\\li360\\sa60 quoted\\par}"), "{rtf}");
        assert!(rtf.contains("\\u9472?"), "{rtf}");
    }

    #[test]
    fn fenced_code_keeps_its_lines_and_stars() {
        let rtf = check("```rust\nlet a = *b;\nlet c = **d;\n```");
        assert!(rtf.contains(&format!("{CODE_GROUP}\\sa80 let a = *b;\\line let c = **d;\\par}}")), "{rtf}");
    }

    #[test]
    fn an_open_fence_still_shows_its_lines() {
        let rtf = check("before\n```\nline one\nline two");
        assert!(rtf.contains("line one\\line line two"), "{rtf}");
        assert!(balanced(&rtf));
    }

    #[test]
    fn paragraphs_join_their_soft_lines() {
        let rtf = check("first piece\nsecond piece\n\nnext");
        assert!(rtf.contains("{\\sa80 first piece second piece\\par}"), "{rtf}");
    }

    #[test]
    fn unknown_syntax_stays_as_text() {
        let rtf = check("| a | b |\n|---|---|");
        assert!(rtf.contains("| a | b |"), "{rtf}");
        assert!(rtf.contains("|---|---|"), "{rtf}");
    }

    #[test]
    fn rtf_specials_are_escaped_and_unicode_goes_as_u_n() {
        let rtf = check("back\\slash {braces} and \u{0431}");
        assert!(rtf.contains("back\\\\slash \\{braces\\}"), "{rtf}");
        assert!(rtf.contains("\\u1073?"), "{rtf}");
        let rtf = check("\u{1F600}"); // astral: a surrogate pair, signed the way RTF takes its \u values
        assert!(rtf.contains("\\u-10179?\\u-8704?"), "{rtf}");
    }

    #[test]
    fn empty_text_is_a_valid_empty_document() {
        let rtf = check("");
        assert_eq!(rtf, format!("{PREAMBLE}}}"));
    }

    #[test]
    fn braces_of_text_never_break_the_document() {
        // the balance checker itself must catch a broken document
        assert!(!balanced("{\\b x"));
        assert!(balanced("{\\b \\{x\\}}"));
    }
}
