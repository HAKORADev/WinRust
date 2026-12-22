//! The "Fast file transferring" switch of the task manager's Tinkers page (patch 2): when it is on,
//! pastes go through the shell's own copy engine (IFileOperation — what Windows Explorer itself
//! uses) instead of WinRust's copier. The task manager writes `C:\ProgramData\winrust-fastcopy.txt`;
//! this module only reads it, once per paste.

use std::path::PathBuf;

/// Where the task manager leaves the switch.
pub fn flag_file() -> PathBuf {
    let base = std::env::var_os("ProgramData").map(PathBuf::from).unwrap_or_else(|| PathBuf::from(r"C:\ProgramData"));
    base.join("winrust-fastcopy.txt")
}

/// True while the Tinkers switch is on: the shell engine takes the pastes.
pub fn on() -> bool {
    std::fs::metadata(flag_file()).is_ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn flag_file_sits_in_program_data() {
        let base = std::env::var_os("ProgramData").map(PathBuf::from).unwrap_or_else(|| PathBuf::from(r"C:\ProgramData"));
        assert_eq!(flag_file(), base.join("winrust-fastcopy.txt"));
    }
}
