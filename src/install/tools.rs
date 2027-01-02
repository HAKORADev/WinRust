//! wiztree, photoview, rust-settings, debloat, purge: small stand-alone tools, one exe each in the shared WinRust folder (L4).
use crate::*;
use super::wintools_links::{self, WT_LINKS};
use winrust_common::assoc::{PV_APP, PV_EXTS, PV_PROG, WT_REPLACES, WT_TYPES};

// ---------- wiztree, photoview, debloat: small stand-alone tools, one exe each in the WinRust folder ----------

/// WinRust Disk's exe. It used to be Program Files\wiztree, which on a case-blind file system is the folder of the
/// real WizTree: installing overwrote its WizTree.exe, the updater kept doing so, and removing deleted the folder (#410).
/// It lived in its own winrust-disk folder until L4 moved it into WinRust with the rest.
pub(crate) fn wz_dir() -> PathBuf {
    winrust_dir()
}

/// Where v0.8.1 and older put WinRust Disk.
fn wz_old() -> PathBuf {
    program_files().join(r"wiztree\wiztree.exe")
}

/// Our wiztree.exe, not the real WizTree.exe that may share its path: ours carries the WinRust name in its texts.
fn ours(exe: &Path) -> bool {
    fs::read(exe).is_ok_and(|b| has_mark(&b))
}

fn has_mark(b: &[u8]) -> bool {
    b.windows(7).any(|w| w == b"WinRust")
}

/// An install of v0.8.1 or older is still in Program Files\wiztree.
pub(crate) fn wz_old_install() -> bool {
    wz_old().is_file() && ours(&wz_old())
}

/// Takes our old exe out of Program Files\wiztree. Only that file: the folder goes only if it is empty afterwards, so the
/// real WizTree living there keeps everything of its own.
fn wz_drop_old() {
    let old = wz_old();
    if !wz_old_install() {
        return;
    }
    i18n::proc::kill_exe(&old);
    soft(&old.display().to_string(), retry(|| fs::remove_file(&old)));
    if let Some(d) = old.parent() {
        let _ = fs::remove_dir(d); // fails while anything else is in there, as it should
    }
}

pub(crate) fn pv_dir() -> PathBuf {
    winrust_dir()
}

pub(crate) fn st_dir() -> PathBuf {
    winrust_dir()
}

pub(crate) fn ks_dir() -> PathBuf {
    winrust_dir()
}

pub(crate) fn pu_dir() -> PathBuf {
    winrust_dir()
}

pub(crate) fn db_dir() -> PathBuf {
    winrust_dir()
}

/// Copies `exe` out of the payload into `dir` (an update: the running copy is killed first) and adds the Start Menu shortcut `lnk`.
pub(crate) fn tool_install(exe: &str, dir: &Path, lnk: Option<&str>) -> Result<(), String> {
    with_payload(&[exe], |d| {
        let dst = dir.join(exe);
        i18n::proc::kill_exe(&dst);
        fs::create_dir_all(dir).map_err(|e| e.to_string())?;
        put(&d.join(exe), &dst)?;
        if let Some(n) = lnk {
            soft(&tf!("ярлык «{n}» в меню Пуск не создан, поиск его не увидит", "Start menu shortcut '{n}' was not created, search will not find it", ja: "スタート メニューのショートカット '{n}' を作成できませんでした。検索で見つかりません", pt: "O atalho '{n}' do menu Iniciar não foi criado; a pesquisa não o encontrará", zh: "开始菜单快捷方式「{n}」未创建，搜索将找不到它", es: "no se creó el acceso directo «{n}» del menú Inicio; la búsqueda no lo encontrará", de: "Die Startmenü-Verknüpfung „{n}“ wurde nicht erstellt, die Suche findet sie nicht", fr: "le raccourci « {n} » du menu Démarrer n’a pas été créé ; il ne sera pas trouvé par la recherche", tr: "Başlat menüsünde '{n}' kısayolu oluşturulamadı; aramada görünmeyecek", tw: "未建立「開始」功能表捷徑「{n}」，搜尋將找不到它", uk: "ярлик «{n}» у меню «Пуск» не створено, пошук його не побачить"), shortcut(&start_lnk(n), &dst, ""));
        }
        Ok(())
    })
}

/// Ends the tool and deletes its exe (the folder is shared since L4: the launcher, the journal and
/// the other plugins' exes live in it too, so the folder goes only when the last of them left).
/// Whatever is still held after the retries is reported instead of left behind silently (#422).
pub(crate) fn tool_remove(exe: &str, dir: &Path, lnk: Option<&str>) {
    if let Some(n) = lnk {
        let _ = fs::remove_file(start_lnk(n));
    }
    let dst = dir.join(exe);
    i18n::proc::kill_exe(&dst);
    soft(&dst.display().to_string(), retry(|| fs::remove_file(&dst)));
    let _ = fs::remove_dir(dir); // only succeeds when empty
}

pub(crate) fn wt_dir() -> PathBuf {
    winrust_dir()
}

fn ifeo(exe: &str) -> String {
    format!(r"HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\{exe}")
}

fn wt_redirected(key: &str) -> bool {
    reg_str(key, "Debugger").is_some_and(|d| d.to_lowercase().contains("wintools.exe"))
}

/// IFEO Debugger, as for Task Manager: the system files stay untouched. Another program's Debugger is left alone.
fn wt_redirect() -> Result<(), String> {
    let exe = format!("\"{}\"", wt_dir().join("wintools.exe").display());
    for name in WT_REPLACES {
        let key = ifeo(name);
        if reg_str(&key, "Debugger").is_some() && !wt_redirected(&key) {
            soft(name, Err(tf!("уже заменён другой программой, не трогаю", "already replaced by another program, left alone", tw: "已由其他程式取代，保持不變", uk: "уже замінено іншою програмою, не чіпаю")));
            continue;
        }
        // Windows 11 filters notepad.exe to its Store app, which skips the Debugger above
        if reg_dword(&key, "UseFilter") == Some(1) {
            run("reg", &["add", &key, "/v", "WinRustUseFilter", "/t", "REG_DWORD", "/d", "1", "/f"])?;
            run("reg", &["add", &key, "/v", "UseFilter", "/t", "REG_DWORD", "/d", "0", "/f"])?;
        }
        run("reg", &["add", &key, "/v", "Debugger", "/t", "REG_SZ", "/d", &exe, "/f"])?;
    }
    Ok(())
}

fn wt_restore() -> Result<(), String> {
    for name in WT_REPLACES {
        let key = ifeo(name);
        if wt_redirected(&key) {
            run("reg", &["delete", &key, "/v", "Debugger", "/f"])?;
        }
        if reg_dword(&key, "WinRustUseFilter") == Some(1) {
            run("reg", &["add", &key, "/v", "UseFilter", "/t", "REG_DWORD", "/d", "1", "/f"])?;
            run("reg", &["delete", &key, "/v", "WinRustUseFilter", "/f"])?;
        }
    }
    Ok(())
}

fn wt_links(remove: bool) {
    let exe = wt_dir().join("wintools.exe");
    let quote = |p: &Path| format!("'{}'", p.display().to_string().replace('\'', "''"));
    for (i, (ru, en, tool)) in WT_LINKS.into_iter().enumerate() {
        let preferred = start_lnk(i18n::tables::extra(en, t!(ru, en)));
        let names = wintools_links::names(ru, en).into_iter().map(|n| quote(&start_lnk(n))).collect::<Vec<_>>().join(",");
        let script = format!("& {{\n{}\n}} {} '{tool}' {i} {} @({names}) ${remove}",
            include_str!("wintools-link.ps1"), quote(&exe), quote(&preferred));
        soft(en, run("powershell", &["-NoProfile", "-NonInteractive", "-Command", &script]));
    }
}

/// Shortcuts, then Windows' own programs are redirected to ours.
pub(crate) fn wt_install() -> Result<(), String> {
    tool_install("wintools.exe", &wt_dir(), None)?;
    wt_links(false);
    soft("Open with", wt_open_with());
    wt_redirect()
}

/// "Open with" and Default apps entries; Windows lets only the user pick the default.
fn wt_open_with() -> Result<(), String> {
    let exe = wt_dir().join("wintools.exe").display().to_string();
    let add = |key: &str, name: Option<&str>, data: &str| {
        let mut a = vec!["add", key, "/d", data, "/f"];
        match name {
            Some(n) => a.extend(["/v", n]),
            None => a.push("/ve"),
        }
        run("reg", &a)
    };
    for (prog, app, tool, what, exts) in WT_TYPES {
        let what = i18n::tables::extra(what, what);
        add(&format!(r"HKLM\SOFTWARE\Classes\{prog}"), None, what)?;
        add(&format!(r"HKLM\SOFTWARE\Classes\{prog}\shell\open\command"), None, &format!("\"{exe}\" {tool} \"%1\""))?;
        let caps = format!(r"SOFTWARE\WinRust\wintools\{tool}\Capabilities");
        add(&format!(r"HKLM\{caps}"), Some("ApplicationName"), i18n::tables::extra(app, app))?;
        add(&format!(r"HKLM\{caps}"), Some("ApplicationDescription"), what)?;
        for e in exts {
            add(&format!(r"HKLM\{caps}\FileAssociations"), Some(&format!(".{e}")), prog)?;
            add(&format!(r"HKLM\SOFTWARE\Classes\.{e}\OpenWithProgids"), Some(prog), "")?;
        }
        add(r"HKLM\SOFTWARE\RegisteredApplications", Some(app), &caps)?;
    }
    Ok(())
}

fn wt_open_without() {
    for (prog, app, _, _, exts) in WT_TYPES {
        for e in exts {
            let _ = run("reg", &["delete", &format!(r"HKLM\SOFTWARE\Classes\.{e}\OpenWithProgids"), "/v", prog, "/f"]);
        }
        let _ = run("reg", &["delete", r"HKLM\SOFTWARE\RegisteredApplications", "/v", app, "/f"]);
        let _ = run("reg", &["delete", &format!(r"HKLM\SOFTWARE\Classes\{prog}"), "/f"]);
    }
    let _ = run("reg", &["delete", r"HKLM\SOFTWARE\WinRust\wintools", "/f"]);
}

pub(crate) fn wt_uninstall() -> Result<(), String> {
    wt_restore()?; // first: with the exe gone, Notepad and the rest would not start at all
    wt_links(true);
    wt_open_without();
    tool_remove("wintools.exe", &wt_dir(), None);
    Ok(())
}

pub(crate) fn st_install() -> Result<(), String> {
    let r = tool_install("rust-settings.exe", &st_dir(), Some("WinRust Settings")).and_then(|_| tool_install("rs-wallpaper.exe", &st_dir(), None));
    // the update ended a playing video wallpaper: start it again (it exits at once when none is chosen)
    let player = st_dir().join("rs-wallpaper.exe");
    if player.is_file() {
        let _ = winrust_common::launch::executable_args(&player, &[]);
    }
    // replacing the exe ended the night-light helper (same exe), and the filter then went away for good at the next game or
    // sleep. Only while it is on: a helper started with the filter off puts neutral colours over a calibrated screen.
    let exe = st_dir().join("rust-settings.exe");
    if exe.is_file() && reg_dword(r"HKCU\Software\WinRust\NightLight", "Kelvin").is_some_and(|k| k > 0) {
        let _ = winrust_common::launch::executable_args(&exe, &["--nightlight"]);
    }
    r
}

pub(crate) fn st_uninstall() -> Result<(), String> {
    i18n::proc::kill_exe(&st_dir().join("rs-wallpaper.exe"));
    let _ = run("reg", &["delete", r"HKCU\Software\Microsoft\Windows\CurrentVersion\Run", "/v", "WinRustWallpaper", "/f"]);
    tool_remove("rust-settings.exe", &st_dir(), Some("WinRust Settings")); // also ends the night-light helper (same exe)
    // what the night-light switch left for the user: its autostart value and its setting
    let _ = run("reg", &["delete", r"HKCU\Software\Microsoft\Windows\CurrentVersion\Run", "/v", "WinRustNightLight", "/f"]);
    let _ = run("reg", &["delete", r"HKCU\Software\WinRust\NightLight", "/f"]);
    // right-click menu entries turned off in Settings (data "WinRust") come back; the user's own blocks stay
    let blocked = r"HKCU\Software\Microsoft\Windows\CurrentVersion\Shell Extensions\Blocked";
    if let Ok(list) = out("reg", &["query", blocked, "/f", "WinRust", "/d", "/e"]) {
        for id in list.lines().filter_map(|l| l.split_whitespace().next()).filter(|id| id.starts_with('{')) {
            let _ = run("reg", &["delete", blocked, "/v", id, "/f"]);
        }
    }
    // the desktop verbs rust-settings wrote (patch 2, G5/G7): the fixed key names, so the uninstall
    // removes exactly ours. The admin row is the "runas" verb itself — ours is the only writer of that
    // key under the user's Directory\Background\shell, its MUIVerb is ours
    let verbs = r"HKCU\Software\Classes\Directory\Background\shell";
    for key in ["WinRustCmdHere", "WinRustNvCpl", "runas"] {
        let _ = run("reg", &["delete", &format!(r"{verbs}\{key}"), "/f"]);
    }
    Ok(())
}

pub(crate) fn ks_install() -> Result<(), String> {
    tool_install("rust-shortcuts.exe", &ks_dir(), Some("WinRust Shortcuts"))
}

pub(crate) fn ks_uninstall() -> Result<(), String> {
    tool_remove("rust-shortcuts.exe", &ks_dir(), Some("WinRust Shortcuts"));
    Ok(())
}

/// rust-explorer as a plain file manager next to the Windows taskbar (#196): nothing replaced, no topbar needed.
/// The copy has its own name: installing or removing it must not end the rust-explorer that is the shell.
pub(crate) fn files_dir() -> PathBuf {
    winrust_dir()
}

pub(crate) fn files_install() -> Result<(), String> {
    with_payload(&["rust-explorer.exe"], |d| {
        let dst = files_dir().join(FILES_EXE);
        i18n::proc::kill_exe(&dst);
        fs::create_dir_all(files_dir()).map_err(|e| e.to_string())?;
        put(&d.join("rust-explorer.exe"), &dst)?;
        soft("WinRust Explorer", shortcut(&start_lnk("WinRust Explorer"), &dst, ""));
        soft("archive file types", crate::install::explorer::archive_assoc_install());
        Ok(())
    })
}

pub(crate) fn files_uninstall() -> Result<(), String> {
    soft("archive file types", crate::install::explorer::archive_assoc_remove());
    tool_remove(FILES_EXE, &files_dir(), Some("WinRust Explorer"));
    Ok(())
}

/// Also moves an old install out of the real WizTree's folder: the shortcut then points at the new place.
pub(crate) fn wz_install() -> Result<(), String> {
    tool_install("wiztree.exe", &wz_dir(), Some("WinRust Disk"))?;
    wz_drop_old();
    Ok(())
}

pub(crate) fn wz_uninstall() -> Result<(), String> {
    tool_remove("wiztree.exe", &wz_dir(), Some("WinRust Disk"));
    wz_drop_old();
    Ok(())
}

/// "Open with" entry and a Default apps entry; the default itself stays the user's choice (Windows does not allow setting it from code).
pub(crate) fn pv_install() -> Result<(), String> {
    tool_install("photoview.exe", &pv_dir(), Some("Photo viewer"))?;
    let exe = pv_dir().join("photoview.exe").display().to_string().replace('\\', r"\\");
    let mut reg = format!(
        "Windows Registry Editor Version 5.00\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\{PV_PROG}]\r\n@=\"Picture\"\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\{PV_PROG}\\shell\\open\\command]\r\n@=\"\\\"{exe}\\\" \\\"%1\\\"\"\r\n\r\n\
         [HKEY_LOCAL_MACHINE\\SOFTWARE\\WinRust\\PhotoView\\Capabilities]\r\n\"ApplicationName\"=\"{PV_APP}\"\r\n\"ApplicationDescription\"=\"Fast picture viewer\"\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\WinRust\\PhotoView\\Capabilities\\FileAssociations]\r\n"
    );
    for e in PV_EXTS {
        reg += &format!("\".{e}\"=\"{PV_PROG}\"\r\n");
    }
    reg += &format!("\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\RegisteredApplications]\r\n\"{PV_APP}\"=\"SOFTWARE\\\\WinRust\\\\PhotoView\\\\Capabilities\"\r\n");
    for e in PV_EXTS {
        reg += &format!("\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\.{e}\\OpenWithProgids]\r\n\"{PV_PROG}\"=hex(0):\r\n");
    }
    // the .reg lives in Program Files (admin-only), not %TEMP%
    let f = pv_dir().join("register.reg");
    fs::write(&f, reg).map_err(|e| format!("{}: {e}", f.display()))?;
    let r = run("reg", &["import", &f.display().to_string()]);
    let _ = fs::remove_file(&f);
    r
}

pub(crate) fn pv_uninstall() -> Result<(), String> {
    for e in PV_EXTS {
        let _ = run("reg", &["delete", &format!(r"HKLM\SOFTWARE\Classes\.{e}\OpenWithProgids"), "/v", PV_PROG, "/f"]);
    }
    let _ = run("reg", &["delete", r"HKLM\SOFTWARE\RegisteredApplications", "/v", PV_APP, "/f"]);
    let _ = run("reg", &["delete", &format!(r"HKLM\SOFTWARE\Classes\{PV_PROG}"), "/f"]);
    let _ = run("reg", &["delete", r"HKLM\SOFTWARE\WinRust\PhotoView", "/f"]);
    tool_remove("photoview.exe", &pv_dir(), Some("Photo viewer"));
    Ok(())
}

pub(crate) fn terminal_dir() -> PathBuf {
    winrust_dir()
}

/// The .sh ProgID the association registers (round 29).
const WISH_PROG: &str = "WinRust.WishScript";

/// WinRTerminal: the ConPTY terminal over CMD/PowerShell/custom profiles. A file in the WinRust
/// folder and a "WinRTerminal" Start menu shortcut; wish.exe (round 25's bash-like shell) rides
/// along beside it with a "wish" Start menu shortcut of its own, and wutils.exe (round 26's
/// wave-1 tools) rides beside wish so the shell's `ls`, `grep` & friends resolve. Round 29 adds
/// the user PATH entry for that folder (typing `wish` opens the shell in any new CMD or
/// PowerShell) and the .sh file type (the wish icon, double-click runs the script in wish).
pub(crate) fn terminal_install() -> Result<(), String> {
    tool_install("winrterminal.exe", &terminal_dir(), Some("WinRTerminal"))?;
    tool_install("wish.exe", &terminal_dir(), Some("wish"))?;
    tool_install("wutils.exe", &terminal_dir(), None)?;
    soft("wish on PATH", terminal_path_install());
    soft("wish .sh association", terminal_assoc_install());
    Ok(())
}

pub(crate) fn terminal_uninstall() -> Result<(), String> {
    soft("wish PATH entry", terminal_path_remove());
    soft("wish .sh association", terminal_assoc_remove());
    tool_remove("winrterminal.exe", &terminal_dir(), Some("WinRTerminal"));
    tool_remove("wish.exe", &terminal_dir(), Some("wish"));
    tool_remove("wutils.exe", &terminal_dir(), None);
    Ok(())
}

/// The terminal folder on the user PATH (HKCU\Environment), so `wish` resolves in new shells.
/// REG_EXPAND_SZ keeps %SystemRoot%-style entries working; only our folder is appended and only
/// our exact entry is removed on uninstall.
fn user_path_now() -> Option<String> {
    let o = out("reg", &["query", r"HKCU\Environment", "/v", "Path"]).ok()?;
    // the query prints "    Path    REG_EXPAND_SZ    C:\...;D:\...": name, type, then the data
    // (splitn keeps spaces inside the data column intact)
    let line = o.lines().find(|l| l.trim().to_uppercase().starts_with("PATH"))?;
    let mut cols = line.trim_start().splitn(3, char::is_whitespace);
    let _name = cols.next()?;
    let typ = cols.next()?;
    if !typ.eq_ignore_ascii_case("REG_EXPAND_SZ") { return None; } // unexpected shape: do not touch it
    Some(cols.next().unwrap_or("").trim().to_string())
}

fn user_path_has(parts: &str, dir: &str) -> bool {
    parts.split(';').any(|p| p.trim().eq_ignore_ascii_case(dir))
}

pub(crate) fn terminal_path_install() -> Result<(), String> {
    let dir = terminal_dir().display().to_string();
    if let Some(cur) = user_path_now() {
        if user_path_has(&cur, &dir) {
            return Ok(());
        }
        let mut parts: Vec<String> = cur.split(';').filter(|p| !p.trim().is_empty()).map(|p| p.trim().to_string()).collect();
        parts.push(dir);
        let joined = parts.join(";");
        set_user_path(&joined)?;
    } else {
        // no readable value: set ours alone rather than overwrite blind
        set_user_path(&dir)?;
    }
    broadcast_environment_change();
    Ok(())
}

pub(crate) fn terminal_path_remove() -> Result<(), String> {
    let dir = terminal_dir().display().to_string();
    let Some(cur) = user_path_now() else { return Ok(()) };
    if !user_path_has(&cur, &dir) {
        return Ok(());
    }
    let joined: Vec<&str> = cur.split(';').filter(|p| !p.trim().eq_ignore_ascii_case(&dir)).collect();
    set_user_path(&joined.join(";"))?;
    broadcast_environment_change();
    Ok(())
}

fn set_user_path(data: &str) -> Result<(), String> {
    run("reg", &["add", r"HKCU\Environment", "/v", "Path", "/t", "REG_EXPAND_SZ", "/d", data, "/f"])
}

/// New processes see a PATH change only after Explorer hears WM_SETTINGCHANGE.
fn broadcast_environment_change() {
    let _ = run("powershell", &["-NoProfile", "-Command",
        "Add-Type -Namespace W -Name E -MemberDefinition '[DllImport(\"user32.dll\", SetLastError = true)] public static extern IntPtr SendMessageTimeout(IntPtr h, uint m, UIntPtr w, string l, uint f, uint t, out UIntPtr r);'; $r = [UIntPtr]::Zero; [W.E]::SendMessageTimeout([IntPtr]0xFFFF, 0x1A, [UIntPtr]::Zero, 'Environment', 2, 5000, [ref]$r) | Out-Null"]);
}

/// The .sh file type: our ProgID with the wish icon and `wish.exe "%1"` as the open command,
/// set as the default for .sh (stock Windows ships none) and offered in Open With. Uninstall
/// removes our keys and restores .sh only when it still points at us.
pub(crate) fn terminal_assoc_install() -> Result<(), String> {
    let exe = terminal_dir().join("wish.exe").display().to_string().replace('\\', r"\\");
    let reg = format!(
        "Windows Registry Editor Version 5.00\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\{WISH_PROG}]\r\n@=\"Wish Shell Script\"\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\{WISH_PROG}\\DefaultIcon]\r\n@=\"{exe},0\"\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\{WISH_PROG}\\shell\\open\\command]\r\n@=\"\\\"{exe}\\\" \\\"%1\\\"\"\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\.sh]\r\n@=\"{WISH_PROG}\"\r\n\r\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\.sh\\OpenWithProgids]\r\n\"{WISH_PROG}\"=hex(0):\r\n"
    );
    // the .reg lives in the WinRust folder (admin-written), not %TEMP%
    let f = terminal_dir().join("wishassoc.reg");
    fs::write(&f, reg).map_err(|e| format!("{}: {e}", f.display()))?;
    let r = run("reg", &["import", &f.display().to_string()]);
    let _ = fs::remove_file(&f);
    r
}

pub(crate) fn terminal_assoc_remove() -> Result<(), String> {
    // .sh keeps its default only while it still points at our ProgID
    if let Ok(o) = out("reg", &["query", r"HKLM\SOFTWARE\Classes\.sh", "/ve"]) {
        if o.to_lowercase().contains(&WISH_PROG.to_lowercase()) {
            let _ = run("reg", &["delete", r"HKLM\SOFTWARE\Classes\.sh", "/f"]);
        }
    }
    run("reg", &["delete", &format!(r"HKLM\SOFTWARE\Classes\{WISH_PROG}"), "/f"])
}

/// Installing = applying: debloat.exe --apply writes an undo file first, uninstalling plays it back.
pub(crate) fn db_install() -> Result<(), String> {
    tool_install("debloat.exe", &db_dir(), None)?;
    out(&db_dir().join("debloat.exe").display().to_string(), &["--apply"]).map(|_| ())
}

pub(crate) fn db_uninstall() -> Result<(), String> {
    let exe = db_dir().join("debloat.exe");
    if exe.is_file() {
        out(&exe.display().to_string(), &["--undo"])?; // on failure the exe and the undo file stay, so it can be repeated
    }
    tool_remove("debloat.exe", &db_dir(), None);
    Ok(())
}

/// The services debloat as its own option: the same debloat.exe, the 'services' group (the author's
/// kill list). The exe ships with the task manager and with 'Turn off the junk'; when neither put
/// it anywhere, it is copied here — so the option never depends on another one being installed.
pub(crate) fn svckill_exe() -> Option<PathBuf> {
    [tm_dir().join("debloat.exe"), db_dir().join("debloat.exe")].into_iter().find(|p| p.is_file())
}

pub(crate) fn svckill_install() -> Result<(), String> {
    if svckill_exe().is_none() {
        tool_install("debloat.exe", &db_dir(), None)?;
    }
    let exe = svckill_exe().ok_or("debloat.exe is missing (reinstall)")?;
    out(&exe.display().to_string(), &["--apply", "services"]).map(|_| ())
}

pub(crate) fn svckill_uninstall() -> Result<(), String> {
    let Some(exe) = svckill_exe() else {
        // without the undo tool the services stay off while the option reads as on: report it instead of a false "removed"
        return Err(t!("debloat.exe не найден: вернуть службы нечем — сначала установите «Отключить лишнее», затем повторите удаление", "debloat.exe is missing: nothing can undo the services — install 'Turn off the junk' first, then remove this again", ja: "debloat.exe が見つかりません: サービスを元に戻せません — まず「不要な機能をオフ」をインストールしてから、もう一度削除してください", pt: "debloat.exe não encontrado: nada pode desfazer os serviços — primeiro instale 'Desativar o lixo' e remova novamente", zh: "找不到 debloat.exe：无法还原服务——请先安装「关闭多余功能」，然后再重新卸载", es: "falta debloat.exe: nada puede deshacer los servicios — instala primero 'Turn off the junk' y quítalo de nuevo", de: "debloat.exe fehlt: nichts kann die Dienste zurücksetzen — zuerst 'Turn off the junk' installieren, dann erneut entfernen", fr: "debloat.exe est absent : rien ne peut rétablir les services — installez d'abord « Turn off the junk », puis supprimez à nouveau", tr: "debloat.exe yok: hizmetleri geri getirecek bir şey yok — önce 'Turn off the junk' kurun, sonra kaldırmayı yineleyin", tw: "找不到 debloat.exe：無法還原服務——請先安裝「關閉多余功能」，然後再解除安裝一次", uk: "debloat.exe відсутній: повернути служби нічим — спочатку встановіть «Вимкнути зайве», потім повторіть видалення").to_string());
    };
    out(&exe.display().to_string(), &["--undo", "services"]).map(|_| ()) // on failure the undo file stays, so it can be repeated
}

/// The option's installed state is the group's undo file: applying from the Tinkers page shows here
/// as installed too, and uninstalling from here is the same undo.
pub(crate) fn svckill_applied() -> bool {
    program_data().join("winrust-debloat").join("undo-services.txt").is_file()
}

/// Installing = removing: purge.exe --apply deletes the bundled apps and telemetry tasks FOR GOOD. Uninstalling only deletes
/// purge.exe itself; there is nothing to put back. OneDrive and Edge are not part of it (`purge.exe --apply --onedrive --edge`).
pub(crate) fn pu_install() -> Result<(), String> {
    let update = pu_dir().join("purge.exe").is_file();
    tool_install("purge.exe", &pu_dir(), None)?;
    // an update only replaces the exe: removing apps again would take the ones the person has reinstalled since
    if !update {
        // Windows refuses some apps on some builds (#296). What is gone is gone: a rollback would only take purge.exe away
        soft("purge", out(&pu_dir().join("purge.exe").display().to_string(), &["--apply"]).map(|_| ()));
    }
    Ok(())
}

pub(crate) fn pu_uninstall() -> Result<(), String> {
    tool_remove("purge.exe", &pu_dir(), None);
    Ok(())
}
