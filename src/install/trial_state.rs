//! R17: the trial's numbers and its state file, decided here so the window, the command line and the
//! trial process all agree. This half is pure (the tests pin it); the Windows side lives in trial.rs.
//! The state file (`%ProgramData%\plugin-launcher\trial.state`) is the trial's memory: what was
//! started, for how long, and which process owns the removal. A closed installer, a crash, a reboot
//! and a shutdown all end in the same recovery: the removal step runs once and the machine is as it
//! was before, instead of a half-alive bar from a folder nobody remembers.
use winrust_common::{t, tf};

/// The trial is clicked between ten minutes and six hours; fifteen by default.
pub(crate) const MIN_MINUTES: u64 = 10;
pub(crate) const MAX_MINUTES: u64 = 360;
pub(crate) const DEFAULT_MINUTES: u64 = 15;

/// What the duration chip cycles through when it is clicked.
pub(crate) const PRESETS: [u64; 7] = [10, 15, 30, 60, 120, 240, 360];

/// "15" from `try 15`: 10..=360 minutes, 15 by default.
pub(crate) fn range_minutes(arg: Option<&str>) -> Option<u64> {
    match arg {
        None => Some(DEFAULT_MINUTES),
        Some(a) => a.parse().ok().filter(|m| (MIN_MINUTES..=MAX_MINUTES).contains(m)),
    }
}

/// The next duration when the chip is clicked again, wrapping back to ten minutes. Values between
/// presets (a `try 45`) round up to the next preset going forward.
pub(crate) fn next_preset(m: u64) -> u64 {
    let i = PRESETS.iter().position(|&p| p >= m).map(|i| (i + 1) % PRESETS.len());
    PRESETS[i.unwrap_or(0)]
}

/// "15 minutes" / "1 hour" for the chip — one honest phrase per preset, so every language keeps its
/// real plurals instead of a template guessing them. A value between presets (`try 45`) falls back
/// to the invariant short form ("45 min") that has no plural to get wrong.
pub(crate) fn duration_label(m: u64) -> String {
    match m {
        10 => t!("10 минут", "10 minutes", ja: "10分", ko: "10분", pt: "10 minutos", zh: "10 分钟", es: "10 minutos", de: "10 Minuten", fr: "10 minutes", tr: "10 dakika", tw: "10 分鐘", uk: "10 хвилин").into(),
        15 => t!("15 минут", "15 minutes", ja: "15分", ko: "15분", pt: "15 minutos", zh: "15 分钟", es: "15 minutos", de: "15 Minuten", fr: "15 minutes", tr: "15 dakika", tw: "15 分鐘", uk: "15 хвилин").into(),
        30 => t!("30 минут", "30 minutes", ja: "30分", ko: "30분", pt: "30 minutos", zh: "30 分钟", es: "30 minutos", de: "30 Minuten", fr: "30 minutes", tr: "30 dakika", tw: "30 分鐘", uk: "30 хвилин").into(),
        60 => t!("1 час", "1 hour", ja: "1時間", ko: "1시간", pt: "1 hora", zh: "1 小时", es: "1 hora", de: "1 Stunde", fr: "1 heure", tr: "1 saat", tw: "1 小時", uk: "1 година").into(),
        120 => t!("2 часа", "2 hours", ja: "2時間", ko: "2시간", pt: "2 horas", zh: "2 小时", es: "2 horas", de: "2 Stunden", fr: "2 heures", tr: "2 saat", tw: "2 小時", uk: "2 години").into(),
        240 => t!("4 часа", "4 hours", ja: "4時間", ko: "4시간", pt: "4 horas", zh: "4 小时", es: "4 horas", de: "4 Stunden", fr: "4 heures", tr: "4 saat", tw: "4 小時", uk: "4 години").into(),
        360 => t!("6 часов", "6 hours", ja: "6時間", ko: "6시간", pt: "6 horas", zh: "6 小时", es: "6 horas", de: "6 Stunden", fr: "6 heures", tr: "6 saat", tw: "6 小時", uk: "6 годин").into(),
        _ => tf!("{} мин", "{} min", ja: "{} 分", ko: "{}분", pt: "{} min", zh: "{} 分钟", es: "{} min", de: "{} Min.", fr: "{} min", tr: "{} dk", tw: "{} 分鐘", uk: "{} хв", m),
    }
}

/// Where the trial is in its life. `None` is no trial — the file then only carries the chip's chosen
/// duration. `End` is the window's "End trial" click, waiting for the trial process to see it.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(crate) enum Phase {
    None,
    Running,
    End,
}

/// One record of the state file.
#[derive(Clone, Debug, PartialEq)]
pub(crate) struct TrialState {
    pub(crate) phase: Phase,
    pub(crate) minutes: u64,
    pub(crate) started: i64, // unix seconds when the trial began
    pub(crate) pid: u32,     // the trial process that owns the bar and does the removal
    pub(crate) dir: String,  // the payload folder the bar runs from
}

impl TrialState {
    /// Unix second when the trial is over and the removal step may run.
    pub(crate) fn deadline(&self) -> i64 {
        self.started + self.minutes as i64 * 60
    }

    pub(crate) fn serialize(&self) -> String {
        let phase = match self.phase {
            Phase::None => "none",
            Phase::Running => "running",
            Phase::End => "end",
        };
        let mut s = format!("phase {phase}\nminutes {}\n", self.minutes);
        if self.phase != Phase::None {
            s.push_str(&format!("started {}\npid {}\ndir {}\n", self.started, self.pid, self.dir));
        }
        s
    }
}

/// Tolerant reader: unknown or malformed lines are skipped (a stray garbage line must never lose an
/// active trial's record), a missing field stays at its zero value (a running record without a pid
/// can only ever end in recovery, which is the safe direction). Files with nothing recognizable mean
/// "no state at all".
pub(crate) fn parse(s: &str) -> Option<TrialState> {
    let mut st = TrialState { phase: Phase::None, minutes: DEFAULT_MINUTES, started: 0, pid: 0, dir: String::new() };
    let mut seen = false;
    for line in s.lines() {
        let Some((k, v)) = line.split_once(' ') else { continue };
        match k {
            "phase" => {
                st.phase = match v {
                    "running" => Phase::Running,
                    "end" => Phase::End,
                    _ => Phase::None,
                };
                seen = true;
            }
            "minutes" => st.minutes = v.parse().unwrap_or(DEFAULT_MINUTES),
            "started" => st.started = v.parse().unwrap_or(0),
            "pid" => st.pid = v.parse().unwrap_or(0),
            "dir" => {
                st.dir = v.to_string();
                seen = true;
            }
            _ => {}
        }
    }
    seen.then_some(st)
}

/// What the state means right now. The window paints from this, the watcher recovers from it and the
/// trial process ends on it. `now` is unix seconds; `launcher_alive` says whether the recorded trial
/// process still exists (a reboot, a crash or an angry Task Manager make it false).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(crate) enum Verdict {
    Idle,
    Running,
    DeadlineHit,
    EndAsked,
    Interrupted,
}

pub(crate) fn verdict(s: Option<&TrialState>, now: i64, launcher_alive: bool) -> Verdict {
    let Some(s) = s else { return Verdict::Idle };
    match s.phase {
        Phase::None => Verdict::Idle,
        Phase::End => {
            if launcher_alive {
                Verdict::EndAsked
            } else {
                Verdict::Interrupted
            }
        }
        Phase::Running => {
            if !launcher_alive {
                Verdict::Interrupted
            } else if now >= s.deadline() {
                Verdict::DeadlineHit
            } else {
                Verdict::Running
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn running(minutes: u64, started: i64, pid: u32) -> TrialState {
        TrialState { phase: Phase::Running, minutes, started, pid, dir: r"C:\Program Files\plugin-launcher-tmp-1".into() }
    }

    #[test]
    fn cli_range_is_ten_minutes_to_six_hours() {
        assert_eq!(range_minutes(None), Some(15));
        assert_eq!(range_minutes(Some("10")), Some(10));
        assert_eq!(range_minutes(Some("360")), Some(360));
        for bad in ["9", "361", "0", "-1", "abc", "", "15.5"] {
            assert_eq!(range_minutes(Some(bad)), None, "{bad}");
        }
    }

    #[test]
    fn the_chip_cycles_through_every_preset_and_wraps() {
        let mut m = 10;
        for _ in 0..PRESETS.len() {
            m = next_preset(m);
        }
        assert_eq!(m, 10);
        assert_eq!(next_preset(15), 30);
        assert_eq!(next_preset(45), 120); // between presets rounds up
        assert_eq!(next_preset(360), 10);
    }

    #[test]
    fn every_preset_has_its_own_label() {
        let mut seen = std::collections::HashSet::new();
        for p in PRESETS {
            let l = duration_label(p);
            assert!(!l.is_empty(), "{p}");
            seen.insert(l);
        }
        assert_eq!(seen.len(), PRESETS.len());
        assert!(duration_label(45).contains("45"));
    }

    #[test]
    fn state_survives_a_roundtrip() {
        let s = running(90, 1_766_870_400, 4242);
        let back = parse(&s.serialize()).unwrap();
        assert_eq!(back.phase, Phase::Running);
        assert_eq!(back.minutes, 90);
        assert_eq!(back.started, 1_766_870_400);
        assert_eq!(back.pid, 4242);
        assert_eq!(back.dir, s.dir);
        assert_eq!(back.deadline(), 1_766_870_400 + 5400);
    }

    #[test]
    fn the_chips_choice_lives_in_a_stateless_file() {
        let s = TrialState { phase: Phase::None, minutes: 120, started: 0, pid: 0, dir: String::new() };
        let text = s.serialize();
        assert!(!text.contains("pid")); // no trial, no process record
        let back = parse(&text).unwrap();
        assert_eq!(back.phase, Phase::None);
        assert_eq!(back.minutes, 120);
    }

    #[test]
    fn garbage_and_empty_files_mean_no_state() {
        assert_eq!(parse(""), None);
        assert_eq!(parse("phase banana\nminutes q\n").unwrap().phase, Phase::None);
        assert_eq!(parse("what ever\nnoise here\n"), None); // nothing recognizable
        // a stray line without a key must not lose an active record
        let s = running(30, 1_000, 7);
        let noisy = format!("leftover garbage line\n{}", s.serialize());
        let back = parse(&noisy).unwrap();
        assert_eq!(back.phase, Phase::Running);
        assert_eq!(back.pid, 7);
    }

    #[test]
    fn a_running_trial_without_a_pid_is_interrupted_not_running() {
        let s = running(30, 1_000, 7);
        assert_eq!(verdict(Some(&s), 2_000, true), Verdict::Running);
        assert_eq!(verdict(Some(&s), 1_000 + 30 * 60, true), Verdict::DeadlineHit);
        assert_eq!(verdict(Some(&s), 2_000, false), Verdict::Interrupted);
        assert_eq!(verdict(Some(&s), 1_000 + 30 * 60 + 99_999, false), Verdict::Interrupted);
    }

    #[test]
    fn the_end_flag_needs_a_live_owner_to_be_asked() {
        let mut s = running(30, 1_000, 7);
        s.phase = Phase::End;
        assert_eq!(verdict(Some(&s), 1_100, true), Verdict::EndAsked);
        assert_eq!(verdict(Some(&s), 1_100, false), Verdict::Interrupted);
    }

    #[test]
    fn idle_is_no_state_or_a_stateless_record() {
        assert_eq!(verdict(None, 0, false), Verdict::Idle);
        let s = TrialState { phase: Phase::None, minutes: 15, started: 0, pid: 0, dir: String::new() };
        assert_eq!(verdict(Some(&s), 0, false), Verdict::Idle);
        assert_eq!(verdict(Some(&s), 0, true), Verdict::Idle);
    }
}
