#!/bin/sh
# Round 22 host replica: the two new pure functions, compiled standalone with bare rustc.
# - draw.rs `side_by_side_cells` (J4 geometry) with a copy of ui.rs's R
# - boost.rs `vbs_restart_note` (J9 honesty) with a t! shim
# The functions are extracted from the real sources, so drift breaks this script.
set -e
cd "$(dirname "$0")/.."
python3 - <<'PYEOF'
import re
from pathlib import Path

draw = Path('plugins/rtaskmgr-win32/src/draw.rs').read_text(encoding='utf-8')
boost = Path('plugins/rtaskmgr-win32/src/boost.rs').read_text(encoding='utf-8')
ui = Path('plugins/rtaskmgr-win32/src/ui.rs').read_text(encoding='utf-8')

def fn_block(src, name):
    i = src.index(f'pub fn {name}')
    start = src.rindex('\n', 0, src.rindex('\n', 0, i))  # doc comment line above
    j = src.index('\n}\n', i) + 3
    return src[start:j]

cells = fn_block(draw, 'side_by_side_cells')
note = fn_block(boost, 'vbs_restart_note')
# R: the struct and its impl from ui.rs
r_struct = ui[ui.index('#[derive(Clone, Copy, PartialEq)]\npub struct R {'):]
r_struct = r_struct[:r_struct.index('\n}\n') + 3]
r_impl = ui[ui.index('impl R {'):]
r_impl = r_impl[:r_impl.index('\n    pub fn rc') ] + '\n}\n'

test = '''
#[test]
fn disks_side_by_side_wrap_and_fill_the_area() {
    let area = R::new(0, 0, 940, 400);
    let c3 = side_by_side_cells(area, 3, 10, 220);
    assert_eq!(c3.len(), 3);
    assert_eq!(c3[0].t, c3[2].t, "one row");
    assert_eq!(c3[0].w(), c3[2].w(), "equal widths");
    assert!(c3[2].r <= area.r && c3[2].r - c3[0].l >= area.w() - 3, "the row fills the area, gaps between, integer slack only");
    let c6 = side_by_side_cells(area, 6, 10, 220);
    assert_eq!(c6.len(), 6);
    assert!(c6[0].b <= area.b && c6[5].b <= area.b, "cells stay inside");
    assert!(c6[4].t > c6[0].t && c6[4].t > c6[3].t, "the second row sits below");
    let one = side_by_side_cells(area, 2, 10, 5000);
    assert_eq!(one.len(), 2);
    assert_eq!(one[1].l, one[0].l, "stacked");
    assert!(side_by_side_cells(area, 0, 10, 220).is_empty());
    assert!(side_by_side_cells(R::new(0, 0, 0, 0), 3, 10, 220).is_empty());
}

#[test]
fn vbs_row_names_the_reboot_when_states_disagree() {
    // configured off, still running (and the other way): the note appears
    assert!(vbs_restart_note(false, true).is_some());
    assert!(vbs_restart_note(true, false).is_some());
    // the two notes never agree with each other's direction
    assert_ne!(vbs_restart_note(false, true), vbs_restart_note(true, false));
    // the states agree: no note, the plain On/Off stands
    assert_eq!(vbs_restart_note(true, true), None);
    assert_eq!(vbs_restart_note(false, false), None);
}
'''

shim = '''
// --- shims (the real t! lives in winrust_common; the tests only need it to return a string) ---
macro_rules! t {
    ($ru:expr, $en:expr $(, $lang:ident : $txt:expr)* $(,)?) => { $en };
}
pub(crate) use t;
'''
Path('/tmp/replica_r22.rs').write_text(
    shim + '\n' + r_struct + '\n' + r_impl + '\n' + cells + '\n' + note + '\n' + test, encoding='utf-8')
print('replica sources assembled')
PYEOF
rustc --edition 2021 --test /tmp/replica_r22.rs -o /tmp/replica_r22 && /tmp/replica_r22
