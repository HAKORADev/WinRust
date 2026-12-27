//! L3: the processes that hold a plugin's files, named and closed, so the removal can run once more.
//! This half is pure (the tests pin it); the Windows scan and the closing live in mod.rs.
use winrust_common::tf;

/// One process that runs from the plugin's folder.
pub(crate) struct Holder {
    pub pid: u32,
    pub name: String,
}

/// Whether the exe path sits inside `dir`. Windows paths are case-insensitive and the extended-length
/// prefix may appear; a sibling folder (`rs-search-old`) is somebody else's and does not match.
pub(crate) fn runs_from(path: &str, dir: &str) -> bool {
    let want = format!("{}\\", dir.trim_end_matches('\\').to_lowercase());
    let p = path.trim_start_matches(r"\\?\").to_lowercase();
    p.starts_with(&want) && p.len() > want.len()
}

/// Whether the exe path IS `file` — the L4 holder scan. Every suite exe shares the one WinRust
/// folder since L4, so "runs from the plugin's folder" would name the whole suite; a holder of a
/// plugin is a process started from one of that plugin's own files.
pub(crate) fn runs_as(path: &str, file: &str) -> bool {
    path.trim_start_matches(r"\\?\").to_lowercase() == file.trim_start_matches(r"\\?\").to_lowercase()
}

/// "topbar.exe (1234), rust-explorer.exe (4567)" — how the holders go to the log and the error.
pub(crate) fn holder_line(h: &[Holder]) -> String {
    h.iter().map(|x| format!("{} ({})", x.name, x.pid)).collect::<Vec<_>>().join(", ")
}

/// What may be closed: the holders run the plugin's own files, but the system set is never ended (it
/// cannot really run from a plugin folder — this is the belt over the braces) and the uninstaller
/// does not end itself.
pub(crate) fn killable(x: &Holder, self_pid: u32) -> bool {
    x.pid != self_pid && !SYSTEM.iter().any(|n| n.eq_ignore_ascii_case(&x.name))
}

const SYSTEM: [&str; 8] = ["system", "smss.exe", "csrss.exe", "wininit.exe", "winlogon.exe", "services.exe", "lsass.exe", "svchost.exe"];

/// The removal was asked once more and the plugin's own check still says installed: the gate's remedy
/// stays the same, but now it names who exactly holds the files.
pub(crate) fn still_held(gate: String, h: &[Holder]) -> String {
    if h.is_empty() {
        gate
    } else {
        format!("{gate} {}", tf!("занято процессами: {}", "held by: {}", ja: "使用中のプロセス: {}", pt: "em uso por: {}", zh: "占用进程：{}", es: "en uso por: {}", de: "in Benutzung durch: {}", fr: "utilisé par : {}", tr: "şu süreçler kullanıyor: {}", tw: "占用中的處理程序：{}", uk: "утримують процеси: {}", holder_line(h)))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn h(pid: u32, name: &str) -> Holder {
        Holder { pid, name: name.into() }
    }

    #[test]
    fn the_holders_read_as_a_list_of_names_and_pids() {
        let line = holder_line(&[h(123, "topbar.exe"), h(456, "rust-explorer.exe")]);
        assert_eq!(line, "topbar.exe (123), rust-explorer.exe (456)");
        assert_eq!(holder_line(&[]), "");
    }

    #[test]
    fn only_an_exe_inside_the_folder_counts() {
        let dir = r"C:\Program Files\WinRust\rs-search";
        assert!(runs_from(r"C:\Program Files\WinRust\rs-search\rs.exe", dir));
        assert!(runs_from(r"c:\PROGRAM FILES\winrust\RS-SEARCH\RS.EXE", dir), "Windows paths are case-insensitive");
        assert!(runs_from(r"\\?\C:\Program Files\WinRust\rs-search\rs.exe", dir), "the extended-length prefix may appear");
        assert!(!runs_from(r"C:\Program Files\WinRust\rs-search-old\rs.exe", dir), "a sibling folder is somebody else's");
        assert!(!runs_from(r"C:\Program Files\WinRust\rs-search", dir), "the folder itself is not an exe");
        assert!(!runs_from(r"C:\Windows\explorer.exe", dir));
    }

    #[test]
    fn the_system_set_and_the_uninstaller_itself_are_never_ended() {
        let me = std::process::id();
        assert!(killable(&h(7, "topbar.exe"), me));
        assert!(!killable(&h(me, "topbar.exe"), me), "the uninstaller does not end itself");
        assert!(!killable(&h(8, "winlogon.exe"), me), "a system process is never ended");
        assert!(!killable(&h(9, "SVCHOST.EXE"), me), "the guard is case-insensitive");
    }

    #[test]
    fn a_holder_of_one_file_is_a_process_started_from_exactly_it() {
        let f = r"C:\Program Files\WinRust\topbar.exe";
        assert!(runs_as(r"C:\Program Files\WinRust\topbar.exe", f));
        assert!(runs_as(r"c:\PROGRAM FILES\WINRUST\TOPBAR.EXE", f), "Windows paths are case-insensitive");
        assert!(runs_as(r"\\?\C:\Program Files\WinRust\topbar.exe", f), "the extended-length prefix may appear");
        assert!(!runs_as(r"C:\Program Files\topbar\topbar.exe", f), "the old folder's copy is a different file");
        assert!(!runs_as(r"C:\Program Files\WinRust\reshell.exe", f), "a suite sibling is not this file");
        assert!(!runs_as(r"C:\Program Files\WinRust\topbar.exe.old", f), "a swap leftover is not the exe");
    }

    #[test]
    fn the_survivors_are_named_in_the_error() {
        let gate = "удаление не завершено: файлы ещё на месте".to_string();
        assert_eq!(still_held(gate.clone(), &[]), gate, "nobody seen: the plain gate text stands");
        let e = still_held(gate, &[h(123, "topbar.exe")]);
        assert!(e.contains("процессами"), "tests run in Russian: {e}");
        assert!(e.contains("topbar.exe (123)"), "{e}");
        assert!(e.contains("удаление не завершено"), "the gate's own text stays: {e}");
    }
}
