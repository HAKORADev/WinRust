#!/bin/bash
# verify_replica_r26.sh — the host replica of round 26: wutils, the wave-1 coreutils subset,
# and wish's exec fallback to it.
# Builds the unit harness (the regex subset, the applet dispatch, mode strings, path joins)
# and the real multi-call exe plus wish with the POSIX branch, then runs both against a real
# temp tree. Same source the CI compiles with cl/clang/gcc (scripts/build-plugins.ps1).
#   bash scripts/verify_replica_r26.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils replica: compiler = $CC"
CFLAGS="-O1 -Wall -Wextra"
$CC $CFLAGS -o "$WORK/wu_tests" \
    "$WISH/wish_util.c" "$WISH/wish_utf.c" "$WU/wu_text.c" "$WU/wu_fs.c" "$WU/wu_wave2.c" "$WU/wu_wave3.c" "$WU/wu_wave4.c" "$WU/wu_wave5.c" "$WU/wu_tests.c" || exit 1
$CC $CFLAGS -o "$WORK/wutils" \
    "$WISH/wish_util.c" "$WISH/wish_utf.c" "$WU/wu_main.c" "$WU/wu_text.c" "$WU/wu_fs.c" "$WU/wu_wave2.c" "$WU/wu_wave3.c" "$WU/wu_wave4.c" "$WU/wu_wave5.c" || exit 1
$CC $CFLAGS -o "$WORK/wish" \
    "$WISH/wish_util.c" "$WISH/wish_utf.c" "$WISH/wish_lex.c" "$WISH/wish_parse.c" \
    "$WISH/wish_expand.c" "$WISH/wish_glob.c" "$WISH/wish_ctrl.c" "$WISH/wish_exec.c" "$WISH/wish_main.c" || exit 1

cd "$WORK"
./wu_tests || exit 1
fails=0
check() { # check <want> <cmd...>: compares the command's stdout to the expected lines
    local want="$1"; shift
    local got
    got="$("$@" 2>/dev/null)"
    if [ "$got" != "$want" ]; then
        echo "FAIL: $* -> [$got], want [$want]"
        fails=$((fails + 1))
    fi
}
checkrc() { # checkrc <want> <cmd...>: compares the exit status
    local want="$1"; shift
    "$@" >/dev/null 2>&1
    local got=$?
    if [ "$got" != "$want" ]; then
        echo "FAILRC: $* -> $got, want $want"
        fails=$((fails + 1))
    fi
}

# ---------------------------------------------------------------- the fixtures ---
./wutils mkdir -p a/b/c
checkrc 0 test -d a/b/c
./wutils echo "alpha beta" > a/f1.txt
./wutils echo "gamma line" >> a/f1.txt
./wutils echo "delta" >> a/f1.txt

# ------------------------------------------------------- the text half ---
check "alpha beta
gamma line
delta" ./wutils cat a/f1.txt
check "alpha beta
gamma line" ./wutils head -n 2 a/f1.txt
check "gamma line
delta" ./wutils tail -n 2 a/f1.txt
check " 3  5 28 a/f1.txt" ./wutils wc a/f1.txt
check "3 a/f1.txt" ./wutils wc -l a/f1.txt
check "gamma line" ./wutils grep gamma a/f1.txt
check "alpha beta
delta" ./wutils grep -v line a/f1.txt
check "2:gamma line" ./wutils grep -n gamma a/f1.txt
check "3" ./wutils grep -c a a/f1.txt
checkrc 1 ./wutils grep nomatch a/f1.txt
checkrc 0 ./wutils grep -q alpha a/f1.txt
check "alpha beta
delta" ./wutils grep -E "^alpha|delta" a/f1.txt
checkrc 1 ./wutils grep -E "(group)" a/f1.txt     # r32: ( ) groups are real now; the file
./wutils grep -E "(a|b)lpha" a/f1.txt > /dev/null # has no "group" line, so GNU gives 1;
checkrc 0 ./wutils grep -E "(a|b)lpha" a/f1.txt   # a group with an alternation matches
check "gamma line" ./wutils grep -F "amma" a/f1.txt
checkrc 0 ./wutils grep -i GAMMA a/f1.txt
check "no-newline!" sh -c './wutils echo -n no-newline!'
check "$(printf 'tab\there')" ./wutils echo -e 'tab\there'
check "-" ./wutils echo -

# ---------------------------------------------------------- the fs half ---
check "$PWD" ./wutils pwd
./wutils touch a/x1 a/x2
checkrc 0 test -f a/x1
./wutils cp a/f1.txt a/copy.txt
cmp -s a/f1.txt a/copy.txt || { echo "FAIL: cp content"; fails=$((fails + 1)); }
./wutils cp a/f1.txt a/f1.txt a/b/           # multiple sources into a directory
checkrc 0 test -f a/b/f1.txt
./wutils mv a/copy.txt a/moved.txt
checkrc 0 test -f a/moved.txt
checkrc 1 test -f a/copy.txt
./wutils cp -r a a2
checkrc 0 test -f a2/b/f1.txt
./wutils mv a2 a3
checkrc 0 test -f a3/b/f1.txt
./wutils rm -r a3
checkrc 1 test -d a3
checkrc 0 ./wutils rm -f no-such-file        # -f stays quiet about missing operands
checkrc 1 ./wutils rm no-such-file
checkrc 1 ./wutils rm -r .                   # the dot guard refuses
checkrc 1 ./wutils rm /                      # preserve-root refuses
check "a/f1.txt" ./wutils ls a/f1.txt
check "b
f1.txt
moved.txt
x1
x2" ./wutils ls -1 a
check "b
f1.txt
moved.txt
x1
x2" ./wutils ls a                             # piped output is one per line, like GNU
checkrc 1 ./wutils ls a/no-such-file

# ls -l shape: mode, size, date, name — no owners on Windows, same columns here
# (the year stays wildcarded: the pin is the SHAPE, and the clock rolled into 2027)
ll="$(./wutils ls -l a/f1.txt)"
case "$ll" in
    -rw*" "*20[0-9][0-9]-*" "*a/f1.txt) ;;
    *) echo "FAIL: ls -l shape [$ll]"; fails=$((fails + 1)) ;;
esac

# ------------------------------------------- wish's fallback to wutils ---
check "b
f1.txt
moved.txt
x1
x2" ./wish -c "cd a; ls -1"
check "3" ./wish -c "cat a/f1.txt | wc -l"
check "1" ./wish -c "echo alpha gamma | grep alpha | wc -l"
checkrc 127 ./wish -c "definitely-not-a-command"

# ------------------------------------------------------------- the story ---
if [ $fails -eq 0 ]; then
    echo "replica r26: OK (wutils unit + end-to-end, wish fallback)"
else
    echo "replica r26: FAILED ($fails)"
fi
exit $fails
