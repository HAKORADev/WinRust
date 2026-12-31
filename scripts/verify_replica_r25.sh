#!/bin/bash
# verify_replica_r25.sh — the host replica of round 25: wish, the Windows shell, in C.
# Builds the pure halves (lex/parse/expand/glob/exec) with the host compiler and runs the
# unit harness plus the end-to-end shell checks (the POSIX branch of the same source that
# Windows builds with cl/clang/gcc; see scripts/build-plugins.ps1).
#   bash scripts/verify_replica_r25.sh
set -u
cd "$(dirname "$0")/.."
SRC=plugins/winrterminal/wish
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wish replica: compiler = $CC"
$CC -O1 -Wall -Wextra -o "$WORK/wish_tests" \
    "$SRC/wish_util.c" "$SRC/wish_utf.c" "$SRC/wish_lex.c" "$SRC/wish_parse.c" "$SRC/wish_expand.c" \
    "$SRC/wish_glob.c" "$SRC/wish_ctrl.c" "$SRC/wish_exec.c" "$SRC/wish_tests.c" || exit 1
$CC -O1 -Wall -Wextra -o "$WORK/wish" \
    "$SRC/wish_util.c" "$SRC/wish_utf.c" "$SRC/wish_lex.c" "$SRC/wish_parse.c" "$SRC/wish_expand.c" \
    "$SRC/wish_glob.c" "$SRC/wish_ctrl.c" "$SRC/wish_exec.c" "$SRC/wish_main.c" || exit 1

cd "$WORK"
./wish_tests
rc=$?
if [ $rc -eq 0 ]; then
    echo "replica r25: OK (wish lex/parse/expand/glob/exec)"
else
    echo "replica r25: FAILED ($rc)"
fi
exit $rc
