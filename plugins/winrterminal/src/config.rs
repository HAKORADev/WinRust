//! config.rs — WinRTerminal's settings: profiles (Command Prompt, PowerShell, the user's own),
//! font family/size, opacity, scrollback. A plain `%APPDATA%\winrterminal\config.txt`, one
//! `key = value` per line, editable by hand. Pure std: the host replica compiles this file too
//! (`scripts/verify_replica_r23.sh`).

pub const DEFAULT_FONT: &str = "Consolas";
pub const DEFAULT_FONT_PX: u32 = 18;
pub const DEFAULT_OPACITY: u8 = 255; // fully opaque until the user turns the transparency down

/// A color scheme, the Windows Terminal design study (round 24): `bg`/`fg` and the 16 palette
/// slots are 0xRRGGBB. "dark" is the look the terminal shipped with — the values below decode
/// byte-exact from round 23's BGR table, so picking it renders exactly what shipped. The other
/// four carry Windows Terminal's own scheme values (the MIT defaults.json of microsoft/terminal),
/// names kept as their users know them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Theme {
    pub name: &'static str,
    pub bg: u32,
    pub fg: u32,
    pub ansi: [u32; 16],
}

pub const THEMES: [Theme; 5] = [
    Theme {
        name: "dark",
        bg: 0x0C0C0E,
        fg: 0xCCCCCC,
        ansi: [
            0x0C0C0C, 0xC7333E, 0x0EA113, 0x75790C, 0x133ACC, 0x981788, 0x009CC1, 0xCCCCCC,
            0x767676, 0xFF6C4F, 0x0CC616, 0xE2D535, 0x1878E7, 0x9E00B4, 0xD6D829, 0xF2F2F2,
        ],
    },
    Theme {
        name: "campbell",
        bg: 0x0C0C0C,
        fg: 0xCCCCCC,
        ansi: [
            0x0C0C0C, 0xC50F1F, 0x13A10E, 0xC19C00, 0x0037DA, 0x881798, 0x3A96DD, 0xCCCCCC,
            0x767676, 0xE74856, 0x16C60C, 0xF9F1A5, 0x3B78FF, 0xB4009E, 0x61D6D6, 0xF2F2F2,
        ],
    },
    Theme {
        name: "one-half-dark",
        bg: 0x282C34,
        fg: 0xDCDFE4,
        ansi: [
            0x282C34, 0xE06C75, 0x98C379, 0xE5C07B, 0x61AFEF, 0xC678DD, 0x56B6C2, 0xDCDFE4,
            0x5A6374, 0xE06C75, 0x98C379, 0xE5C07B, 0x61AFEF, 0xC678DD, 0x56B6C2, 0xDCDFE4,
        ],
    },
    Theme {
        name: "one-half-light",
        bg: 0xFAFAFA,
        fg: 0x383A42,
        ansi: [
            0x383A42, 0xE45649, 0x50A14F, 0xC18301, 0x0184BC, 0xA626A4, 0x0997B3, 0xFAFAFA,
            0x4F525D, 0xDF6C75, 0x98C379, 0xE4C07A, 0x61AFEF, 0xC577DD, 0x56B5C1, 0xFFFFFF,
        ],
    },
    Theme {
        name: "solarized-dark",
        bg: 0x002B36,
        fg: 0x839496,
        ansi: [
            0x002B36, 0xDC322F, 0x859900, 0xB58900, 0x268BD2, 0xD33682, 0x2AA198, 0xEEE8D5,
            0x073642, 0xCB4B16, 0x586E75, 0x657B83, 0x839496, 0x6C71C4, 0x93A1A1, 0xFDF6E3,
        ],
    },
];

/// The scheme for a config's theme name: an unknown name is "dark", never a broken terminal.
pub fn theme_of(name: &str) -> &'static Theme {
    THEMES.iter().find(|t| t.name.eq_ignore_ascii_case(name.trim())).unwrap_or(&THEMES[0])
}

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
    pub theme: String, // a name from THEMES
}

impl Default for Config {
    fn default() -> Self {
        Config {
            profiles: vec![
                Profile { name: "Command Prompt".into(), cmd: "cmd.exe".into() },
                Profile { name: "PowerShell".into(), cmd: "powershell.exe".into() },
                // wish (round 25): the suite's own bash-like shell, built into wish.exe next to
                // winrterminal.exe — CreateProcess finds it through the emulator's own folder.
                Profile { name: "wish".into(), cmd: "wish.exe".into() },
            ],
            default_profile: 0,
            font_family: DEFAULT_FONT.into(),
            font_px: DEFAULT_FONT_PX,
            opacity: DEFAULT_OPACITY,
            scrollback: 2000,
            theme: THEMES[0].name.into(),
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
                "theme" => {
                    // theme_of canonicalizes the name and falls back to "dark" for a typo, so the
                    // file self-heals on the next serialize
                    c.theme = theme_of(value).name.into();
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
        out.push_str("# default = <index into the profiles above>, font = <family>, fontpx = <height>,\n# opacity = 255..60 (255 opaque), scrollback = <lines>, theme = one of:\n# dark, campbell, one-half-dark, one-half-light, solarized-dark.\n");
        for (i, p) in self.profiles.iter().enumerate() {
            let _ = i;
            out.push_str(&format!("profile {} = {}\n", p.name, p.cmd));
        }
        out.push_str(&format!("default = {}\n", self.default_profile));
        out.push_str(&format!("font = {}\n", self.font_family));
        out.push_str(&format!("fontpx = {}\n", self.font_px));
        out.push_str(&format!("opacity = {}\n", self.opacity));
        out.push_str(&format!("scrollback = {}\n", self.scrollback));
        out.push_str(&format!("theme = {}\n", self.theme));
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_are_three_shells() {
        let c = Config::default();
        assert_eq!(c.profiles.len(), 3);
        assert_eq!(c.profiles[0].cmd, "cmd.exe");
        assert_eq!(c.profiles[1].cmd, "powershell.exe");
        // wish rides in the emulator's own folder: CreateProcessW with a bare command line looks
        // there first, so the profile needs no absolute path
        assert_eq!(c.profiles[2].name, "wish");
        assert_eq!(c.profiles[2].cmd, "wish.exe");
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
        assert_eq!(c.profiles.len(), 3);
        assert_eq!(c.font_family, DEFAULT_FONT);
    }

    #[test]
    fn empty_text_is_the_default_config() {
        let c = Config::parse("");
        assert_eq!(c.profiles.len(), 3);
    }

    #[test]
    fn round_trip_keeps_everything() {
        let mut c = Config::default();
        c.profiles.push(Profile { name: "C/C++ build".into(), cmd: "C:\\tools\\msenv.bat".into() });
        c.default_profile = 3;
        c.font_family = "Cascadia Mono".into();
        c.font_px = 20;
        c.opacity = 200;
        c.scrollback = 5000;
        c.theme = "one-half-dark".into();
        let c2 = Config::parse(&c.serialize());
        assert_eq!(c2.profiles.len(), 4);
        assert_eq!(c2.profiles[3].name, "C/C++ build");
        assert_eq!(c2.profiles[2].name, "wish"); // the default wish profile survives the round trip
        assert_eq!(c2.default_profile, 3);
        assert_eq!(c2.font_family, "Cascadia Mono");
        assert_eq!(c2.font_px, 20);
        assert_eq!(c2.opacity, 200);
        assert_eq!(c2.scrollback, 5000);
        assert_eq!(c2.theme, "one-half-dark");
    }

    #[test]
    fn themes_resolve_and_fall_back() {
        assert_eq!(theme_of("dark").name, "dark");
        assert_eq!(theme_of("Campbell").name, "campbell"); // case-insensitive, canonicalized
        assert_eq!(theme_of("solarized-dark").bg, 0x002B36);
        assert_eq!(theme_of("no such scheme").name, "dark");
        assert_eq!(theme_of("").name, "dark");
        // every theme is a full palette: 16 slots, all opaque colors
        assert!(THEMES.iter().all(|t| t.ansi.len() == 16));
        assert!(THEMES.iter().all(|t| t.name == theme_of(t.name).name));
    }

    #[test]
    fn an_unknown_theme_key_self_heals() {
        let c = Config::parse("theme = solarized-dark\r\n");
        assert_eq!(c.theme, "solarized-dark");
        let c = Config::parse("theme = typofest\r\n");
        assert_eq!(c.theme, "dark");
        assert_eq!(Config::parse("theme = Campbell\r\n").theme, "campbell");
    }

    #[test]
    fn the_dark_theme_keeps_round_23s_colors() {
        // the shipped look must survive the theme refactor byte-exact: bg rgb(12,12,14), fg rgb(204,204,204)
        let d = theme_of("dark");
        assert_eq!(d.bg, 0x0C0C0E);
        assert_eq!(d.fg, 0xCCCCCC);
        assert_eq!(d.ansi[1], 0xC7333E); // round 23's red, BGR 0x003e33c7
        assert_eq!(d.ansi[9], 0xFF6C4F); // BGR 0x004f6cff
    }
}
