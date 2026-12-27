//! Trial: the bar runs for a while from a temporary folder and is then closed and the taskbar put back. Nothing is
//! installed: no tasks, no Run keys, no services, no files left in Program Files.
//! R17: the trial writes its state (`trial_state.rs`) before the bar even starts, so a closed installer, a crash,
//! a reboot or a shutdown all end the same way — the removal step runs once on the next start (the window's watcher,
//! the next `try`, or the next topbar install/uninstall/rollback) and the machine is as it was. While the trial runs,
//! the installer's own button says "End trial"; when the time is up, a tray balloon and a message box ask for one
//! click and the removal happens, instead of a box that blocked the whole trial or a bar that outlived its master.
use std::{
    fs, path::{Path, PathBuf},
    sync::atomic::{AtomicU8, Ordering::Relaxed},
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
use windows_sys::Win32::UI::Shell::{NIF_ICON, NIF_INFO, NIF_TIP, NIM_ADD, NIM_DELETE, NOTIFYICONDATAW, Shell_NotifyIconW};
use crate::*;

/// What the window paints and the watcher recovers from: 0 no trial, 1 a trial is going, 2 a trial
/// whose process is gone and whose removal step has not run yet.
pub(crate) static TRIAL: AtomicU8 = AtomicU8::new(0);

fn title() -> &'static str {
    t!("WinRust: пробный режим", "WinRust trial", ja: "WinRust: 試用", pt: "WinRust: teste", zh: "WinRust 试用", es: "Prueba de WinRust", de: "WinRust-Test", fr: "Essai WinRust", tr: "WinRust deneme sürümü", tw: "WinRust 試用", uk: "WinRust: пробний режим")
}

fn state_path() -> PathBuf {
    program_data().join(r"plugin-launcher\trial.state")
}

fn read_state() -> Option<trial_state::TrialState> {
    fs::read_to_string(state_path()).ok().and_then(|s| trial_state::parse(&s))
}

fn write_state(s: Option<&trial_state::TrialState>) {
    match s {
        Some(s) => {
            let p = state_path();
            if fs::create_dir_all(p.parent().unwrap_or(&p)).is_ok() {
                let _ = fs::write(&p, s.serialize());
            }
        }
        None => {
            let _ = fs::remove_file(state_path());
        }
    }
}

/// The state after everything ended: only the duration chip's choice stays.
fn keep_minutes_only() {
    write_state(Some(&trial_state::TrialState { phase: trial_state::Phase::None, minutes: trial_chosen(), started: 0, pid: 0, dir: String::new() }));
}

fn now_unix() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0)
}

/// "15" from `try 15`: 10..=360 minutes, 15 by default.
pub(crate) fn minutes(arg: Option<&str>) -> Option<u64> {
    trial_state::range_minutes(arg)
}

/// The chip's chosen duration, remembered across runs in the state file.
pub(crate) fn trial_chosen() -> u64 {
    read_state().map(|s| s.minutes).filter(|m| (trial_state::MIN_MINUTES..=trial_state::MAX_MINUTES).contains(m)).unwrap_or(trial_state::DEFAULT_MINUTES)
}

/// One click on the duration chip: the next preset. Only meaningful while no trial runs — the chip is
/// the idle state's control, and an active trial's record must not be overwritten.
pub(crate) fn trial_cycle() {
    trial_refresh();
    if TRIAL.load(Relaxed) == 0 {
        let m = trial_state::next_preset(trial_chosen());
        write_state(Some(&trial_state::TrialState { phase: trial_state::Phase::None, minutes: m, started: 0, pid: 0, dir: String::new() }));
    }
}

fn pid_alive(pid: u32) -> bool {
    pid != 0 && winrust_common::proc::list().iter().any(|&(p, _)| p == pid)
}

/// Re-reads the state file into `TRIAL`; true when the picture changed (the watcher repaints on it).
pub(crate) fn trial_refresh() -> bool {
    let s = read_state();
    let alive = s.as_ref().map(|x| pid_alive(x.pid)).unwrap_or(false);
    let v = trial_state::verdict(s.as_ref(), now_unix(), alive);
    let n = match v {
        trial_state::Verdict::Idle => 0,
        trial_state::Verdict::Interrupted => 2,
        _ => 1,
    };
    TRIAL.swap(n, Relaxed) != n
}

pub(crate) fn trial_active() -> bool {
    TRIAL.load(Relaxed) == 1
}

/// A trial whose process is gone but whose removal step has not run yet — the watcher's trigger.
pub(crate) fn trial_interrupted() -> bool {
    TRIAL.load(Relaxed) == 2
}

/// The window's "End trial": write the end flag the trial process polls, or — when its process is
/// gone — do the removal step right here. Never an error for the user.
pub(crate) fn trial_end_from_window() -> (String, bool) {
    trial_refresh();
    match TRIAL.load(Relaxed) {
        0 => (t!("Сейчас нет пробного режима", "There is no trial running now", ja: "今は試用中ではありません", pt: "Não há teste em execução agora", zh: "当前没有正在运行的试用", es: "Ahora mismo no hay ninguna prueba en marcha", de: "Zurzeit läuft kein Testmodus", fr: "Aucun essai n’est en cours pour l’instant", tr: "Şu anda sürmekte olan bir deneme yok", tw: "現在沒有執行中的試用", uk: "Зараз немає пробного режиму").into(), true),
        2 => match trial_recover() {
            Ok(m) | Err(m) => (m, true),
        },
        _ => {
            if let Some(mut s) = read_state() {
                s.phase = trial_state::Phase::End;
                write_state(Some(&s));
            }
            (t!("Пробный режим заканчивается: панель закроется и панель задач Windows вернётся", "The trial is ending: the bar closes and the Windows taskbar comes back", ja: "試用を終了しています: バーが閉じ、Windows のタスクバーが戻ります", pt: "O teste está terminando: a barra fecha e a barra de tarefas do Windows volta", zh: "试用正在结束：任务栏将关闭，Windows 任务栏会恢复", es: "La prueba está terminando: la barra se cierra y vuelve la barra de tareas de Windows", de: "Der Testmodus wird beendet: Die Leiste schließt sich und die Windows-Taskleiste kehrt zurück", fr: "L’essai se termine : la barre se ferme et la barre des tâches Windows revient", tr: "Deneme bitiyor: çubuk kapanacak ve Windows görev çubuğu geri gelecek", tw: "試用正在結束：工作列將關閉，Windows 工作列會恢復", uk: "Пробний режим завершується: панель закриється, а панель завдань Windows повернеться").into(), true)
        }
    }
}

/// The removal step, run from wherever it is safest at the moment: the watcher on an interrupted
/// trial, the trial process at its end, or a topbar install/uninstall/rollback that must not fight
/// the trial's temporary bar. Kills what runs from the trial folder, puts the Windows taskbar back
/// and removes the folder.
pub(crate) fn trial_recover() -> Result<String, String> {
    let s = read_state().filter(|x| x.phase != trial_state::Phase::None);
    let Some(s) = s else {
        TRIAL.store(0, Relaxed);
        keep_minutes_only();
        return Ok(t!("Сейчас нет пробного режима", "There is no trial running now", ja: "今は試用中ではありません", pt: "Não há teste em execução agora", zh: "当前没有正在运行的试用", es: "Ahora mismo no hay ninguna prueba en marcha", de: "Zurzeit läuft kein Testmodus", fr: "Aucun essai n’est en cours pour l’instant", tr: "Şu anda sürmekte olan bir deneme yok", tw: "現在沒有執行中的試用", uk: "Зараз немає пробного режиму").into());
    };
    log("trial: finishing an interrupted trial");
    let dir = PathBuf::from(&s.dir);
    let r = if dir.is_dir() {
        cleanup(&dir)
    } else {
        keep_minutes_only(); // the folder is already gone: only the state file was left to clean
        Ok(())
    };
    TRIAL.store(0, Relaxed);
    r.map(|()| {
        t!("Прерванный пробный режим убран: панель задач Windows вернулась, ничего не осталось", "The interrupted trial was cleaned up: the Windows taskbar is back and nothing was left behind", ja: "中断された試用を片付けました: Windows のタスクバーが戻り、残り物はありません", pt: "O teste interrompido foi limpo: a barra de tarefas do Windows voltou e nada ficou para trás", zh: "已清理中断的试用：Windows 任务栏已恢复，没有残留任何内容", es: "La prueba interrumpida se ha limpiado: la barra de tareas de Windows ha vuelto y no queda nada", de: "Der unterbrochene Testmodus wurde aufgeräumt: Die Windows-Taskleiste ist zurück und es bleibt nichts zurück", fr: "L’essai interrompu a été nettoyé : la barre des tâches Windows est revenue et rien ne subsiste", tr: "Kesilen deneme temizlendi: Windows görev çubuğu geri geldi ve hiçbir şey kalmadı", tw: "已清理中斷的試用：Windows 工作列已恢復，沒有留下任何內容", uk: "Перерваний пробний режим прибрано: панель завдань Windows повернулася, нічого не залишилось").into()
    })
}

/// Before a real topbar operation (install, uninstall, rollback): a running trial would fight the
/// real install, so it is finished quietly first — the removal step, no questions, everything logged.
/// Installing during the trial is then just the normal install: the same config steps, the real bar.
pub(crate) fn trial_finish_if_active(why: &str) {
    trial_refresh();
    if TRIAL.load(Relaxed) != 0 {
        log(&format!("trial: an active trial is finished early ({why})"));
        let _ = trial_recover();
    }
}

/// Ends whatever runs from the trial folder, puts the taskbar back and removes the folder.
fn cleanup(d: &Path) -> Result<(), String> {
    let _ = run("taskkill", &["/f", "/im", "topbar.exe"]);
    let holders = holders_of(d); // copies started from another folder or under another name (round 16)
    force_close(&holders);
    let bar = d.join("topbar.exe");
    let restore = if bar.is_file() {
        run(&bar.to_string_lossy(), &["--restore"])
    } else {
        // the payload folder lost its exe: unpack a fresh one just for the restore
        with_payload(&["topbar.exe"], |nd| run(&nd.join("topbar.exe").to_string_lossy(), &["--restore"]))
    };
    let r = restore.inspect_err(|e| log(&format!("trial: restore failed: {e}")));
    let _ = fs::remove_dir_all(d);
    keep_minutes_only();
    r
}

pub(crate) fn trial(minutes: u64) -> Result<String, String> {
    trial_refresh();
    if TRIAL.load(Relaxed) == 2 {
        let _ = trial_recover(); // an interrupted trial is finished before a new one starts
    }
    if bar_dir().join("topbar.exe").is_file() || !winrust_common::proc::pids("topbar.exe").is_empty() {
        return Err(t!("topbar уже установлен: пробный режим не нужен", "topbar is already installed: no trial needed", ja: "topbar は既にインストール済みです: 試用は不要です", pt: "o topbar já está instalado: não precisa de teste", zh: "topbar 已安装：无需试用", es: "topbar ya está instalado: no hace falta la prueba", de: "topbar ist bereits installiert: Kein Test nötig", fr: "topbar est déjà installé : aucun essai n’est nécessaire", tr: "topbar zaten yüklü: denemeye gerek yok", tw: "topbar 已安裝：無須試用", uk: "topbar уже встановлено: пробний режим не потрібен").into());
    }
    // the folder of with_payload: under Program Files, so a user process cannot swap the exe while it runs
    with_payload(&["topbar.exe"], |d| {
        let bar = d.join("topbar.exe");
        if !winrust_common::launch::program(&bar.to_string_lossy()) {
            return Err(t!("не удалось запустить topbar", "could not start topbar", ja: "topbar を起動できませんでした", pt: "não foi possível iniciar o topbar", zh: "无法启动 topbar", es: "no se pudo iniciar topbar", de: "topbar konnte nicht gestartet werden", fr: "impossible de démarrer topbar", tr: "topbar başlatılamadı", tw: "無法啟動 topbar", uk: "не вдалося запустити topbar").into());
        }
        write_state(Some(&trial_state::TrialState {
            phase: trial_state::Phase::Running,
            minutes,
            started: now_unix(),
            pid: std::process::id(),
            dir: d.to_string_lossy().into_owned(),
        }));
        log(&format!("trial: {minutes} min, state written"));
        let until = Instant::now() + Duration::from_secs(minutes * 60);
        // the waiting is invisible: no box blocks the trial — the installer's "End trial" button and
        // this poll of the state file are the two ways out besides the clock
        let asked = loop {
            if read_state().map(|s| s.phase == trial_state::Phase::End).unwrap_or(false) {
                break true;
            }
            if winrust_common::proc::pids("topbar.exe").is_empty() {
                break true; // the bar died on its own: put the taskbar back at once
            }
            if Instant::now() >= until {
                break false;
            }
            std::thread::sleep(Duration::from_millis(500));
        };
        if !asked {
            notify_ended(); // the time is up: tray balloon + one OK click for the safe removal
        }
        cleanup(d)?;
        log("trial: ended");
        Ok(t!("Пробный режим закончен, всё как было", "Trial ended, everything is as it was", ja: "試用を終了しました。すべて元どおりです", pt: "Teste encerrado, tudo está como antes", zh: "试用已结束，一切恢复原样", es: "Prueba terminada, todo está como antes", de: "Testmodus beendet, alles ist wieder wie vorher", fr: "L’essai est terminé, tout est revenu à l’état initial", tr: "Deneme bitti; her şey eski hâlinde", tw: "試用已結束，一切已恢復原狀", uk: "Пробний режим завершено, усе як було").into())
    })
}

/// The tray icon with its balloon — the system message — and the box whose single OK performs the
/// removal. The icon lives only while the box is up; nothing is left in the tray.
fn notify_ended() {
    let body = t!(
        "Пробный режим закончился. Нажмите ОК, чтобы вернуть панель задач Windows — ничего не удаляется и не портится.",
        "The trial has ended. Press OK to bring the Windows taskbar back — nothing is removed or broken.",
        ja: "試用が終了しました。OK を押すと Windows のタスクバーが戻ります。削除も破損もありません。",
        pt: "O teste terminou. Pressione OK para trazer a barra de tarefas do Windows de volta — nada é removido ou danificado.",
        zh: "试用已结束。请按“确定”恢复 Windows 任务栏——不会删除或破坏任何内容。",
        es: "La prueba ha terminado. Pulse Aceptar para recuperar la barra de tareas de Windows; no se quita ni se daña nada.",
        de: "Der Testmodus ist beendet. Klicken Sie auf OK, um die Windows-Taskleiste zurückzubringen — nichts wird entfernt oder beschädigt.",
        fr: "L’essai est terminé. Appuyez sur OK pour restaurer la barre des tâches Windows — rien n’est supprimé ni abîmé.",
        tr: "Deneme bitti. Tamam'a basın; Windows görev çubuğu geri gelir — hiçbir şey silinmez veya bozulmaz.",
        tw: "試用已結束。請按「確定」以恢復 Windows 工作列——不會移除或破壞任何內容。",
        uk: "Пробний режим завершився. Натисніть OK, щоб повернути панель завдань Windows — нічого не видаляється і не ламається."
    );
    unsafe {
        let cls = wide("STATIC");
        let hwnd = CreateWindowExW(0, cls.as_ptr(), null(), 0, 0, 0, 0, 0, HWND_MESSAGE, null_mut(), GetModuleHandleW(null()), null());
        if hwnd.is_null() {
            box_ok(body);
            return;
        }
        let mut nid: NOTIFYICONDATAW = std::mem::zeroed();
        nid.cbSize = std::mem::size_of::<NOTIFYICONDATAW>() as u32;
        nid.hWnd = hwnd;
        nid.uID = 1;
        nid.uFlags = NIF_ICON | NIF_TIP | NIF_INFO;
        nid.hIcon = LoadIconW(null_mut(), IDI_APPLICATION);
        put(&mut nid.szTip, title());
        put(&mut nid.szInfo, body);
        put(&mut nid.szInfoTitle, t!("Пробный режим закончился", "The trial has ended", ja: "試用が終了しました", pt: "O teste terminou", zh: "试用已结束", es: "La prueba ha terminado", de: "Der Testmodus ist beendet", fr: "L’essai est terminé", tr: "Deneme süresi bitti", tw: "試用已結束", uk: "Пробний режим завершився"));
        Shell_NotifyIconW(NIM_ADD, &nid);
        box_ok(body);
        nid.uFlags = 0;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        let _ = DestroyWindow(hwnd);
    }
}

fn box_ok(body: &str) {
    unsafe {
        MessageBoxW(null_mut(), wide(body).as_ptr(), wide(title()).as_ptr(), MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
    }
}

/// A Windows fixed-size u16 string field: text, then the nul.
fn put(dst: &mut [u16], s: &str) {
    for (i, c) in s.encode_utf16().take(dst.len() - 1).enumerate() {
        dst[i] = c;
    }
}
