#!/bin/sh
# Round-21 host replica: the highlighter module and notepad's goto_target compile with bare
# rustc, no cargo and no windows-sys (the crate's own tests still run on CI's Windows runner).
# highlight.rs gets the crate::md::esc import swapped for a local copy appended at the end.
set -e
cd "$(dirname "$0")/.."
SRC=plugins/wintools/src
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

RUSTC="${RUSTC:-rustc}"

# 1) highlight.rs standalone: swap the md import for a local esc copy appended at the end
#    (items are order-independent in Rust; the //! doc header must stay first)
{
  grep -v '^use crate::md::esc;$' "$SRC/highlight.rs"
  echo ''
  sed -n '/^pub fn esc(/,/^}/p;/^fn push_unicode(/,/^}/p' "$SRC/md.rs"
} > "$OUT/hl.rs"
"$RUSTC" --test -O "$OUT/hl.rs" -o "$OUT/hl"
"$OUT/hl"

# 2) notepad's goto_target + its test, extracted (column-0 braces bound the function)
{
  sed -n '/^fn goto_target/,/^}/p' "$SRC/notepad.rs"
  echo '#[cfg(test)]'
  echo 'mod tests {'
  echo 'use super::*;'
  echo '#[test]'
  sed -n '/fn goto_line_maps_a_1_based_ask_to_a_0_based_line/,/^    }$/p' "$SRC/notepad.rs"
  echo '}'
} > "$OUT/goto.rs"
"$RUSTC" --test -O "$OUT/goto.rs" -o "$OUT/goto"
"$OUT/goto"

echo "replica r21: highlight + goto_target green"
