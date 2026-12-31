#!/bin/bash
# verify_replica_r30.sh — the host replica of round 30: the wave-4 coreutils extras
# (xargs realpath readlink tac) plus the gap-fills (wc -m through the UTF-8 counter,
# head/tail -q/-v with GNU's option permutation, the GNU column-width rule for wc).
# Builds the unit harness and the real exes with the POSIX branch, then runs everything
# against a real temp tree. The expectations were taken byte-for-byte from GNU coreutils
# 9.7 on the host (the same tools CI's Windows build must emulate). Same sources CI
# compiles with clang/cl (scripts/build-plugins.ps1).
#   bash scripts/verify_replica_r30.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r30 replica: compiler = $CC"
CFLAGS="-O1 -Wall -Wextra"
$CC $CFLAGS -o "$WORK/wu_tests" \
    "$WISH/wish_util.c" "$WISH/wish_utf.c" "$WU/wu_text.c" "$WU/wu_fs.c" \
    "$WU/wu_wave2.c" "$WU/wu_wave3.c" "$WU/wu_wave4.c" "$WU/wu_wave5.c" "$WU/wu_tests.c" || exit 1
$CC $CFLAGS -o "$WORK/wutils" \
    "$WISH/wish_util.c" "$WISH/wish_utf.c" "$WU/wu_main.c" "$WU/wu_text.c" \
    "$WU/wu_fs.c" "$WU/wu_wave2.c" "$WU/wu_wave3.c" "$WU/wu_wave4.c" "$WU/wu_wave5.c" || exit 1
$CC $CFLAGS -o "$WORK/wish" \
    "$WISH/wish_main.c" "$WISH/wish_lex.c" "$WISH/wish_parse.c" "$WISH/wish_expand.c" \
    "$WISH/wish_ctrl.c" "$WISH/wish_exec.c" "$WISH/wish_glob.c" "$WISH/wish_util.c" \
    "$WISH/wish_utf.c" || exit 1   # wish spawns ./wutils beside it for the applet fallback
echo "host build ok"

PASSES=0; FAILS=0
check() { # $1 = expected stdout (may be empty), $2.. = the command
    local want="$1"; shift
    local got
    got="$("$@" 2>/dev/null)"
    if [ "$got" = "$want" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL: $* -> [$got], want [$want]"; fi
}
checkrc() { # $1 = expected rc, $2.. = the command (stderr shown to keep the run honest)
    local wantrc="$1"; shift
    "$@" >/dev/null
    local rc=$?
    if [ "$rc" = "$wantrc" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(rc): $* -> $rc, want $wantrc"; fi
}

echo "--- unit harness ---"
"$WORK/wu_tests" || exit 1

cd "$WORK"
printf 'a\nb\nc' > f1            # no trailing newline: 2 newline chars
printf 'a\nb\nc\n' > f2
printf '' > f3
printf 'ab//cd//ef' > f4
printf 'x' > f5
printf 'a\n\nb\n' > f6
printf 'one\ntwo\nthree\n' > words
yes a | head -50 > big           # 100 bytes, 50 lines: exercises GNU's size-based column width
mkdir -p d1/d2
echo hi > d1/file
ln -sf d1/file link1
ln -sf /abs/nope dangling

echo "--- tac ---"
check "$(tac f1)" ./wutils tac f1
check "$(tac f2)" ./wutils tac f2
check "$(tac f3)" ./wutils tac f3
check "$(tac f4)" ./wutils tac f4
check "$(tac f5)" ./wutils tac f5
check "$(tac f6)" ./wutils tac f6
check "$(tac f1 f2)" ./wutils tac f1 f2
check "$(tac f2 f1)" ./wutils tac f2 f1
check "$(tac f1 f3 f2)" ./wutils tac f1 f3 f2
check "$(tac -b f1)" ./wutils tac -b f1
check "$(tac -b f2)" ./wutils tac -b f2
check "$(tac -b f2 f1)" ./wutils tac -b f2 f1
check "$(tac -s // f4)" ./wutils tac -s // f4
check "$(tac -s // -b f4)" ./wutils tac -s // -b f4
check "$(tac f1)" ./wutils tac - < f1
checkrc 1 ./wutils tac /nope/such

echo "--- realpath ---"
P=$PWD
check "$P/d1/d2" ./wutils realpath d1/d2
check "$P/d1/file" ./wutils realpath d1/file
check "$P/d1/file" ./wutils realpath link1
check "$P/nope" ./wutils realpath nope
check "$P/d1/nope" ./wutils realpath d1/nope
checkrc 1 ./wutils realpath nope/..
checkrc 1 ./wutils realpath d1/nope/x
checkrc 1 ./wutils realpath /nope/nope
check "/nope" ./wutils realpath /nope
check "$P/d1" ./wutils realpath d1/
check "$P/nope" ./wutils realpath nope/
check "$P" ./wutils realpath .
check "$P" ./wutils realpath ./
check "$(dirname "$P")" ./wutils realpath ..
check "/a/b/c" ./wutils realpath -m /a//b/./c
check "$P/nope/deeper" ./wutils realpath -m nope/deeper/../deeper
checkrc 1 ./wutils realpath -e nope
check "$P/d1/file" ./wutils realpath -e d1/file
checkrc 1 ./wutils realpath

echo "--- readlink ---"
check "d1/file" ./wutils readlink link1
check "/abs/nope" ./wutils readlink dangling
checkrc 1 ./wutils readlink d1        # not a link: silent rc=1, like GNU
checkrc 1 ./wutils readlink nope
check "$P/d1/file" ./wutils readlink -f link1
check "$P/nope" ./wutils readlink -f nope
check "$P/d1/d2" ./wutils readlink -f d1/d2
checkrc 1 ./wutils readlink

echo "--- wc -m and the GNU column shapes ---"
check "5" bash -c "printf 'hello' | ./wutils wc -m"
check "11" bash -c "printf 'héllo wörld' | ./wutils wc -m"
check " 50  50 100 big" ./wutils wc big
check "50" sh -c "./wutils wc -l < big"
check " 50  50 100" sh -c "./wutils wc < big"
check "50 big" ./wutils wc -l big
check "2 3 5 f1" ./wutils wc f1       # f1's last line is unterminated: 2 newlines
check "2 f1" ./wutils wc -l f1
check " 3  3 14 words" ./wutils wc words  # width from the summed size (14 -> 2 digits)
check "      1       3       5" sh -c "printf 'a b\nc' | ./wutils wc"
check "4" bash -c "printf 'ab\xffcd' | ./wutils wc -m"    # GNU: the invalid byte counts zero
check "1" bash -c "printf 'a\xe4\xb8' | ./wutils wc -m"   # GNU: a + a truncated sequence (counts zero)

echo "--- head/tail -q/-v with GNU permutation ---"
check "a
b" ./wutils head -n2 f1      # one file: GNU prints no header by default
check "a
b" ./wutils head -q -n2 f1
check "a
b" ./wutils head f1 -n2
check "==> f1 <==
a
b
c
==> f2 <==
a
b
c" ./wutils head -n3 f1 f2
check "a
b
ca
b
c" ./wutils head -q -n3 f1 f2
check "==> standard input <==
a
b" sh -c "printf 'a\nb\n' | ./wutils head -v -n2"
check "two
three" ./wutils tail -q -n2 words
check "two
three" ./wutils tail -n2 words   # one file: no header, like GNU
check "three" ./wutils tail words -n1
check "==> standard input <==
b
c" sh -c "printf 'a\nb\nc\n' | ./wutils tail -v -n2"

echo "--- xargs ---"
check "a b c" sh -c "printf 'a b\nc\n' | ./wutils xargs echo"
check "a b c" sh -c "printf 'a b\nc\n' | ./wutils xargs"   # the default echo applet
check "pre x
pre y" sh -c "printf 'x\ny\n' | ./wutils xargs -n1 echo pre"
check "pre x y
pre z" sh -c "printf 'x\ny\nz\n' | ./wutils xargs -n2 echo pre"
check "[a]
[b]
[c]" sh -c "printf 'a\nb\nc\n' | ./wutils xargs -I{} echo [{}]"
check "preApost
preBpost" sh -c "printf 'A\nB\n' | ./wutils xargs -I{} echo pre{}post"
check "a b c" sh -c "printf 'a@b@c' | ./wutils xargs -d@ echo"
check "a b" sh -c "printf 'a@b@' | ./wutils xargs -d@ echo"
check "p q" sh -c "printf 'p q' | ./wutils xargs"
checkrc 0 sh -c "printf '' | ./wutils xargs echo"
checkrc 0 sh -c "printf '' | ./wutils xargs -r echo"
checkrc 123 sh -c "printf 'a b\n' | ./wutils xargs false"
checkrc 127 sh -c "printf 'a\n' | ./wutils xargs /nonexistent-cmd-xyz"
checkrc 0 sh -c "printf 'a\n' | ./wutils xargs -t true"

echo "--- wish picks the new applets up through the shared table ---"
check "c
b
a" ./wish -c 'printf "a\nb\nc\n" | tac'
check "$P/nope" ./wish -c 'realpath nope'
check "one
two" sh -c 'printf "one\ntwo\n" | ./wish -c "cat | tac | tac"'
check "a b" sh -c 'printf "a b\n" | ./wish -c "xargs echo"'
checkrc 0 ./wish -c 'head -q f1'

echo
echo "r30 replica: $PASSES checks, $FAILS failures"
[ "$FAILS" = 0 ] && echo "r30 replica: all checks green" || exit 1
