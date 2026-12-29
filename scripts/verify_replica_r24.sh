#!/bin/sh
# Round 24 host replica: the round's pure halves, compiled standalone with bare rustc.
#  - vt.rs / config.rs are pure std by design, so the whole files compile as-is (config now
#    carries the Theme table: 10 tests). Drift from pure std breaks this script.
#  - The new one-purpose fns are extracted by brace matching and re-tested standalone:
#    cwd_arg (menus.rs, the --cwd quoting guard), the slider geometry (main.rs), and
#    verb_specs + the CLSID/server helpers (rust-settings menu.rs, with a t! shim).
set -e
cd "$(dirname "$0")/.."

rustc --edition 2024 --test plugins/winrterminal/src/vt.rs -o /tmp/r24_vt_test
/tmp/r24_vt_test
rustc --edition 2024 --test plugins/winrterminal/src/config.rs -o /tmp/r24_cfg_test
/tmp/r24_cfg_test

python3 - <<'PY'
import re, pathlib
root = pathlib.Path('.')

def grab(src, marker):
    """The item starting at `marker` ("fn x", "const X", "pub struct X"), braces balanced."""
    i = src.index(marker)
    j = src.index('{', i)
    depth = 0
    for k in range(j, len(src)):
        if src[k] == '{':
            depth += 1
        elif src[k] == '}':
            depth -= 1
            if depth == 0:
                return src[i:k + 1]
    raise SystemExit(f'unbalanced braces after {marker}')

def grab_line(src, marker):
    """A single-line const: marker through its first ';' (the raw strings hold none)."""
    i = src.index(marker)
    j = src.index(';', i)
    return src[i:j + 1]

menus = (root / 'plugins/rust-explorer/src/menus.rs').read_text(encoding='utf-8')
term = (root / 'plugins/winrterminal/src/main.rs').read_text(encoding='utf-8')
settings = (root / 'plugins/rust-settings/src/menu.rs').read_text(encoding='utf-8')

parts = []
parts.append('use std::path::Path;\n')
# menus.rs: the terminal's --cwd argument guard
parts.append(grab(menus, 'pub(super) fn cwd_arg').replace('pub(super) fn cwd_arg', 'fn cwd_arg'))
# winrterminal main.rs: the slider's geometry, constants and percentage
parts.append(grab_line(term, 'const SLIDER_MIN'))
parts.append(grab_line(term, 'const SLIDER_MAX'))
parts.append(grab_line(term, 'const SLIDER_W'))
parts.append(grab_line(term, 'const SLIDER_H'))
parts.append(grab(term, 'fn slider_track'))
parts.append(grab(term, 'fn slider_opacity_from_x'))
parts.append(grab(term, 'fn slider_thumb_x'))
parts.append(grab(term, 'fn slider_percent'))
# rust-settings menu.rs: the page's verb specs, pure apart from t!
parts.append('macro_rules! t { ($ru:expr, $en:expr $(, $k:ident : $v:expr)* $(,)?) => { $en }; }\n')
parts.append(grab_line(settings, 'const VERB_ROOT'))
parts.append(grab_line(settings, 'const CMD_HERE'))
parts.append(grab(settings, 'pub struct VerbSpec'))
parts.append(grab(settings, 'fn clsid_of'))
parts.append(grab(settings, 'fn server_path'))
parts.append(grab(settings, 'fn nvcpl_exe'))
parts.append(grab(settings, 'fn verb_specs'))

tests = '''
#[cfg(test)]
mod r24 {
    use super::*;

    #[test]
    fn the_cwd_argument_survives_windows_quoting() {
        // a bare drive root keeps its backslash away from the closing quote
        assert_eq!(cwd_arg(Path::new("C:\\\\")), "C:\\\\.");
        // a normal folder passes as-is (no trailing slash on disk)
        assert_eq!(cwd_arg(Path::new("C:\\\\Users\\\\me")), "C:\\\\Users\\\\me");
        assert_eq!(cwd_arg(Path::new("C:\\\\My dir")), "C:\\\\My dir");
    }

    #[test]
    fn the_slider_maps_both_ways() {
        let w = 300;
        assert_eq!(slider_opacity_from_x(w, 20), 60);
        assert_eq!(slider_opacity_from_x(w, 280), 255);
        assert_eq!(slider_opacity_from_x(w, 0), 60); // clamped
        assert_eq!(slider_opacity_from_x(w, 400), 255); // clamped
        let (x0, x1, _) = slider_track(w);
        for v in [60u8, 100, 153, 178, 204, 230, 255] {
            let x = slider_thumb_x(w, v);
            assert!(x >= x0 && x <= x1, "thumb of {v} at {x}");
        }
        // monotonic both ways
        let mut last = 0;
        for x in x0..=x1 {
            let v = slider_opacity_from_x(w, x);
            assert!(v >= last, "opacity dips at {x}");
            last = v;
        }
        let mut last = 0;
        for v in 60..=255u8 {
            let x = slider_thumb_x(w, v);
            assert!(x >= last, "thumb moves back at {v}");
            last = x;
        }
    }

    #[test]
    fn the_slider_percent_rounds_the_presets() {
        assert_eq!(slider_percent(255), 100);
        assert_eq!(slider_percent(230), 90);
        assert_eq!(slider_percent(204), 80);
        assert_eq!(slider_percent(178), 70);
        assert_eq!(slider_percent(153), 60);
        assert_eq!(slider_percent(60), 24);
    }

    #[test]
    fn the_desktop_verbs_are_the_two_prompts_and_the_nvidia_row_only_when_installed() {
        let plain = verb_specs(None, None);
        assert_eq!(plain.len(), 2);
        assert_ne!(plain[0].key, plain[1].key);
        assert_ne!(plain[0].label, plain[1].label);
        assert!(plain.iter().all(|s| s.command == CMD_HERE));
        assert_eq!(plain.iter().filter(|s| s.elevate).count(), 1);
        assert_eq!(plain.iter().find(|s| s.elevate).unwrap().key, "runas");
        let with = verb_specs(Some(r"C:\\Program Files\\NVIDIA Corporation\\Control Panel Client\\nvcplui.exe".into()), None);
        assert_eq!(with.len(), 3);
        assert_eq!(with[2].key, "WinRustNvCpl");
        assert!(!with[2].elevate);
    }

    #[test]
    fn the_terminal_row_launches_the_suite_terminal_on_the_clicked_folder() {
        let cmd = r#""C:\\Program Files\\WinRust\\winrterminal.exe" --cwd "%V""#.to_string();
        let with = verb_specs(None, Some(cmd.clone()));
        assert_eq!(with.len(), 3);
        assert_eq!(with[2].key, "WinRustTerminal");
        assert_eq!(with[2].command, cmd);
        assert!(!with[2].elevate);
        assert_eq!(verb_specs(Some(r"C:\\nvc\\nvcplui.exe".into()), Some(cmd)).len(), 4);
    }

    #[test]
    fn clsid_and_server_path_still_work() {
        let id = "{23170F69-40C1-278A-1000-000100020000}";
        assert_eq!(clsid_of("7-Zip", Some(id)).as_deref(), Some(id));
        assert_eq!(server_path(r#""C:\\Tools\\7z.exe" /quick"#), Some(r"C:\\Tools\\7z.exe"));
    }
}
'''
parts.append(tests)
(root / '/tmp/r24_replica.rs').write_text('\n'.join(parts), encoding='utf-8')
print('replica sources extracted')
PY

rustc --edition 2024 --test /tmp/r24_replica.rs -o /tmp/r24_replica_test
/tmp/r24_replica_test
