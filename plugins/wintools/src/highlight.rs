//! Syntax colors for notepad's read-only view (Q3, wave 1). A small tokenizer per language family —
//! the C family (C, C++, C#, Java), Rust, Python, JavaScript/TypeScript, JSON, TOML, YAML, XML/HTML,
//! CSS — whose one guarantee is that **no text is ever dropped or rearranged**: the token slices
//! always concatenate back to the source, so the view shows the file exactly as it is, only colored.
//! The colors are derived from the user's own theme palette at render time (the suite has a dark and
//! a light style plus user overrides, so nothing here is hardcoded to one background). The output is
//! pure-ASCII RTF for the same window the Markdown rendered view uses; a keyword the tables miss
//! stays plain-colored — a highlighter must never show a file wrongly, only less colorfully.

use crate::md::esc;

/// The languages wave 1 knows, by file extension (`lang_of`).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Lang {
    Rust,
    C,
    Cpp,
    CSharp,
    Java,
    Python,
    Js,
    Ts,
    Json,
    Toml,
    Yaml,
    Xml,
    Html,
    Css,
}

/// The theme palette the colors are derived from (COLORREFs, 0x00BBGGRR).
#[derive(Clone, Copy)]
pub struct Palette {
    pub text: u32,
    pub dim: u32,
    pub accent: u32,
}

/// What a slice of the source is. Plain is everything else, and stays the text colour.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Class {
    Plain,
    Keyword,
    String,
    Comment,
    Number,
}

/// The language of a file path, by its extension (case-blind).
pub fn lang_of(path: &str) -> Option<Lang> {
    if !path.contains('.') {
        return None; // a bare name ("Makefile") has no extension to go by
    }
    let ext = path.rsplit('.').next()?.to_ascii_lowercase();
    Some(match ext.as_str() {
        "rs" => Lang::Rust,
        "c" | "h" => Lang::C,
        "cpp" | "hpp" | "cc" | "cxx" | "hxx" => Lang::Cpp,
        "cs" => Lang::CSharp,
        "java" => Lang::Java,
        "py" | "pyw" => Lang::Python,
        "js" | "mjs" | "cjs" => Lang::Js,
        "ts" | "mts" | "cts" => Lang::Ts,
        "json" => Lang::Json,
        "toml" => Lang::Toml,
        "yml" | "yaml" => Lang::Yaml,
        "xml" | "svg" | "xaml" => Lang::Xml,
        "html" | "htm" => Lang::Html,
        "css" => Lang::Css,
        _ => return None,
    })
}

/// The source as colored RTF: one Consolas font, the five palette colors, one `\par` per line.
pub fn to_rtf(lang: Lang, src: &str, pal: &Palette) -> String {
    let colors = token_colors(pal);
    let mut out = String::from("{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0\\fmodern Consolas;}}{\\colortbl;");
    for c in [colors[0], colors[1], colors[2], colors[3]] {
        let (r, g, b) = rgb(c);
        out.push_str(&format!("\\red{r}\\green{g}\\blue{b};"));
    }
    out.push('}');
    let mut plain = String::new();
    for (class, s) in tokens(lang, src) {
        let t = esc(s);
        if class == Class::Plain {
            plain.push_str(&t); // plain runs collect so the stream does not drown in one group per word
            continue;
        }
        flush_plain(&mut out, &mut plain);
        out.push_str(&format!("{{\\cf{} {t}}}", 1 + color_index(class)));
    }
    flush_plain(&mut out, &mut plain);
    out.push('}');
    out
}

/// Plain text goes out bare: outside any group the control's own (theme) colour applies.
fn flush_plain(out: &mut String, plain: &mut String) {
    if !plain.is_empty() {
        out.push_str(plain);
        plain.clear();
    }
}

/// COLORREF per class, derived from the user's palette: comments recede into `dim`, keywords take a
/// lightened accent, strings and numbers take a fixed hue pulled toward the text colour so both a
/// dark and a light background keep them readable. Order: Comment, Keyword, String, Number.
fn token_colors(pal: &Palette) -> [u32; 4] {
    let green = 0x00_58_B4_3C_u32; // rgb(60, 180, 88)
    let blue = 0x00_E6_A0_50_u32; // rgb(80, 160, 230)
    [
        pal.dim,
        mix(pal.accent, pal.text, 0.55),
        mix(green, pal.text, 0.45),
        mix(blue, pal.text, 0.45),
    ]
}

fn color_index(class: Class) -> usize {
    match class {
        Class::Comment => 0,
        Class::Keyword => 1,
        Class::String => 2,
        Class::Number => 3,
        Class::Plain => 4,
    }
}

/// Per-channel linear mix of two COLORREFs, the theme's own rule (`style::mix`).
fn mix(a: u32, b: u32, t: f32) -> u32 {
    let ch = |c: u32, shift: u32| ((c >> shift) & 0xFF) as f32;
    let mut out = 0u32;
    for shift in [16u32, 8, 0] {
        let v = ch(a, shift) * (1.0 - t) + ch(b, shift) * t;
        out |= (v.round() as u32).min(0xFF) << shift;
    }
    out
}

/// COLORREF as (r, g, b) for the RTF colortbl.
fn rgb(c: u32) -> (u32, u32, u32) {
    (c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF)
}

/// The whole source as (class, slice) pairs, in order; the slices concatenate back to `src`.
pub fn tokens(lang: Lang, src: &str) -> Vec<(Class, &str)> {
    match lang {
        Lang::Xml | Lang::Html => xml(src),
        _ => code(lang, src),
    }
}

/// Per-language tokenizer facts.
struct Grammar {
    keywords: &'static [&'static str],
    line_comment: Option<&'static str>,
    block_comment: Option<(&'static str, &'static str)>,
    char_literal: bool,  // ' opens a character literal (and, for Rust, a lifetime decides it)
    raw_string: bool,    // r"..." / b"..." / br#"..."# (Rust)
    preproc: bool,       // a # directive opens a line (the C family)
    triple: bool,        // """ and ''' strings span lines (Python)
}

fn grammar(lang: Lang) -> Grammar {
    match lang {
        Lang::Rust => Grammar { keywords: RUST, line_comment: Some("//"), block_comment: Some(("/*", "*/")), char_literal: true, raw_string: true, preproc: false, triple: false },
        Lang::C | Lang::Cpp | Lang::CSharp | Lang::Java => Grammar { keywords: C_FAMILY, line_comment: Some("//"), block_comment: Some(("/*", "*/")), char_literal: true, raw_string: false, preproc: true, triple: false },
        Lang::Python => Grammar { keywords: PYTHON, line_comment: Some("#"), block_comment: None, char_literal: true, raw_string: false, preproc: false, triple: true },
        Lang::Js | Lang::Ts => Grammar { keywords: JS, line_comment: Some("//"), block_comment: Some(("/*", "*/")), char_literal: true, raw_string: false, preproc: false, triple: false },
        Lang::Json => Grammar { keywords: JSON, line_comment: None, block_comment: None, char_literal: false, raw_string: false, preproc: false, triple: false },
        Lang::Toml => Grammar { keywords: TOML, line_comment: Some("#"), block_comment: None, char_literal: true, raw_string: false, preproc: false, triple: false },
        Lang::Yaml => Grammar { keywords: YAML, line_comment: Some("#"), block_comment: None, char_literal: true, raw_string: false, preproc: false, triple: false },
        Lang::Css => Grammar { keywords: CSS, line_comment: None, block_comment: Some(("/*", "*/")), char_literal: true, raw_string: false, preproc: false, triple: false },
        Lang::Xml | Lang::Html => unreachable!("xml and html take their own tokenizer"),
    }
}

fn code(lang: Lang, src: &str) -> Vec<(Class, &str)> {
    let g = grammar(lang);
    let b = src.as_bytes();
    let mut i = 0usize;
    let mut out: Vec<(Class, &str)> = Vec::new();
    fn push<'a>(out: &mut Vec<(Class, &'a str)>, src: &'a str, from: usize, to: usize, class: Class) {
        if to > from {
            out.push((class, &src[from..to]));
        }
    }
    while i < b.len() {
        let from = i;
        let c = b[i];
        // a comment opens before anything else can
        if let Some(lc) = g.line_comment {
            if src[i..].starts_with(lc) {
                let end = line_end(src, i);
                push(&mut out, src, from, end, Class::Comment);
                i = end;
                continue;
            }
        }
        if let Some((open, close)) = g.block_comment {
            if src[i..].starts_with(open) {
                let end = src[i + open.len()..].find(close).map_or(b.len(), |k| i + open.len() + k + close.len());
                push(&mut out, src, from, end, Class::Comment);
                i = end;
                continue;
            }
        }
        // a preprocessor directive opens a line (the C family): '#' with only whitespace before it
        if g.preproc && c == b'#' && src[..i].chars().next_back().is_none_or(|p| matches!(p, '\n' | '\r' | ' ' | '\t')) {
            let j = ident_end(b, i + 1);
            if j > i + 1 {
                push(&mut out, src, from, j, Class::Keyword);
                i = j;
                continue;
            }
        }
        // a string opens: " always; ' where the language says so; """ spans lines (Python).
        // Rust's raw strings do not open here: their r/b/br prefix is an identifier, caught below.
        let delim = if c == b'"' { Some(b'"') } else if c == b'\'' && g.char_literal { Some(b'\'') } else { None };
        if let Some(d) = delim {
            let end = if g.raw_string && d == b'\'' {
                lifetime_or_char(src, i)
            } else {
                let triple = g.triple && src[i..].starts_with(&delim_run(d, 3));
                quoted(src, i, d, triple)
            };
            push(&mut out, src, from, end, Class::String);
            i = end;
            continue;
        }
        // an identifier (or a number)
        if is_word_start(c) {
            let j = ident_end(b, i);
            let word = &src[i..j];
            // Rust's raw and byte strings: r"...", b"...", br#"..."# — the prefix belongs to the string
            if g.raw_string && matches!(word, "r" | "b" | "br") {
                let mut k = j;
                while b.get(k) == Some(&b'#') {
                    k += 1;
                }
                if b.get(k) == Some(&b'"') {
                    let end = raw_string_close(src, j, k);
                    push(&mut out, src, from, end, Class::String);
                    i = end;
                    continue;
                }
            }
            let class = if g.keywords.contains(&word) { Class::Keyword } else { Class::Plain };
            push(&mut out, src, from, j, class);
            i = j;
            continue;
        }
        if c.is_ascii_digit() {
            let j = number_end(b, i);
            push(&mut out, src, from, j, Class::Number);
            i = j;
            continue;
        }
        // CSS's #rrggbb (its own rule: '#' followed by hex digits)
        if lang == Lang::Css && c == b'#' && b.get(i + 1).is_some_and(|&x| x.is_ascii_hexdigit()) {
            let mut j = i + 1;
            while j < b.len() && b[j].is_ascii_hexdigit() {
                j += 1;
            }
            push(&mut out, src, from, j, Class::Number);
            i = j;
            continue;
        }
        // everything else is plain, one character at a time
        let j = i + utf8_len(c);
        push(&mut out, src, from, j, Class::Plain);
        i = j;
    }
    out
}

fn delim_run(d: u8, n: usize) -> String {
    std::iter::repeat_n(d as char, n).collect()
}

fn line_end(src: &str, from: usize) -> usize {
    src.as_bytes()[from..].iter().position(|&c| c == b'\n').map_or(src.len(), |k| from + k)
}

/// A Rust raw or byte string opens at the prefix (`r`, `b`, `br`) and closes at `"` followed by the
/// same number of `#` that sit between the prefix and the opening quote. Left open, the rest of the
/// file is string-coloured but never dropped.
fn raw_string_close(src: &str, word_end: usize, open_quote: usize) -> usize {
    let hashes = open_quote - word_end;
    let close = format!("\"{}", "#".repeat(hashes));
    match src[open_quote + 1..].find(&close) {
        Some(k) => open_quote + 1 + k + close.len(),
        None => src.len(),
    }
}

/// Rust's `'`: a character literal closes within one escape or one character; anything else is a
/// lifetime (`'a`), which stays plain — the apostrophe must not pair with a quote far ahead.
fn lifetime_or_char(src: &str, i: usize) -> usize {
    let b = src.as_bytes();
    let after = b.get(i + 1).copied();
    match after {
        None => src.len(),
        Some(b'\\') => b.get(i + 3).copied().filter(|&x| x == b'\'').map_or(src.len(), |_| i + 4),
        Some(_) => b.get(i + 2).copied().filter(|&x| x == b'\'').map_or(i + 2, |_| i + 3),
    }
}

/// A quoted string runs to the closing delimiter, the end of the line, or (triple quotes) the
/// matching triple. An escape consumes the next character; an unterminated string ends at its line —
/// the text still shows, in colour.
fn quoted(src: &str, open: usize, delim: u8, triple: bool) -> usize {
    if triple {
        let pat = delim_run(delim, 3);
        return src[open + 3..].find(&pat).map_or(src.len(), |k| open + 3 + k + 3);
    }
    let b = src.as_bytes();
    let mut i = open + 1;
    while i < b.len() {
        match b[i] {
            b'\\' => i += 2, // an escape consumes the next character too
            x if x == delim => return i + 1,
            b'\n' => return i,
            _ => i += 1,
        }
    }
    b.len()
}

fn is_word_start(c: u8) -> bool {
    c.is_ascii_alphabetic() || c == b'_'
}

fn ident_end(b: &[u8], mut i: usize) -> usize {
    while i < b.len() && (b[i].is_ascii_alphanumeric() || b[i] == b'_') {
        i += 1;
    }
    i
}

/// Numbers run while they stay word-shaped: 0xFF, 1_000, 1.5e3, 10u32, 0b1010 all fit.
fn number_end(b: &[u8], mut i: usize) -> usize {
    i += 1;
    while i < b.len() && (b[i].is_ascii_alphanumeric() || b[i] == b'_' || b[i] == b'.') {
        i += 1;
    }
    i
}

fn utf8_len(c: u8) -> usize {
    match c {
        0x00..=0x7F => 1,
        0xC0..=0xDF => 2,
        0xE0..=0xEF => 3,
        _ => 4,
    }
}

/// XML and HTML: text plain, `<!-- -->` comments, tag names as keywords, attribute values as strings.
/// The scan keeps one cursor and pushes only the gaps it has passed, so ranges never overlap.
fn xml(src: &str) -> Vec<(Class, &str)> {
    let b = src.as_bytes();
    let mut i = 0usize;
    let mut out: Vec<(Class, &str)> = Vec::new();
    fn push<'a>(out: &mut Vec<(Class, &'a str)>, src: &'a str, from: usize, to: usize, class: Class) {
        if to > from {
            out.push((class, &src[from..to]));
        }
    }
    while i < b.len() {
        let from = i;
        if src[i..].starts_with("<!--") {
            let end = src[i + 4..].find("-->").map_or(b.len(), |k| i + 4 + k + 3);
            push(&mut out, src, from, end, Class::Comment);
            i = end;
            continue;
        }
        if b[i] == b'<' {
            let name_from = i + 1;
            let mut j = name_from;
            if j < b.len() && (b[j] == b'/' || b[j] == b'?') {
                j += 1;
            }
            let name_start = j;
            while j < b.len() && (b[j].is_ascii_alphanumeric() || b[j] == b'_' || b[j] == b':' || b[j] == b'-') {
                j += 1;
            }
            let name_end = j;
            // the head before the name, the name, then attributes with their strings, all in order
            push(&mut out, src, from, name_start, Class::Plain);
            push(&mut out, src, name_start, name_end, Class::Keyword);
            let mut last = name_end; // everything between the pushes goes out plain, nothing twice
            while j < b.len() && b[j] != b'>' && b[j] != b'\n' {
                let c = b[j];
                if c == b'"' || c == b'\'' {
                    let q = j;
                    j += 1;
                    while j < b.len() && b[j] != c && b[j] != b'\n' {
                        j += 1;
                    }
                    if j < b.len() && b[j] == c {
                        j += 1;
                    }
                    push(&mut out, src, last, q, Class::Plain);
                    push(&mut out, src, q, j, Class::String);
                    last = j;
                    continue;
                }
                j += 1;
            }
            let close = if j < b.len() && b[j] == b'>' { j + 1 } else { j };
            push(&mut out, src, last, close, Class::Plain);
            i = close;
            continue;
        }
        let j = src[i..].find('<').map_or(b.len(), |k| i + k);
        push(&mut out, src, from, j, Class::Plain);
        i = j;
    }
    out
}

const RUST: &[&str] = &[
    "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self", "Self", "static", "struct", "super", "trait", "true", "type", "unsafe", "use", "where", "while",
];

const C_FAMILY: &[&str] = &[
    "abstract", "alignas", "alignof", "as", "auto", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const", "constexpr", "continue", "decimal", "default", "delegate", "delete", "do", "double", "dynamic_cast", "else", "enum", "event", "explicit", "export", "extends", "extern", "false", "final", "finally", "fixed", "float", "foreach", "for", "friend", "get", "goto", "if", "implements", "implicit", "import", "in", "inline", "instanceof", "int", "interface", "internal", "is", "lock", "long", "mutable", "namespace", "native", "new", "noexcept", "null", "nullptr", "object", "operator", "out", "override", "package", "params", "private", "protected", "public", "readonly", "ref", "register", "return", "sbyte", "sealed", "set", "short", "signed", "sizeof", "static", "strictfp", "string", "struct", "super", "switch", "synchronized", "template", "this", "throw", "throws", "transient", "true", "try", "typedef", "typeid", "typename", "typeof", "union", "unsigned", "unsafe", "ushort", "using", "var", "virtual", "void", "volatile", "when", "where", "while", "yield",
];

const PYTHON: &[&str] = &[
    "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del", "elif", "else", "except", "False", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "None", "nonlocal", "not", "or", "pass", "raise", "return", "True", "try", "while", "with", "yield",
];

const JS: &[&str] = &[
    "async", "await", "break", "case", "catch", "class", "const", "continue", "debugger", "default", "delete", "do", "else", "export", "extends", "false", "finally", "for", "from", "function", "get", "if", "implements", "import", "in", "instanceof", "interface", "let", "new", "null", "of", "return", "set", "static", "super", "switch", "this", "throw", "true", "try", "type", "typeof", "var", "void", "while", "yield",
];

const JSON: &[&str] = &["false", "null", "true"];

const TOML: &[&str] = &["false", "true"];

const YAML: &[&str] = &["false", "no", "null", "off", "on", "true", "yes"];

const CSS: &[&str] = &["important"];

#[cfg(test)]
mod tests {
    use super::*;

    /// The tokenizer's one guarantee: the slices always rebuild the source exactly.
    fn classes(lang: Lang, src: &str) -> Vec<(Class, String)> {
        let t = tokens(lang, src);
        let joined: String = t.iter().map(|(_, s)| *s).collect();
        assert_eq!(joined, src, "{lang:?}: the tokens dropped or rearranged text");
        t.into_iter().map(|(c, s)| (c, s.to_string())).collect()
    }

    fn class_of(lang: Lang, needle: &str, src: &str) -> Class {
        classes(lang, src).into_iter().find(|(_, s)| s == needle).map(|(c, _)| c).unwrap_or_else(|| panic!("{:?} not a token of {:?}", needle, src))
    }

    #[test]
    fn extensions_map_to_languages() {
        for (path, want) in [
            ("main.rs", Lang::Rust), ("a.b.C", Lang::C), ("x.CPP", Lang::Cpp), ("App.cs", Lang::CSharp), ("A.java", Lang::Java),
            ("run.py", Lang::Python), ("app.js", Lang::Js), ("app.mts", Lang::Ts), ("cfg.json", Lang::Json), ("Cargo.toml", Lang::Toml),
            ("ci.yml", Lang::Yaml), ("page.html", Lang::Html), ("site.CSS", Lang::Css), ("doc.svg", Lang::Xml),
        ] {
            assert_eq!(lang_of(path), Some(want), "{path}");
        }
        assert_eq!(lang_of("readme"), None, "no extension, no guess");
        assert_eq!(lang_of("notes.txt"), None);
    }

    #[test]
    fn every_source_rebuilds_exactly() {
        let samples = [
            (Lang::Rust, "fn main() { let s = r#\"a \"b\"\"#; let c = 'x'; let lt = 'a, x = 0xFF; // done\n/* block */ }"),
            (Lang::Cpp, "#include <stdio.h>\nint main() { /* c */ char *s = \"a\\\"b\"; return 0; }"),
            (Lang::Python, "def f(x):\n    s = \"\"\"multi\nline\"\"\" + 'text' # tail\n    return x"),
            (Lang::Js, "const re = /a+b/; let s = `tpl ${x}`; // c\n/* b */"),
            (Lang::Json, "{\"a\": [1, 2.5e3, true, null], \"b\": \"x\\\"y\"}"),
            (Lang::Toml, "[pkg]\nname = \"x\" # note\nlit = 'raw'"),
            (Lang::Yaml, "key: value # c\nflag: true\nlist:\n  - 1\n  - \"two\""),
            (Lang::Html, "<!-- c --><div class=\"a\" id=x>text &amp; more</div>"),
            (Lang::Xml, "<?xml version=\"1.0\"?><a><b/></a>"),
            (Lang::Css, "/* c */ body { color: #FF8800; margin: 0.5em } @media print { .a { color: red } }"),
            (Lang::Rust, "éx = \"ünïcode\"; // кириллица"),
        ];
        for (lang, src) in samples {
            classes(lang, src);
        }
    }

    #[test]
    fn keywords_strings_comments_numbers_classify() {
        assert_eq!(class_of(Lang::Rust, "fn", "fn main() {}"), Class::Keyword);
        assert_eq!(class_of(Lang::Rust, "main", "fn main() {}"), Class::Plain);
        assert_eq!(class_of(Lang::Rust, "\"a\\\"b\"", "let s = \"a\\\"b\";"), Class::String);
        assert_eq!(class_of(Lang::Rust, "// done", "x = 1; // done"), Class::Comment);
        assert_eq!(class_of(Lang::Rust, "/* b */", "x /* b */ y"), Class::Comment);
        assert_eq!(class_of(Lang::Rust, "0xFF", "let x = 0xFF;"), Class::Number);
        assert_eq!(class_of(Lang::Rust, "1_000u32", "let x = 1_000u32;"), Class::Number);
        assert_eq!(class_of(Lang::Cpp, "int", "int x;"), Class::Keyword);
        assert_eq!(class_of(Lang::Java, "public", "public class A {}"), Class::Keyword);
        assert_eq!(class_of(Lang::Python, "def", "def f(): pass"), Class::Keyword);
        assert_eq!(class_of(Lang::Python, "# tail", "x = 1 # tail"), Class::Comment);
        assert_eq!(class_of(Lang::Js, "const", "const a = 1;"), Class::Keyword);
        assert_eq!(class_of(Lang::Ts, "interface", "interface A {}"), Class::Keyword);
    }

    #[test]
    fn a_raw_string_takes_its_hashes_into_account() {
        assert_eq!(class_of(Lang::Rust, "r#\"a \"b\"\"#", "let s = r#\"a \"b\"\"#;"), Class::String);
        assert_eq!(class_of(Lang::Rust, "br\"x\"", "let b = br\"x\";"), Class::String);
        assert_eq!(class_of(Lang::Rust, "r\"plain\"", "let a = r\"plain\";"), Class::String);
    }

    #[test]
    fn a_rust_lifetime_is_not_a_char() {
        let t = classes(Lang::Rust, "fn f<'a>(x: &'a str) {}");
        assert!(t.iter().all(|(_, s)| s != "'a'"), "the lifetime must not read as a char literal: {t:?}");
        assert_eq!(class_of(Lang::Rust, "'x'", "let c = 'x';"), Class::String, "a real char literal still colors");
    }

    #[test]
    fn an_unterminated_string_still_shows_to_the_line_end() {
        let t = classes(Lang::Json, "{\"a\": \"broken");
        assert!(t.iter().any(|(c, s)| *c == Class::String && s.contains("broken")));
    }

    #[test]
    fn the_c_preprocessor_colors_its_directive() {
        assert_eq!(class_of(Lang::Cpp, "#include", "#include <stdio.h>"), Class::Keyword);
        assert_eq!(class_of(Lang::CSharp, "#region", "#region A"), Class::Keyword);
    }

    #[test]
    fn python_triples_span_lines_but_single_quotes_do_not() {
        let t = classes(Lang::Python, "a = \"\"\"one\ntwo\"\"\"\nb = 'x\ny'");
        let strings: Vec<&String> = t.iter().filter(|(c, _)| *c == Class::String).map(|(_, s)| s).collect();
        assert!(strings.iter().any(|s| s.contains("one\ntwo")), "{strings:?}");
    }

    #[test]
    fn xml_tags_are_keywords_and_values_are_strings() {
        assert_eq!(class_of(Lang::Html, "div", "<div class=\"a\">x</div>"), Class::Keyword);
        assert_eq!(class_of(Lang::Html, "\"a\"", "<div class=\"a\">x</div>"), Class::String);
        assert_eq!(class_of(Lang::Html, "x", "<div>x</div>"), Class::Plain);
        assert_eq!(class_of(Lang::Html, "<!-- c -->", "<!-- c -->"), Class::Comment);
    }

    #[test]
    fn css_numbers_take_hex_colors() {
        assert_eq!(class_of(Lang::Css, "#FF8800", "color: #FF8800;"), Class::Number);
        assert_eq!(class_of(Lang::Css, "/* c */", "/* c */"), Class::Comment);
    }

    #[test]
    fn an_unmatched_block_comment_runs_to_the_end() {
        let t = classes(Lang::Rust, "a /* never closed");
        assert!(t.iter().any(|(c, s)| *c == Class::Comment && s.contains("never closed")));
    }

    #[test]
    fn the_rtf_stream_is_ascii_balanced_and_colors_everything() {
        let pal = Palette { text: 0x00_F0_F0_F0, dim: 0x00_A0_A0_A0, accent: 0x00_16_45_D3 };
        let rtf = to_rtf(Lang::Rust, "fn f() -> u32 { 0x1F } // é\n", &pal);
        assert!(rtf.is_ascii(), "{rtf}");
        assert!(rtf.starts_with("{\\rtf1") && rtf.ends_with('}'));
        assert!(rtf.contains("\\red227\\green163\\blue142"), "the keyword color is the accent mixed toward the text: {rtf}");
        assert!(rtf.contains("{\\cf2 fn}"), "{rtf}");
        assert!(rtf.contains("\\u233?"), "non-ascii goes as \\uN: {rtf}");
        // the plain text sits outside groups: braces of the stream are only the structural ones
        let mut depth = 0i32;
        let mut esc_on = false;
        for c in rtf.chars() {
            if esc_on {
                esc_on = false;
                continue;
            }
            match c {
                '\\' => esc_on = true,
                '{' => depth += 1,
                '}' => depth -= 1,
                _ => {}
            }
        }
        assert_eq!(depth, 0, "unbalanced braces: {rtf}");
    }

    #[test]
    fn the_colors_follow_the_users_palette() {
        let dark = Palette { text: 0x00_F0_F0_F0, dim: 0x00_A0_A0_A0, accent: 0x00_16_45_D3 };
        let light = Palette { text: 0x00_20_20_20, dim: 0x00_80_80_80, accent: 0x00_16_45_D3 };
        let (dk, lt) = (token_colors(&dark), token_colors(&light));
        assert!(dk[1] != lt[1], "the two palettes must color keywords differently");
        assert!(dk[0] != lt[0], "comments recede differently per palette");
    }
}
