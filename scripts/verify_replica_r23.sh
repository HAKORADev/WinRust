#!/bin/sh
# Round 23 host replica: WinRTerminal's pure halves, compiled standalone with bare rustc.
# vt.rs (the VT/ANSI screen, 23 tests) and config.rs (profiles/settings, 6 tests) are pure std by
# design — no windows imports — so the whole files compile as-is; drift from that breaks this script.
set -e
cd "$(dirname "$0")/.."
rustc --edition 2024 --test plugins/winrterminal/src/vt.rs -o /tmp/winrterminal_vt_test
/tmp/winrterminal_vt_test
rustc --edition 2024 --test plugins/winrterminal/src/config.rs -o /tmp/winrterminal_cfg_test
/tmp/winrterminal_cfg_test
