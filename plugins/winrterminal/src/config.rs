//! config.rs — WinRTerminal's settings: profiles (Command Prompt, PowerShell, the user's own),
//! font family/size, opacity, scrollback. A plain `%APPDATA%\winrterminal\config.txt`, one
//! `key = value` per line, editable by hand. Pure std: the host replica compiles this file too
//! (`scripts/verify_replica_r23.sh`).

pub const DEFAULT_FONT: &str = "Consolas";
pub const DEFAULT_FONT_PX: u32 = 18;
pub const DEFAULT_OPACITY: u8 = 255; // fully opaque until the user turns the transparency down

/// A launchable profile. `cmd` is a full command line (program + arguments), so a profile can be
/// a .bat that activates a Python env or sets up a C/C++ build, as well as a bare shell.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Profile {
    pub name: String,
    pub cmd: String,
}

pub struct Config {
    pub profiles: Vec<Profile>,
    pub default_profile: usize,
    pub font_family: String,
    pub font_px: u32,
    pub opacity: u8, // 255 = opaque, lower = more transparent
    pub scrollback: usize,
}

impl Default for Config {
    fn default() -> Self {
        Config {
            profiles: vec![
                Profile { name: "Command Prompt".into(), cmd: "cmd.exe".into() },
                Profile { name: "PowerShell".into(), cmd: "powershell.exe".into() },
            ],
            default_profile: 0,
            font_family: DEFAULT_FONT.into(),
            font_px: DEFAULT_FONT_PX,
            opacity: DEFAULT_OPACITY,
            scrollback: 2000,
        }
    }
}

impl Config {
    /// Parses the file's text. Unknown keys, bad numbers and an empty/garbage file fall back to
    /// the default for that piece, never to a broken terminal.
    pub fn parse(text: &str) -> Config {
        let mut c = Config::default();
        let mut custom: Vec<Profile> = Vec::new();
        for line in text.lines() {
            let line = line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let Some((key, value)) = line.split_once('=') else { continue };
            let key = key.trim();
            let value = value.trim();
            // `profile <name> = <command line>`: the name may contain spaces, so the whole key
            // carries it ("profile Python env = C:\\env\\activate.bat").
            if let Some(name) = key.strip_prefix("profile").map(str::trim).filter(|s| !s.is_empty()) {
                if !value.is_empty() {
                    custom.push(Profile { name: name.into(), cmd: value.into() });
                }
                continue;
            }
            match key {
                "default" => {
                    if let Ok(n) = value.parse::<usize>() {
                        c.default_profile = n;
                    }
                }
                "font" => {
                    if !value.is_empty() {
                        c.font_family = value.into();
                    }
                }
                "fontpx" => {
                    if let Ok(n) = value.parse::<u32>() {
                        c.font_px = n.clamp(8, 72);
                    }
                }
                "opacity" => {
                    if let Ok(n) = value.parse::<u8>() {
                        c.opacity = n.max(60); // never fully invisible
                    }
                }
                "scrollback" => {
                    if let Ok(n) = value.parse::<usize>() {
                        c.scrollback = n.clamp(100, 100_000);
                    }
                }
                _ => {}
            }
        }
        if !custom.is_empty() {
            c.profiles = custom;
        }
        if c.default_profile >= c.profiles.len() {
            c.default_profile = 0;
        }
        c
    }

    /// The text written back after the user tweaks something from the menus.
    pub fn serialize(&self) -> String {
        let mut out = String::from("# WinRTerminal settings. Lines: profile <name> = <command line>,\n");
        out.push_str("# default = <index into the profiles above>, font = <family>, fontpx = <height>,\n# opacity = 255..60 (255 opaque), scrollback = <lines>.\n");
        for (i, p) in self.profiles.iter().enumerate() {
            let _ = i;
            out.push_str(&format!("profile {} = {}\n", p.name, p.cmd));
        }
        out.push_str(&format!("default = {}\n", self.default_profile));
        out.push_str(&format!("font = {}\n", self.font_family));
        out.push_str(&format!("fontpx = {}\n", self.font_px));
        out.push_str(&format!("opacity = {}\n", self.opacity));
        out.push_str(&format!("scrollback = {}\n", self.scrollback));
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_are_two_shells() {
        let c = Config::default();
        assert_eq!(c.profiles.len(), 2);
        assert_eq!(c.profiles[0].cmd, "cmd.exe");
        assert_eq!(c.profiles[1].cmd, "powershell.exe");
        assert_eq!(c.default_profile, 0);
        assert_eq!(c.opacity, 255);
    }

    #[test]
    fn custom_profiles_replace_the_defaults() {
        let c = Config::parse("profile Python env = C:\\env\\activate.bat\r\ndefault = 1\r\n");
        assert_eq!(c.profiles.len(), 1);
        assert_eq!(c.profiles[0].name, "Python env");
        assert_eq!(c.profiles[0].cmd, "C:\\env\\activate.bat");
        assert_eq!(c.default_profile, 0); // 1 is out of range now, clamped to 0
    }

    #[test]
    fn font_and_opacity_and_scrollback_clamp() {
        let c = Config::parse("font = Cascadia Code\nfontpx = 999\nopacity = 5\nscrollback = 999999\n");
        assert_eq!(c.font_family, "Cascadia Code");
        assert_eq!(c.font_px, 72);
        assert_eq!(c.opacity, 60);
        assert_eq!(c.scrollback, 100_000);
    }

    #[test]
    fn garbage_falls_back_to_defaults() {
        let c = Config::parse("this is not a config at all\n\n# comment\nprofile broken\n");
        assert_eq!(c.profiles.len(), 2);
        assert_eq!(c.font_family, DEFAULT_FONT);
    }

    #[test]
    fn empty_text_is_the_default_config() {
        let c = Config::parse("");
        assert_eq!(c.profiles.len(), 2);
    }

    #[test]
    fn round_trip_keeps_everything() {
        let mut c = Config::default();
        c.profiles.push(Profile { name: "C/C++ build".into(), cmd: "C:\\tools\\msenv.bat".into() });
        c.default_profile = 2;
        c.font_family = "Cascadia Mono".into();
        c.font_px = 20;
        c.opacity = 200;
        c.scrollback = 5000;
        let c2 = Config::parse(&c.serialize());
        assert_eq!(c2.profiles.len(), 3);
        assert_eq!(c2.profiles[2].name, "C/C++ build");
        assert_eq!(c2.default_profile, 2);
        assert_eq!(c2.font_family, "Cascadia Mono");
        assert_eq!(c2.font_px, 20);
        assert_eq!(c2.opacity, 200);
        assert_eq!(c2.scrollback, 5000);
    }
}
