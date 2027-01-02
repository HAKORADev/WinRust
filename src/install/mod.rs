//! Install logic, shared by the window and the command line so both do exactly the same thing:
//! process/registry helpers, the embedded payload, and one file per plugin with its install/uninstall pair.
use crate::*;
pub(crate) mod explorer;
mod gone;
mod holders;
mod journal;
mod layout;
mod put;
mod search;
mod session;
mod taskmgr;
mod tools;
mod topbar;
mod trial;
pub(crate) mod trial_state;
mod wintools_links;
pub(crate) use {explorer::*, gone::*, holders::*, journal::*, layout::*, put::*, search::*, session::*, taskmgr::*, tools::*, topbar::*, trial::*};

pub(crate) fn out(prog: &str, args: &[&str]) -> Result<String, String> {
    // reg.exe: HKCU means the signed-in user's, not the elevated account's (see session.rs)
    let owned: Vec<String> = if prog == "reg" { i18n::reg::user_args(args) } else { args.iter().map(|a| a.to_string()).collect() };
    let o = Command::new(winrust_common::launch::system_program(prog)).args(&owned).creation_flags(0x0800_0000).output().map_err(|e| format!("{prog}: {e}"))?;
    if o.status.success() {
        Ok(String::from_utf8_lossy(&o.stdout).into_owned())
    } else {
        Err(format!("{prog} {}: {}{}", owned.join(" "), String::from_utf8_lossy(&o.stdout).trim(), String::from_utf8_lossy(&o.stderr).trim()))
    }
}

pub(crate) fn run(prog: &str, args: &[&str]) -> Result<(), String> {
    out(prog, args).map(|_| ())
}

// Non-fatal failures of one install: shown as a count in the status line, spelled out in install.log.
pub(crate) static WARN: Mutex<Vec<String>> = Mutex::new(Vec::new());

pub(crate) fn soft(what: &str, r: Result<(), String>) {
    if let Err(e) = r {
        WARN.lock().unwrap().push(format!("{what}: {e}"));
    }
}

pub(crate) fn program_data() -> PathBuf {
    PathBuf::from(winrust_common::launch::program_data_dir())
}

/// Start Menu shortcut: search and the bar's Start panel list Start Menu shortcuts only.
pub(crate) fn start_lnk(name: &str) -> PathBuf {
    program_data().join(format!(r"Microsoft\Windows\Start Menu\Programs\{name}.lnk"))
}

pub(crate) fn shortcut(lnk: &Path, target: &Path, args: &str) -> Result<(), String> {
    run("powershell", &["-NoProfile", "-Command", &format!("$s=(New-Object -ComObject WScript.Shell).CreateShortcut('{}'); $s.TargetPath='{}'; $s.Arguments='{args}'; $s.Save()", lnk.display(), target.display())])
}

pub(crate) fn log(s: &str) {
    let d = program_data().join("plugin-launcher");
    // SYSTEM and admins append here: a folder another user made first must not stay theirs (a link in place of the log
    // would send the lines anywhere). A junction is removed, not followed: its target is somebody else's folder.
    if fs::symlink_metadata(&d).is_ok_and(|m| m.file_type().is_symlink()) {
        let _ = fs::remove_dir(&d);
    }
    let _ = fs::create_dir_all(&d);
    static LOCK: std::sync::Once = std::sync::Once::new();
    LOCK.call_once(|| {
        let dir = d.display().to_string();
        let _ = run("icacls", &[&dir, "/setowner", "*S-1-5-32-544", "/Q"]);
        let _ = run("icacls", &[&dir, "/inheritance:r", "/grant:r", "*S-1-5-32-544:(OI)(CI)F", "*S-1-5-18:(OI)(CI)F", "*S-1-5-32-545:(OI)(CI)RX", "/Q"]);
    });
    let file = d.join("install.log");
    if fs::symlink_metadata(&file).is_ok_and(|m| m.file_type().is_symlink()) {
        let _ = fs::remove_file(&file);
    }
    if let Ok(mut f) = fs::OpenOptions::new().create(true).append(true).open(file) {
        let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs());
        let _ = writeln!(f, "[{t}] {s}"); // shortcut: unix seconds, no date formatting; upgrade if the log gets read by humans a lot
    }
}

pub(crate) fn reg_dword(key: &str, name: &str) -> Option<u32> {
    i18n::reg::dword(&out("reg", &["query", key, "/v", name]).ok()?)
}

/// A REG_SZ (or any string-like) value as text.
pub(crate) fn reg_str(key: &str, name: &str) -> Option<String> {
    i18n::reg::value(&out("reg", &["query", key, "/v", name]).ok()?).map(|(_, d)| d.to_string())
}

include!(concat!(env!("OUT_DIR"), "/payload.rs")); // PAYLOAD: the exes listed in payload.txt, embedded by build.rs

/// Update without rebuilding the launcher: from a cargo `target\release` build an exe in the repository's `payload\`
/// wins over the embedded copy (two levels up). Only that layout is trusted: a `payload\` next to the launcher could
/// be a user's Downloads folder, and an installer started from there must never unpack the user's exes into Program
/// Files and SYSTEM tasks.
pub(crate) fn disk_payload() -> Option<PathBuf> {
    let exe = env::current_exe().ok()?;
    let d = exe.parent()?;
    d.ends_with(r"target\release").then(|| d.join(r"..\..\payload")).filter(|p| p.is_dir())
}

/// Unpacks the `need`ed bundled plugins, runs `f` on them, deletes them. The folder is under Program Files (admin-only writable),
/// not %TEMP%: a user-level process must not be able to swap an exe that is about to be installed as a SYSTEM task.
pub(crate) fn with_payload<T>(need: &[&str], f: impl FnOnce(&Path) -> Result<T, String>) -> Result<T, String> {
    let d = program_files().join(format!("plugin-launcher-tmp-{}", std::process::id()));
    fs::create_dir_all(&d).map_err(|e| format!("{}: {e}", d.display()))?;
    let disk = disk_payload();
    let unpack = |n: &&str| -> Result<(), String> {
        let bytes = PAYLOAD.iter().find(|(m, _)| m == n).ok_or(tf!("нет {n} в сборке", "{n} is missing from the build", ja: "{n} がビルドに含まれていません", pt: "{n} não está na compilação", zh: "构建中缺少 {n}", es: "falta {n} en la compilación", de: "{n} fehlt im Build", fr: "{n} est absent de la compilation", tr: "Derlemede {n} eksik", tw: "組建中缺少 {n}", uk: "{n} відсутній у збірці"))?.1;
        match disk.as_ref().map(|p| p.join(n)).filter(|p| p.is_file()) {
            Some(src) => {
                log(&tf!("{n}: из {}", "{n}: from {}", ja: "{n}: {} から", pt: "{n}: de {}", zh: "{n}：来自 {}", es: "{n}: desde {}", de: "{n}: aus {}", fr: "{n} : depuis {}", tr: "{n}: buradan {}", tw: "{n}：來自 {}", uk: "{n}: з {}", src.display()));
                fs::copy(src, d.join(n)).map(|_| ())
            }
            None => fs::write(d.join(n), bytes),
        }
        .map_err(|e| tf!("распаковка {n}: {e}", "unpacking {n}: {e}", ja: "{n} を展開中: {e}", pt: "descompactando {n}: {e}", zh: "正在解压 {n}：{e}", es: "desempaquetando {n}: {e}", de: "{n} wird entpackt: {e}", fr: "décompression de {n} : {e}", tr: "çıkarılıyor {n}: {e}", tw: "正在解壓縮 {n}：{e}", uk: "розпакування {n}: {e}"))
    };
    let r = need.iter().try_for_each(unpack).and_then(|_| f(&d));
    let _ = fs::remove_dir_all(&d);
    r
}

pub(crate) fn program_files() -> PathBuf {
    PathBuf::from(winrust_common::launch::program_files_dir())
}

/// L4: the one folder every plugin installs into — the launcher's own `WinRust` folder, where the
/// journal already lives. The old per-plugin folders are moved here by the next install of each.
pub(crate) fn winrust_dir() -> PathBuf {
    winrust_dir_for(&program_files())
}

/// The plugin's old pre-L4 folder (its name and files: layout.rs).
pub(crate) fn legacy_dir(name: &str) -> Option<PathBuf> {
    legacy_dir_for(&program_files(), name)
}

/// The plugin's main exe in its old pre-L4 folder — the installed checks that are more than a file
/// lookup (the explorer's registry snapshot) see both places.
pub(crate) fn legacy_main(name: &str) -> Option<PathBuf> {
    legacy_main_for(&program_files(), name)
}

/// Whether an exe is installed: in the WinRust folder, or in the old pre-L4 folders. The exe names
/// are unique across the suite, so the name pins the plugin everywhere it may live — an install that
/// has not been consolidated yet still reads as installed.
pub(crate) fn has_exe(exe: &str) -> bool {
    winrust_dir().join(exe).is_file() || PLUGINS.iter().any(|p| legacy_dir(p.name).is_some_and(|d| d.join(exe).is_file()))
}

/// Runs a delete again for ~6 s while Windows or an antivirus still holds a file of a process that was just ended (#422).
/// Gone already counts as done.
pub(crate) fn retry(mut f: impl FnMut() -> std::io::Result<()>) -> Result<(), String> {
    let mut r = f();
    for _ in 0..30 {
        match &r {
            Err(e) if e.kind() != std::io::ErrorKind::NotFound && matches!(e.raw_os_error(), Some(5 | 32 | 145)) => {}
            _ => break,
        }
        thread::sleep(std::time::Duration::from_millis(200));
        r = f();
    }
    match r {
        Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(e.to_string()),
        _ => Ok(()),
    }
}

// shortcut: Windows makes at most one restore point per 24 h and it needs System Protection on; failures are ignored.
pub(crate) fn checkpoint() -> Result<(), String> {
    // a stuck System Restore must not hold the whole install (#331); powershell is left to finish on its own
    let (tx, rx) = std::sync::mpsc::channel();
    std::thread::spawn(move || tx.send(run("powershell", &["-NoProfile", "-Command", "Checkpoint-Computer -Description 'Plugin Launcher' -RestorePointType MODIFY_SETTINGS"])));
    rx.recv_timeout(std::time::Duration::from_secs(120)).unwrap_or_else(|_| Err("Checkpoint-Computer: > 120 s".into()))
}

// Shared by the window and the command line, so both do exactly the same thing.
pub(crate) fn install_plugin(i: usize) -> Result<String, String> {
    let p = &PLUGINS[i];
    if p.name == "topbar" {
        trial::trial_finish_if_active("install"); // a running trial's temporary bar must not fight the real one
    }
    let (inst, uninst) = p.actions.ok_or(t!("установка недоступна", "installation is not available", ja: "インストールは利用できません", pt: "a instalação não está disponível", zh: "安装不可用", es: "la instalación no está disponible", de: "Installation nicht verfügbar", fr: "l’installation n’est pas disponible", tr: "yükleme maalesef mevcut değil", tw: "安裝功能無法使用", uk: "установлення недоступне"))?;
    init().inspect_err(|e| log(&tf!("{}: ОШИБКА {e}", "{}: ERROR {e}", ja: "{}: エラー {e}", pt: "{}: ERRO {e}", zh: "{}：错误 {e}", de: "{}: FEHLER {e}", fr: "{} : ERREUR {e}", tr: "{}: HATA {e}", tw: "{}：錯誤 {e}", uk: "{}: ПОМИЛКА {e}", p.name)))?; // before anything is written: no user, no install
    let was = (p.installed)(); // already installed = an update: a failure must not remove the working copy
    WARN.lock().unwrap().clear();
    // one per run is enough: Windows keeps at most one a day, and each try starts PowerShell
    static POINT: AtomicBool = AtomicBool::new(false);
    if !POINT.swap(true, Relaxed) {
        soft(t!("точка восстановления не создана", "restore point was not created", ja: "復元ポイントを作成できませんでした", pt: "o ponto de restauração não foi criado", zh: "未创建还原点", es: "no se creó el punto de restauración", de: "Wiederherstellungspunkt wurde nicht erstellt", fr: "le point de restauration n’a pas été créé", tr: "geri yükleme noktası oluşturulmadı", tw: "未建立還原點", uk: "точку відновлення не створено"), checkpoint());
    }
    if let Err(e) = inst() {
        log(&tf!("{}: ОШИБКА {e}", "{}: ERROR {e}", ja: "{}: エラー {e}", pt: "{}: ERRO {e}", zh: "{}：错误 {e}", de: "{}: FEHLER {e}", fr: "{} : ERREUR {e}", tr: "{}: HATA {e}", tw: "{}：錯誤 {e}", uk: "{}: ПОМИЛКА {e}", p.name));
        if was {
            return Err(e);
        }
        let rollback = match uninst() {
            Ok(()) => match force_removal(i) {
                Ok(()) => t!("автоматический откат завершён", "automatic rollback completed", ja: "自動ロールバックが完了しました", pt: "reversão automática concluída", zh: "自动回滚已完成", es: "reversión automática completada", de: "automatisches Zurücksetzen abgeschlossen", fr: "la restauration automatique est terminée", tr: "otomatik geri yüklersin diye halletik", tw: "自動復原已完成", uk: "автоматичний відкат завершено").to_string(),
                Err(g) => tf!("ошибка автоматического отката: {g}", "automatic rollback failed: {g}", ja: "自動ロールバックに失敗しました: {g}", pt: "a reversão automática falhou: {g}", zh: "自动回滚失败：{g}", es: "falló la reversión automática: {g}", de: "automatisches Zurücksetzen fehlgeschlagen: {g}", fr: "échec de la restauration automatique : {g}", tr: "otomatik yüklersin diye yapacaktık hata aldık: {g}", tw: "自動復原失敗：{g}", uk: "помилка автоматичного відкату: {g}"),
            },
            Err(u) => tf!("ошибка автоматического отката: {u}", "automatic rollback failed: {u}", ja: "自動ロールバックに失敗しました: {u}", pt: "a reversão automática falhou: {u}", zh: "自动回滚失败：{u}", es: "falló la reversión automática: {u}", de: "automatisches Zurücksetzen fehlgeschlagen: {u}", fr: "échec de la restauration automatique : {u}", tr: "otomatik yüklersin diye yapacaktık hata aldık: {u}", tw: "自動復原失敗：{u}", uk: "помилка автоматичного відкату: {u}"),
        };
        log(&format!("{}: {rollback}", p.name));
        return Err(format!("{e} ({rollback})"));
    }
    updater_sync(); // first install: the WinRust-update task appears (a failure is a warning)
    consolidate(i); // L4: the fresh install re-registered from the WinRust folder — the old copies go
    let w = WARN.lock().unwrap().clone();
    log(&format!("{}: {} {}", p.name, if was { t!("обновлён", "updated", ja: "更新済み", pt: "atualizado", zh: "已更新", es: "actualizado", de: "aktualisiert", fr: "mis à jour", tr: "güncellendi", tw: "已更新", uk: "оновлено") } else { t!("установлен", "installed", ja: "インストール済み", pt: "instalado", zh: "已安装", es: "instalado", de: "installiert", fr: "installé", tr: "yüklendi", tw: "已安裝", uk: "установлено") }, w.join(" | ")));
    let note = if w.is_empty() { String::new() } else { tf!(" Предупреждений: {} (см. %ProgramData%\\plugin-launcher\\install.log).", " Warnings: {} (see %ProgramData%\\plugin-launcher\\install.log).", ja: " 警告: {} 件 (%ProgramData%\\plugin-launcher\\install.log を参照)。", pt: " Avisos: {} (veja %ProgramData%\\plugin-launcher\\install.log).", zh: " 警告：{}（见 %ProgramData%\\plugin-launcher\\install.log）。", es: " Advertencias: {} (consulta %ProgramData%\\plugin-launcher\\install.log).", de: " Warnungen: {} (siehe %ProgramData%\\plugin-launcher\\install.log).", fr: " Avertissements : {} (voir %ProgramData%\\plugin-launcher\\install.log).", tr: " Uyarılar: {} (bkz. %ProgramData%\\plugin-launcher\\install.log).", tw: " 警告：{}（請參閱 %ProgramData%\\plugin-launcher\\install.log）。", uk: " Попереджень: {} (див. %ProgramData%\\plugin-launcher\\install.log).", w.len()) };
    Ok(format!("{} {}.{note}", p.name, if was { t!("обновлён", "updated", ja: "更新済み", pt: "atualizado", zh: "已更新", es: "actualizado", de: "aktualisiert", fr: "mis à jour", tr: "güncellendi", tw: "已更新", uk: "оновлено") } else { t!("установлен", "installed", ja: "インストール済み", pt: "instalado", zh: "已安装", es: "instalado", de: "installiert", fr: "installé", tr: "yüklendi", tw: "已安裝", uk: "установлено") }))
}

pub(crate) fn uninstall_plugin(i: usize) -> Result<String, String> {
    let p = &PLUGINS[i];
    if p.name == "topbar" {
        trial::trial_finish_if_active("uninstall");
    }
    let (_, uninst) = p.actions.ok_or(t!("удаление недоступно", "uninstall is not available", ja: "アンインストールは利用できません", pt: "a desinstalação não está disponível", zh: "卸载不可用", es: "la desinstalación no está disponible", de: "Deinstallation nicht verfügbar", fr: "la désinstallation n’est pas disponible", tr: "gerikaldırma'n mümkün değil", tw: "解除安裝功能無法使用", uk: "видалення недоступне"))?;
    WARN.lock().unwrap().clear();
    init_soft();
    uninst().inspect_err(|e| log(&tf!("{}: ОШИБКА удаления {e}", "{}: uninstall ERROR {e}", ja: "{}: アンインストール エラー {e}", pt: "{}: ERRO ao desinstalar {e}", zh: "{}：卸载错误 {e}", es: "{}: ERROR al desinstalar {e}", de: "{}: FEHLER bei der Deinstallation {e}", fr: "{} : ERREUR de désinstallation {e}", tr: "{}: kaldırma HATASI {e}", tw: "{}：解除安裝錯誤 {e}", uk: "{}: ПОМИЛКА видалення {e}", p.name)))?;
    // an uninstall function can swallow a locked file (its folder stays for a retry) — never call that "removed";
    // when files remain, the holders are named and closed and the removal runs once more (force_removal)
    force_removal(i).inspect_err(|e| log(&tf!("{}: ОШИБКА удаления {e}", "{}: uninstall ERROR {e}", ja: "{}: アンインストール エラー {e}", pt: "{}: ERRO ao desinstalar {e}", zh: "{}：卸载错误 {e}", es: "{}: ERROR al desinstalar {e}", de: "{}: FEHLER bei der Deinstallation {e}", fr: "{} : ERREUR de désinstallation {e}", tr: "{}: kaldırma HATASI {e}", tw: "{}：解除安裝錯誤 {e}", uk: "{}: ПОМИЛКА видалення {e}", p.name)))?;
    updater_sync();
    let w = WARN.lock().unwrap().clone();
    log(&format!("{}: {} {}", p.name, t!("удалён", "removed", ja: "削除済み", pt: "removido", zh: "已移除", es: "quitado", de: "entfernt", fr: "supprimé", tr: "kaldırıldı", tw: "已移除", uk: "видалено"), w.join(" | ")));
    let note = if w.is_empty() { String::new() } else { tf!(" Предупреждений: {} (см. %ProgramData%\\plugin-launcher\\install.log).", " Warnings: {} (see %ProgramData%\\plugin-launcher\\install.log).", ja: " 警告: {} 件 (%ProgramData%\\plugin-launcher\\install.log を参照)。", pt: " Avisos: {} (veja %ProgramData%\\plugin-launcher\\install.log).", zh: " 警告：{}（见 %ProgramData%\\plugin-launcher\\install.log）。", es: " Advertencias: {} (consulta %ProgramData%\\plugin-launcher\\install.log).", de: " Warnungen: {} (siehe %ProgramData%\\plugin-launcher\\install.log).", fr: " Avertissements : {} (voir %ProgramData%\\plugin-launcher\\install.log).", tr: " Uyarılar: {} (bkz. %ProgramData%\\plugin-launcher\\install.log).", tw: " 警告：{}（請參閱 %ProgramData%\\plugin-launcher\\install.log）。", uk: " Попереджень: {} (див. %ProgramData%\\plugin-launcher\\install.log).", w.len()) };
    Ok(tf!("{} удалён.{note}", "{} removed.{note}", ja: "{} を削除しました。{note}", pt: "{} removido.{note}", zh: "{} 已移除。{note}", es: "{} quitado.{note}", de: "{} entfernt.{note}", fr: "{} supprimé.{note}", tr: "{} kaldırıldı.{note}", tw: "{} 已移除。{note}", uk: "{} видалено.{note}", p.name))
}

/// Everything the plugin owns in Program Files: its exes in the WinRust folder plus whatever its old
/// pre-L4 folder still holds. The holder scan, the honesty gate and the leftovers check look at this.
pub(crate) fn plugin_files(name: &str) -> Vec<PathBuf> {
    let mut v = plugin_files_for(&program_files(), name);
    v.extend(legacy_files_for(&program_files(), name));
    v
}

/// The plugin's files that are on the disk right now.
pub(crate) fn live_files(name: &str) -> Vec<PathBuf> {
    plugin_files(name).into_iter().filter(|f| f.is_file()).collect()
}

/// The running processes started from one of `files` — the L4 holder scan. Every suite exe shares
/// the one WinRust folder now, so a folder scan would name the whole suite; a holder of a plugin is
/// a process started from one of that plugin's own files. What cannot be opened (SYSTEM, another
/// user's session) is skipped — the honesty gate still says what stayed.
pub(crate) fn holders_of_files(files: &[PathBuf]) -> Vec<Holder> {
    let want: Vec<String> = files.iter().map(|f| f.to_string_lossy().into_owned()).collect();
    winrust_common::proc::list().into_iter().filter_map(|(pid, name)| {
        winrust_common::proc::exe_path(pid).filter(|p| want.iter().any(|f| runs_as(p, f))).map(|_| Holder { pid, name })
    }).collect()
}

/// The running processes that run from `dir` (a folder only one component owns: a trial's payload
/// folder) — the per-file scan above is the one the shared WinRust folder needs.
pub(crate) fn holders_of(dir: &Path) -> Vec<Holder> {
    winrust_common::proc::list().into_iter().filter_map(|(pid, name)| {
        winrust_common::proc::exe_path(pid).filter(|p| runs_from(p, &dir.to_string_lossy())).map(|_| Holder { pid, name })
    }).collect()
}

/// Ends the killable holders. Nothing is returned: the plugin's own check decides what actually freed.
pub(crate) fn force_close(h: &[Holder]) {
    let me = std::process::id();
    let ours: Vec<&Holder> = h.iter().filter(|x| killable(x, me)).collect();
    for x in &ours {
        winrust_common::proc::kill(x.pid);
    }
    if !ours.is_empty() {
        thread::sleep(std::time::Duration::from_millis(500)); // TerminateProcess returns before the handles close
    }
}

/// L3: the removal ran and said done, the plugin's own check still says installed — its files are
/// held. Name the holders of the plugin's own files (its exes in the WinRust folder and whatever its
/// old pre-L4 folder still holds), close the ones that are ours to close (they run the plugin's own
/// files; the system set and the uninstaller itself are never ended), ask the removal to run once
/// more — the uninstalls are repeatable by design, the gate's own remedy is "close it and remove
/// again" — and let the honesty gate decide. Whoever still holds the files afterwards is named in
/// the error.
pub(crate) fn force_removal(i: usize) -> Result<(), String> {
    let p = &PLUGINS[i];
    if !(p.installed)() {
        return Ok(()); // the removal succeeded: nothing to force
    }
    let first = confirm_gone(false).unwrap_err();
    let files = live_files(p.name);
    let holders = holders_of_files(&files);
    if !holders.iter().any(|x| killable(x, std::process::id())) {
        return Err(first); // an antivirus or a service: nothing ours to end, the plain gate text stands
    }
    log(&tf!("{}: файлы заняты {}", "{}: files are held by {}", ja: "{}: ファイルは {} が使用中です", pt: "{}: arquivos em uso por {}", zh: "{}：文件被 {} 占用", es: "{}: archivos en uso por {}", de: "{}: Dateien werden verwendet von {}", fr: "{} : fichiers utilisés par : {}", tr: "{}: dosyaları kullananlar {}", tw: "{}：檔案被 {} 占用", uk: "{}: файли утримують {}", p.name, holder_line(&holders)));
    force_close(&holders);
    let Some((_, uninst)) = p.actions else { return Err(first) };
    uninst()?;
    legacy_drop(p.name); // the removal re-registered everything from the WinRust folder; the old copies go too
    confirm_gone(!(p.installed)()).map_err(|again| still_held(again, &holders_of_files(&live_files(p.name))))
}

/// L4: the plugin's old pre-L4 folder. A fresh install registers everything from the WinRust folder,
/// so the old copies are redundant; an uninstall's removal completes there the same way. Ends what
/// still runs from the old files (ours to end, never the system set, never this process) and deletes
/// our files; the folder goes only when empty — something in it that is not ours stays.
pub(crate) fn legacy_drop(name: &str) {
    let Some(dir) = legacy_dir(name) else { return };
    let files: Vec<PathBuf> = legacy_files_for(&program_files(), name).into_iter().filter(|f| f.is_file()).collect();
    if !files.is_empty() {
        force_close(&holders_of_files(&files));
        for f in &files {
            soft(&f.display().to_string(), retry(|| fs::remove_file(f)));
        }
    }
    let _ = fs::remove_dir(&dir); // only when empty: the launcher and the journal live in WinRust, other plugins may still be installed
}

/// L4, after every install: the plugin just installed is registered from the WinRust folder now, so
/// its old folder goes; the old folders of not-installed plugins are leftovers and go too. Plugins
/// still running from their old folder stay there for now — their registered paths (tasks, IFEO,
/// shortcuts) still point at it, and moving the files would break them; their next install or update
/// moves them.
pub(crate) fn consolidate(installed_now: usize) {
    for (j, p) in PLUGINS.iter().enumerate() {
        let Some(d) = legacy_dir(p.name) else { continue };
        if d.is_dir() && (j == installed_now || !(p.installed)()) {
            legacy_drop(p.name);
            log(&tf!("{}: старая папка убрана: {}", "{}: the old folder was removed: {}", ja: "{}: 古いフォルダーを削除しました: {}", pt: "{}: a pasta antiga foi removida: {}", zh: "{}：已移除旧文件夹：{}", es: "{}: se quitó la carpeta antigua: {}", de: "{}: der alte Ordner wurde entfernt: {}", fr: "{} : l’ancien dossier a été supprimé : {}", tr: "{}: eski klasör kaldırıldı: {}", tw: "{}：已移除舊資料夾：{}", uk: "{}: стару папку видалено: {}", p.name, d.display()));
        }
    }
}

/// Something of the plugin is still there although its main exe is gone (an antivirus took it): it must stay removable.
pub(crate) fn leftovers(name: &str) -> bool {
    // its uninstall replays the journal; a folder alone proves nothing
    if name == "rust-search" {
        return program_files().join(r"WinRust\journal\rust-search.txt").is_file();
    }
    plugin_files(name).iter().any(|f| f.is_file())
}

pub(crate) fn rollback() -> Result<String, String> {
    trial::trial_finish_if_active("rollback"); // the removal removes topbar, so the trial's bar goes the same way
    WARN.lock().unwrap().clear();
    init_soft();
    // reverse install order: rust-explorer (which switched Explorer off) goes before topbar, else the session is left with no panel and no shell
    let errs: Vec<String> = PLUGINS.iter().enumerate().rev().filter(|&(_, p)| (p.installed)() || leftovers(p.name)).filter_map(|(i, p)| {
        let a = p.actions?;
        match a.1() {
            Ok(()) => force_removal(i).err().map(|e| format!("{}: {e}", p.name)),
            Err(e) => Some(format!("{}: {e}", p.name)),
        }
    }).collect();
    updater_sync(); // nothing left: the update task and the installer copy go too
    let warnings = WARN.lock().unwrap().join(" | ");
    let note = if warnings.is_empty() { "" } else {
        log(&format!("rollback: {warnings}"));
        t!(" Есть предупреждения (см. %ProgramData%\\plugin-launcher\\install.log).", " See warnings in %ProgramData%\\plugin-launcher\\install.log.", ja: " 警告は %ProgramData%\\plugin-launcher\\install.log を参照してください。", pt: " Veja os avisos em %ProgramData%\\plugin-launcher\\install.log.", zh: " 警告请见 %ProgramData%\\plugin-launcher\\install.log。", es: " Consulta las advertencias en %ProgramData%\\plugin-launcher\\install.log.", de: " Warnungen siehe %ProgramData%\\plugin-launcher\\install.log.", fr: " Voir les avertissements dans %ProgramData%\\plugin-launcher\\install.log.", tr: " %ProgramData%\\plugin-launcher\\install.log dosyasındaki uyarıları inceleyin.", tw: " 請參閱 %ProgramData%\\plugin-launcher\\install.log 中的警告。", uk: " Див. попередження у %ProgramData%\\plugin-launcher\\install.log.")
    };
    if errs.is_empty() {
        Ok(tf!("Все плагины удалены.{note}", "All plugins removed.{note}", ja: "すべてのプラグインを削除しました。{note}", pt: "Todos os plugins foram removidos.{note}", zh: "所有插件已移除。{note}", es: "Se quitaron todos los plugins.{note}", de: "Alle Plugins entfernt.{note}", fr: "Tous les composants ont été supprimés.{note}", tr: "Bütün pluginler yok edildi 💥.{note}", tw: "所有外掛程式已移除。{note}", uk: "Усі плагіни видалено.{note}"))
    } else {
        Err(format!("{}{note}", errs.join("; ")))
    }
}
