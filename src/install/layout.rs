//! L4: one Program Files folder. Every plugin used to install into a folder of its own
//! (`Program Files\topbar`, `Program Files\photoview`, …); patch 2 consolidates them all into
//! `Program Files\WinRust` — the folder the launcher itself and the change journal already live in.
//! This half is pure (the tests pin the layout); the moving, the removals and the rewrites that
//! re-register everything from the new folder are the Windows half in mod.rs and the install fns.
use std::path::{Path, PathBuf};

/// The file manager exe (`rust-explorer-app`) shares the rust-explorer payload under another name.
pub(crate) const FILES_EXE: &str = "rs-files.exe";

/// `Program Files\WinRust` — the one folder every plugin installs into since L4.
pub(crate) fn winrust_dir_for(base: &Path) -> PathBuf {
    base.join("WinRust")
}

/// The old folder `name` lived in before L4. None = registry or service work with no folder of its
/// own (svckill). `Program Files\wiztree` is NOT wiztree's legacy folder: that path may be the real
/// WizTree's own home (#410) — only our marked exe is taken out of it, by wz_drop_old in tools.rs.
pub(crate) fn legacy_dir_for(base: &Path, name: &str) -> Option<PathBuf> {
    let dir = match name {
        "rust-search" => "rs-search",
        "rtaskmgr-win32" => "rtaskmgr",
        "topbar" => "topbar",
        "rust-explorer" => "rust-explorer",
        "wiztree" => "winrust-disk",
        "photoview" => "photoview",
        "rust-settings" => "rust-settings",
        "rust-shortcuts" => "rust-shortcuts",
        "rust-explorer-app" => "winrust-files",
        "wintools" => "wintools",
        "debloat" => "debloat",
        "purge" => "purge",
        _ => return None,
    };
    Some(base.join(dir))
}

/// Every file of ours the plugin's old folder may still hold: the exes it ran plus the side files an
/// install wrote next to them. The search service's logs are matched separately in the plugin's own
/// uninstall.
pub(crate) fn legacy_names(name: &str) -> &'static [&'static str] {
    match name {
        "rust-search" => &["rs.exe", "rs-launcher.exe"],
        "rtaskmgr-win32" => &["rtaskmgr-win32.exe", "rs-du.exe", "debloat.exe"],
        "topbar" => &["topbar.exe", "reshell.exe", "oxid-settings.exe", "topbar.cfg"],
        "rust-explorer" => &["rust-explorer.exe", "rs-shell.exe", "folders-0.reg", "folders-1.reg", "folders-2.reg"],
        "wiztree" => &["wiztree.exe"],
        "photoview" => &["photoview.exe"],
        "rust-settings" => &["rust-settings.exe", "rs-wallpaper.exe"],
        "rust-shortcuts" => &["rust-shortcuts.exe"],
        "rust-explorer-app" => &[FILES_EXE],
        "wintools" => &["wintools.exe"],
        "debloat" => &["debloat.exe"],
        "purge" => &["purge.exe"],
        _ => &[],
    }
}

pub(crate) fn legacy_files_for(base: &Path, name: &str) -> Vec<PathBuf> {
    match legacy_dir_for(base, name) {
        Some(dir) => legacy_names(name).iter().map(|f| dir.join(f)).collect(),
        None => vec![],
    }
}

/// The files the plugin installs into the WinRust folder — its exes and the shared exes its install
/// puts next to them. The holder scan looks at these when the plugin's files are held.
pub(crate) fn plugin_files_for(base: &Path, name: &str) -> Vec<PathBuf> {
    let dir = winrust_dir_for(base);
    let files: &[&str] = match name {
        "rust-search" => &["rs.exe", "rs-launcher.exe"],
        "rtaskmgr-win32" => &["rtaskmgr-win32.exe", "rs-du.exe", "debloat.exe"],
        "topbar" => &["topbar.exe", "reshell.exe", "oxid-settings.exe"],
        "rust-explorer" => &["rust-explorer.exe", "rs-shell.exe"],
        "wiztree" => &["wiztree.exe"],
        "photoview" => &["photoview.exe"],
        "rust-settings" => &["rust-settings.exe", "rs-wallpaper.exe"],
        "rust-shortcuts" => &["rust-shortcuts.exe"],
        "rust-explorer-app" => &[FILES_EXE],
        "wintools" => &["wintools.exe"],
        "debloat" => &["debloat.exe"],
        "purge" => &["purge.exe"],
        "winrterminal" => &["winrterminal.exe", "wish.exe", "wutils.exe"],
        _ => &[],
    };
    files.iter().map(|f| dir.join(f)).collect()
}

/// The plugin's main exe in its old folder — the "installed" checks look at the WinRust folder and
/// here, so an install that has not been consolidated yet still reads as installed.
pub(crate) fn legacy_main_for(base: &Path, name: &str) -> Option<PathBuf> {
    let file = match name {
        "rust-search" => "rs.exe",
        "topbar" => "topbar.exe",
        "wiztree" => "wiztree.exe",
        "photoview" => "photoview.exe",
        "rust-settings" => "rust-settings.exe",
        "rust-shortcuts" => "rust-shortcuts.exe",
        "rust-explorer" => "rust-explorer.exe",
        "rust-explorer-app" => FILES_EXE,
        "wintools" => "wintools.exe",
        "debloat" => "debloat.exe",
        "purge" => "purge.exe",
        _ => return None,
    };
    legacy_dir_for(base, name).map(|d| d.join(file))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pf() -> PathBuf {
        Path::new(r"C:\Program Files").to_path_buf()
    }

    #[test]
    fn everything_lands_in_the_one_winrust_folder() {
        let one = pf().join("WinRust");
        assert_eq!(winrust_dir_for(&pf()), one);
        // every plugin's files resolve inside that one folder, none outside it
        for name in ["rust-search", "rtaskmgr-win32", "topbar", "rust-explorer", "wiztree", "photoview", "rust-settings", "rust-shortcuts", "rust-explorer-app", "wintools", "debloat", "purge"] {
            for f in plugin_files_for(&pf(), name) {
                assert!(f.starts_with(&one), "{name}: {f:?} is outside the WinRust folder");
            }
        }
    }

    #[test]
    fn every_plugin_has_its_old_folder_and_file_list() {
        for name in ["rust-search", "rtaskmgr-win32", "topbar", "rust-explorer", "wiztree", "photoview", "rust-settings", "rust-shortcuts", "rust-explorer-app", "wintools", "debloat", "purge"] {
            assert!(legacy_dir_for(&pf(), name).is_some(), "{name} has no legacy folder");
            assert!(!legacy_files_for(&pf(), name).is_empty(), "{name} has no legacy file list");
        }
        // registry and service work only: no folder, nothing to move
        assert_eq!(legacy_dir_for(&pf(), "svckill"), None);
        assert!(legacy_files_for(&pf(), "svckill").is_empty());
        assert_eq!(legacy_main_for(&pf(), "svckill"), None);
        assert_eq!(legacy_main_for(&pf(), "rtaskmgr-win32"), None, "the task manager is registry-installed: tm_installed decides");
        // every file-registered plugin has a main exe in its old folder (the installed checks see it)
        for name in ["rust-search", "topbar", "wiztree", "photoview", "rust-settings", "rust-shortcuts", "rust-explorer", "rust-explorer-app", "wintools", "debloat", "purge"] {
            assert!(legacy_main_for(&pf(), name).is_some(), "{name} has no legacy main exe");
        }
    }

    #[test]
    fn the_real_wiztree_folder_is_never_ours_to_remove() {
        // #410: Program Files\wiztree may be the real WizTree's home; our old folder is winrust-disk
        let disk = pf().join("winrust-disk");
        assert_eq!(legacy_dir_for(&pf(), "wiztree"), Some(disk.clone()));
        assert_eq!(legacy_files_for(&pf(), "wiztree"), vec![disk.join("wiztree.exe")]);
    }

    #[test]
    fn the_side_files_are_in_the_lists() {
        let topbar = legacy_names("topbar");
        assert!(topbar.contains(&"topbar.cfg"), "the bar's config goes with it: {topbar:?}");
        let rx = legacy_names("rust-explorer");
        for bak in ["folders-0.reg", "folders-1.reg", "folders-2.reg"] {
            assert!(rx.contains(&bak), "the exported folder bindings go with it: {rx:?}");
        }
    }

    #[test]
    fn the_file_manager_exe_is_the_explorer_payload_under_another_name() {
        assert_eq!(FILES_EXE, "rs-files.exe");
        let one = pf().join("WinRust");
        let app = plugin_files_for(&pf(), "rust-explorer-app");
        assert_eq!(app, vec![one.join(FILES_EXE)]);
        // the explorer payload's own list keeps its real name
        let rx = plugin_files_for(&pf(), "rust-explorer");
        assert!(rx.contains(&one.join("rust-explorer.exe")));
        assert!(!rx.iter().any(|p| p.file_name().unwrap() == "rs-files.exe"), "{rx:?}");
    }
}
