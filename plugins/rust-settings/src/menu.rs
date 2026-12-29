//! The right-click menu (#300): the COM extensions programs add to it, each of which Windows skips when its CLSID is listed
//! under "Shell Extensions\Blocked". Only the HKCU list is written, so turning a row back on undoes it completely.
//! Our entries carry the data "WinRust": uninstalling rust-settings removes exactly those (src/install/tools.rs).
// shortcut: only COM handlers (7-Zip, antivirus, cloud drives...), not the plain "shell\verb" entries; add them if asked.

use crate::sys::{self, wide};
use std::path::Path;
use windows_sys::Win32::{Foundation::ERROR_SUCCESS, System::Registry::*};

const BLOCKED: &str = r"Software\Microsoft\Windows\CurrentVersion\Shell Extensions\Blocked";
const ROOTS: [&str; 6] = ["*", "AllFilesystemObjects", "Directory", r"Directory\Background", "Folder", "Drive"];

pub struct Entry {
    pub name: String,
    pub clsid: String,
    pub on: bool,
}

/// A handler's CLSID: the key's default value, or the key's own name.
fn clsid_of(key: &str, value: Option<&str>) -> Option<String> {
    [value.unwrap_or(""), key].into_iter().map(str::trim).find(|s| s.len() == 38 && s.starts_with('{') && s.ends_with('}')).map(str::to_ascii_uppercase)
}

fn blocked(root: HKEY, clsid: &str) -> bool {
    sys::string(root, BLOCKED, clsid).is_some()
}

/// The path inside a server value: the bare path, or the quoted one when arguments follow.
fn server_path(v: &str) -> Option<&str> {
    let v = v.trim();
    match v.strip_prefix('"') {
        Some(stripped) => {
            let end = stripped.find('"')?; // the closing quote of the path
            Some(&stripped[..end])
        }
        None => Some(v),
    }
}

/// Whether the handler's COM server is really on disk. Registrations left behind by uninstalled programs
/// point at nothing: a page that lists them lies about what is in the system (patch 1).
fn server_alive(clsid: &str) -> bool {
    ["InprocServer32", "LocalServer32"].iter().any(|server| {
        sys::string(HKEY_CLASSES_ROOT, &format!(r"CLSID\{clsid}\{server}"), "")
            .and_then(|v| server_path(&v).map(|p| Path::new(p).is_file()))
            .unwrap_or(false)
    })
}

/// Every handler once, by name — and only ones whose COM server exists (patch 1). The ones blocked for all
/// users (HKLM) are left out too: they can't be turned on from here.
pub fn entries() -> Vec<Entry> {
    let mut out: Vec<Entry> = vec![];
    for r in ROOTS {
        let base = format!(r"{r}\shellex\ContextMenuHandlers");
        for key in sys::subkeys(HKEY_CLASSES_ROOT, &base) {
            let value = sys::string(HKEY_CLASSES_ROOT, &format!(r"{base}\{key}"), "");
            let Some(clsid) = clsid_of(&key, value.as_deref()) else { continue };
            if out.iter().any(|e| e.clsid == clsid) || blocked(HKEY_LOCAL_MACHINE, &clsid) || !server_alive(&clsid) {
                continue;
            }
            // the key name says more than the class name ("7-Zip" vs "7-Zip Shell Extension"); a bare CLSID needs the class name
            let name = if key.starts_with('{') { sys::string(HKEY_CLASSES_ROOT, &format!(r"CLSID\{clsid}"), "").filter(|s| !s.is_empty()).unwrap_or(key) } else { key };
            let on = !blocked(HKEY_CURRENT_USER, &clsid);
            out.push(Entry { name, clsid, on });
        }
    }
    out.sort_by_key(|e| e.name.to_lowercase());
    out
}

pub fn set(clsid: &str, on: bool) {
    if !clsid.starts_with('{') {
        // a desktop verb, not a COM handler: the page reuses the same row type, the ids of the verb rows
        // are the verb keys (patch 2, G5 and G7)
        set_verb(clsid, on);
        return;
    }
    unsafe {
        if on {
            RegDeleteKeyValueW(HKEY_CURRENT_USER, wide(BLOCKED).as_ptr(), wide(clsid).as_ptr());
        } else {
            let data = wide("WinRust");
            let rc = RegSetKeyValueW(HKEY_CURRENT_USER, wide(BLOCKED).as_ptr(), wide(clsid).as_ptr(), REG_SZ, data.as_ptr() as _, (data.len() * 2) as u32);
            debug_assert_eq!(rc, ERROR_SUCCESS);
        }
    }
}

/// The desktop background's plain shell verbs (patch 2, G5 and G7) — "Open command prompt here" and its
/// administrator variant, the suite's own WinRTerminal when it is installed (round 24), plus the NVIDIA
/// Control Panel when its program is on disk. These are the plain "shell\verb" entries the COM list above
/// deliberately does not cover, written under HKCU so a toggle-off undoes them completely. The admin
/// row's verb key is named "runas": that is the verb Windows runs elevated; its command carries an empty
/// DelegateExecute so the command itself is what runs (pushd on the folder that was clicked), and
/// HasLUAShield draws the shield.
const VERB_ROOT: &str = r"Software\Classes\Directory\Background\shell";
const CMD_HERE: &str = r#"cmd.exe /s /k pushd "%V""#;

pub struct VerbSpec {
    pub key: &'static str,
    pub label: String,
    pub command: String,
    pub elevate: bool,
}

/// The NVIDIA Control Panel of a stock driver install; None keeps the row off the page.
fn nvcpl_exe() -> Option<String> {
    std::env::var_os("ProgramFiles")
        .map(|p| Path::new(&p).join(r"NVIDIA Corporation\Control Panel Client\nvcplui.exe"))
        .filter(|p| p.is_file())
        .map(|p| p.to_string_lossy().into_owned())
}

/// WinRTerminal's verb command: the exe in quotes, the clicked folder as its `--cwd` argument
/// (%V is the folder Windows fills in). None when the Terminal is not installed.
fn wrt_command() -> Option<String> {
    winrust_common::install::winrterminal_exe()
        .map(|exe| format!(r#""{}" --cwd "%V""#, exe.to_string_lossy()))
}

/// wish's verb command: WinRTerminal opens its default `wish` profile on the clicked folder.
/// Both the emulator and the shell must be installed. None keeps the row off the page.
fn wish_command() -> Option<String> {
    let wrt = winrust_common::install::winrterminal_exe()?;
    winrust_common::install::wish_exe()?;
    Some(format!(r#""{}" --profile wish --cwd "%V""#, wrt.to_string_lossy()))
}

/// The specs of every verb the page offers: the two prompt rows always, the terminal row when
/// WinRTerminal is installed, the bash row when the emulator and wish both are, the NVIDIA row
/// only when the control panel is. `nvcpl` is the exe's path (None = not installed); `wrt` and
/// `wish` are the full command lines (None = not installed).
fn verb_specs(nvcpl: Option<String>, wrt: Option<String>, wish: Option<String>) -> Vec<VerbSpec> {
    let mut v = vec![
        VerbSpec {
            key: "WinRustCmdHere",
            label: t!("Открыть командную строку здесь", "Open command prompt here", ja: "ここでコマンド プロンプトを開く", pt: "Abrir a linha de comando aqui", zh: "在此处打开命令提示符", es: "Abrir el símbolo del sistema aquí", de: "Eingabeaufforderung hier öffnen", fr: "Ouvrir l'invite de commandes ici", tr: "Komut istemini burada aç", tw: "在此開啟命令提示字元", ko: "여기서 명령 프롬프트 열기", uk: "Відкрити командний рядок тут").to_string(),
            command: CMD_HERE.into(),
            elevate: false,
        },
        VerbSpec {
            key: "runas",
            label: t!("Открыть командную строку здесь (от администратора)", "Open command prompt here as administrator", ja: "ここでコマンド プロンプトを開く (管理者として)", pt: "Abrir a linha de comando aqui como administrador", zh: "以管理员身份在此处打开命令提示符", es: "Abrir el símbolo del sistema aquí como administrador", de: "Eingabeaufforderung hier als Administrator öffnen", fr: "Ouvrir l'invite de commandes ici en tant qu'administrateur", tr: "Komut istemini burada yönetici olarak aç", tw: "以系統管理員身分在此開啟命令提示字元", ko: "여기서 관리자 권한으로 명령 프롬프트 열기", uk: "Відкрити командний рядок тут (від адміністратора)").to_string(),
            command: CMD_HERE.into(),
            elevate: true,
        },
    ];
    if let Some(cmd) = wrt {
        v.push(VerbSpec {
            key: "WinRustTerminal",
            label: t!("Открыть WinRTerminal здесь", "Open WinRTerminal here", ja: "ここで WinRTerminal を開く", pt: "Abrir o WinRTerminal aqui", zh: "在此处打开 WinRTerminal", es: "Abrir WinRTerminal aquí", de: "WinRTerminal hier öffnen", fr: "Ouvrir WinRTerminal ici", tr: "WinRTerminal'i burada aç", tw: "在此開啟 WinRTerminal", ko: "여기서 WinRTerminal 열기", uk: "Відкрити WinRTerminal тут").to_string(),
            command: cmd,
            elevate: false,
        });
    }
    if let Some(cmd) = wish {
        v.push(VerbSpec {
            key: "WinRustWish",
            label: t!("Открыть bash-терминал здесь", "Open bash terminal here", ja: "ここで bash ターミナルを開く", pt: "Abrir terminal bash aqui", zh: "在此处打开 bash 终端", es: "Abrir terminal bash aquí", de: "Bash-Terminal hier öffnen", fr: "Ouvrir le terminal bash ici", tr: "bash terminalini burada aç", tw: "在此開啟 bash 終端機", ko: "여기서 bash 터미널 열기", uk: "Відкрити bash-термінал тут").to_string(),
            command: cmd,
            elevate: false,
        });
    }
    if let Some(exe) = nvcpl {
        v.push(VerbSpec {
            key: "WinRustNvCpl",
            label: t!("Панель управления NVIDIA", "NVIDIA Control Panel", ja: "NVIDIA コントロール パネル", pt: "Painel de controle da NVIDIA", zh: "NVIDIA 控制面板", es: "Panel de control de NVIDIA", de: "NVIDIA-Systemsteuerung", fr: "Panneau de configuration NVIDIA", tr: "NVIDIA kontrol paneli", tw: "NVIDIA 控制面板", ko: "NVIDIA 제어판", uk: "Панель керування NVIDIA").to_string(),
            command: format!(r#""{exe}""#),
            elevate: false,
        });
    }
    v
}

/// Whether the verb key is written out (the row's switch on the page).
fn verb_on(key: &str) -> bool {
    sys::string(HKEY_CURRENT_USER, &format!(r"{VERB_ROOT}\{key}"), "MUIVerb").is_some()
}

/// The page's verb rows, for the toggle list.
pub fn verbs() -> Vec<Entry> {
    verb_specs(nvcpl_exe(), wrt_command(), wish_command()).into_iter().map(|s| Entry { name: s.label, clsid: s.key.to_string(), on: verb_on(s.key) }).collect()
}

fn set_sz(path: &str, name: &str, value: &str) {
    unsafe {
        let data = wide(value);
        let rc = RegSetKeyValueW(HKEY_CURRENT_USER, wide(path).as_ptr(), wide(name).as_ptr(), REG_SZ, data.as_ptr() as _, (data.len() * 2) as u32);
        debug_assert_eq!(rc, ERROR_SUCCESS);
    }
}

/// Turns a desktop verb on or off. On: the verb key with its label, the command beneath it and the
/// elevation bookkeeping for "runas". Off: the whole key tree is deleted.
pub fn set_verb(key: &str, on: bool) {
    let path = format!(r"{VERB_ROOT}\{key}");
    if !on {
        unsafe { RegDeleteTreeW(HKEY_CURRENT_USER, wide(&path).as_ptr()); }
        return;
    }
    let Some(spec) = verb_specs(nvcpl_exe(), wrt_command(), wish_command()).into_iter().find(|s| s.key == key) else { return };
    set_sz(&path, "MUIVerb", &spec.label);
    if spec.elevate {
        set_sz(&path, "HasLUAShield", "");
    }
    set_sz(&format!(r"{path}\command"), "", &spec.command);
    if spec.elevate {
        set_sz(&format!(r"{path}\command"), "DelegateExecute", "");
    }
}

#[cfg(test)]
mod tests {
    use super::{clsid_of, server_path, verb_specs, CMD_HERE};

    #[test]
    fn the_clsid_is_the_value_or_the_key_name() {
        let id = "{23170F69-40C1-278A-1000-000100020000}";
        assert_eq!(clsid_of("7-Zip", Some(id)).as_deref(), Some(id));
        assert_eq!(clsid_of(&id.to_lowercase(), None).as_deref(), Some(id));
        assert_eq!(clsid_of("Broken", Some("not a clsid")), None);
    }

    #[test]
    fn the_server_path_is_the_bare_or_the_quoted_part() {
        assert_eq!(server_path(r"C:\Tools\7z.exe"), Some(r"C:\Tools\7z.exe"));
        assert_eq!(server_path(r#""C:\Tools\7z.exe" /quick"#), Some(r"C:\Tools\7z.exe"));
        assert_eq!(server_path("\"unterminated"), None);
    }

    #[test]
    fn the_desktop_verbs_are_the_two_prompts_and_the_nvidia_row_only_when_installed() {
        // no NVIDIA Control Panel: the two prompt rows, distinct keys, distinct labels
        let plain = verb_specs(None, None, None);
        assert_eq!(plain.len(), 2);
        assert_ne!(plain[0].key, plain[1].key);
        assert_ne!(plain[0].label, plain[1].label);
        // both prompts run cmd on the folder that was clicked; only the admin row is the runas verb
        assert!(plain.iter().all(|s| s.command == CMD_HERE));
        assert_eq!(plain.iter().filter(|s| s.elevate).count(), 1);
        assert_eq!(plain.iter().find(|s| s.elevate).unwrap().key, "runas");
        // installed: the NVIDIA row joins at the end, its command is the exe in quotes
        let with = verb_specs(Some(r"C:\Program Files\NVIDIA Corporation\Control Panel Client\nvcplui.exe".into()), None, None);
        assert_eq!(with.len(), 3);
        assert_eq!(with[2].key, "WinRustNvCpl");
        assert_eq!(with[2].command, r#""C:\Program Files\NVIDIA Corporation\Control Panel Client\nvcplui.exe""#);
        assert!(!with[2].elevate);
    }

    #[test]
    fn the_terminal_row_launches_the_suite_terminal_on_the_clicked_folder() {
        let cmd = r#""C:\Program Files\WinRust\winrterminal.exe" --cwd "%V""#.to_string();
        let with = verb_specs(None, Some(cmd.clone()), None);
        assert_eq!(with.len(), 3);
        assert_eq!(with[2].key, "WinRustTerminal");
        assert_eq!(with[2].command, cmd);
        assert!(!with[2].elevate);
        // and it does not displace the two prompt rows or the NVIDIA row
        assert_eq!(verb_specs(Some(r"C:\nvc\nvcplui.exe".into()), Some(cmd), None).len(), 4);
    }

    #[test]
    fn the_bash_row_opens_the_emulator_on_its_wish_profile() {
        let cmd = r#""C:\Program Files\WinRust\winrterminal.exe" --profile wish --cwd "%V""#.to_string();
        let with = verb_specs(None, None, Some(cmd.clone()));
        assert_eq!(with.len(), 3);
        assert_eq!(with[2].key, "WinRustWish");
        assert_eq!(with[2].command, cmd);
        assert!(!with[2].elevate);
        // wish after the terminal row, NVIDIA last: the order the page lists them in
        let wrt = r#""C:\Program Files\WinRust\winrterminal.exe" --cwd "%V""#.to_string();
        let both = verb_specs(Some(r"C:\nvc\nvcplui.exe".into()), Some(wrt), Some(cmd));
        assert_eq!(both.len(), 5);
        assert_eq!(both[2].key, "WinRustTerminal");
        assert_eq!(both[3].key, "WinRustWish");
        assert_eq!(both[4].key, "WinRustNvCpl");
    }
}
