#!/bin/bash
# verify_replica_r31.sh — the host replica of round 31: grep -o, sed -i, sort -t and the
# POSIX half of the ln junction story. The expectations are computed LIVE from the real GNU
# tools on this host (grep/sed/sort), so every diff below is GNU's own output for the same
# input — the strongest fidelity check the track has. Error-message TEXT is ours (GNU
# decorates messages with backtick quotes), so only stdout and exit codes are diffed, and
# the sed -i / sort -t exit codes come from the GNU probes recorded in the round-31 notes.
# The Windows junction fallback in ln compiles only on CI (CI is the Windows half's compile
# check — the r25/r29/r30 lesson); this battery exercises the POSIX symlink branch that the
# same code runs.
#   bash scripts/verify_replica_r31.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r31 replica: compiler = $CC"
echo "GNU reference: $(grep --version | head -1) / $(sed --version | head -1) / $(sort --version | head -1)"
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
checkrc() { # $1 = expected rc, $2.. = the command
    local wantrc="$1"; shift
    "$@" >/dev/null
    local rc=$?
    if [ "$rc" = "$wantrc" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(rc): $* -> $rc, want $wantrc"; fi
}
grc() { "$@" >/dev/null 2>&1; echo $?; } # GNU's own exit code for the same invocation

echo "--- unit harness ---"
"$WORK/wu_tests" || exit 1

cd "$WORK"
printf 'foo boo faa\nxyz\nfoo\nfoo boo\n' > gx
printf 'ab ab\nab\n' > gc
printf 'abc\nxyz\n' > gv
printf 'bbb\n' > ge
printf 'abc\n' > gal
printf 'aa\nbb aa\n' > gn
printf 'oo a\nxx oo yy\noox\n' > gw
printf 'AbC\n' > gi
printf 'a*a\n' > gf
printf 'aXa\n' > gmix
printf 'aa\n' > lf1
printf 'bb\n' > lf2
printf 'aa' > fnl                # no trailing newline
printf 'oox\n' > gw2
printf 'aa\nbb\n' > sedbase
printf 'aa\nbb\n' > sg.txt
printf 'aa\nbb\n' > sw.txt
printf 'aa\nbb\n' > sg2.txt
printf 'aa\nbb\n' > sw2.txt
printf 'aa\n' > sglast.txt
printf 'aa\n' > swlast.txt
printf 'aa\n' > sg3.txt
printf 'aa\n' > sw3.txt
printf 'aa\n' > sg4.txt
printf 'aa\n' > sw4.txt
printf 'aa' > sgn.txt
printf 'aa' > swn.txt
printf 'aa\n' > sgperm
printf 'aa\n' > swperm
printf 'aa\n' > permcheck
printf 'aa\n' > wsf.txt
printf 'a:2:x\nb:10:y\n' > sk1
printf ':a\nb\n' > sk2
printf 'x:1\nno-sep\n' > sk3
printf 'a::z\na:b\n' > sk4
printf 'a:10\nb:2\n' > sk5
printf 'a:1\nb:1\nc:2\n' > sk6
printf 'a:2\nb:1\n' > sk7
printf 'a:1\nb:2\n' > sk8
printf 'a:\nb:c\n' > sk9
printf ':A\na\n' > sk10
printf 'a:b:c\na:x:b\n' > sk11
printf 'a:b:c:d\na:b:x:c\n' > sk12
printf ':za\na\n' > sk13
printf ':a\n:z\n' > sk14
printf 'a:b:c\n' > skdbg

echo "--- grep -o, every expectation is GNU's own output on the same input ---"
check "$(grep -o foo gx)" ./wutils grep -o foo gx
check "$(grep -o boo gx)" ./wutils grep -o boo gx
check "$(grep -c -o ab gc)" ./wutils grep -c -o ab gc      # -c counts LINES even with -o
check "$(grep -v -o b gv)" ./wutils grep -v -o b gv        # nothing prints, the lines count
checkrc "$(grc grep -v -o b gv)" ./wutils grep -v -o b gv
check "$(grep -o "a*" ge)" ./wutils grep -o "a*" ge        # empty matches print nothing
checkrc "$(grc grep -o "a*" ge)" ./wutils grep -o "a*" ge  # but the line still counts: rc 0
check "$(grep -c -o "a*" ge)" ./wutils grep -c -o "a*" ge  # -c gives 1
check "$(grep -Eo "ab|abc" gal)" ./wutils grep -Eo "ab|abc" gal   # leftmost-longest
check "$(grep -Eo "a|ab" gal)" ./wutils grep -Eo "a|ab" gal       # GNU prints ab, not a
check "$(grep -n -o aa gn)" ./wutils grep -n -o aa gn
check "$(grep -w -o oo gw)" ./wutils grep -w -o oo gw      # oox has no word-bounded hit
checkrc "$(grc grep -w -o oo gw2)" ./wutils grep -w -o oo gw2
check "$(grep -i -o ab gi)" ./wutils grep -i -o ab gi      # the text as it appears
check "$(grep -o "a*" gmix)" ./wutils grep -o "a*" gmix    # a, a — the empties skipped
check "$(grep -q -o a gx; grc grep -q -o a gx)" sh -c "./wutils grep -q -o a gx >/dev/null; echo \$?"
check "$(grep -l -o aa lf1 lf2)" ./wutils grep -l -o aa lf1 lf2
check "$(grep -o aa lf1 lf2)" ./wutils grep -o aa lf1 lf2  # per-match prefix
check "$(grep -o aa lf1)" ./wutils grep -o aa lf1          # one file: no prefix
check "$(grep -F -o "a*" gf)" ./wutils grep -F -o "a*" gf  # -F prints the literal
check "$(grep -o "" gal)" ./wutils grep -o "" gal          # the empty pattern: nothing, rc 0
checkrc "$(grc grep -o foo /nope/such)" ./wutils grep -o foo /nope/such
check "$(grep -Eo "a.|b" gal)" ./wutils grep -Eo "a.|b" gal

echo "--- sed -i, GNU's own bytes and GNU's probed exit codes ---"
checkrc 0 ./wutils sed -i "s/a/X/" sw.txt            # stdout is empty for -i
checkrc 0 sed -i "s/a/X/" sg.txt
cp sedbase sg.txt; cp sedbase sw.txt                  # restore for the content compare
check "$(sed -i "s/a/X/" sg.txt; cat sg.txt)" sh -c "./wutils sed -i 's/a/X/' sw.txt; cat sw.txt"
checkrc 0 ./wutils sed -i.bak "s/a/X/" swlast.txt
checkrc 0 sed -i.bak "s/a/X/" sglast.txt
check "$(cat sglast.txt)" cat swlast.txt
check "$(cat sglast.txt.bak)" cat swlast.txt.bak      # the backup keeps the original
sed -i -i.bak "s/a/X/" sg2.txt                        # GNU: the last -i wins (the backup survives here)
./wutils sed -i -i.bak "s/a/X/" sw2.txt
check "yes" sh -c "test -f sg2.txt.bak && test -f sw2.txt.bak && echo yes"   # both keep it
printf 'one\n' > sg1a.txt; printf 'one\n' > sw1a.txt
printf 'two\n' > sg1b.txt; printf 'two\n' > sw1b.txt
sed -i "1s/^/>/" sg1a.txt sg1b.txt                    # line numbers restart per file
./wutils sed -i "1s/^/>/" sw1a.txt sw1b.txt
check "$(cat sg1a.txt sg1b.txt)" sh -c "cat sw1a.txt sw1b.txt"
sed -i "s/a/X/" sgn.txt                               # GNU keeps the missing trailing newline
./wutils sed -i "s/a/X/" swn.txt
check "$(od -An -c sgn.txt | tr -s ' ')" sh -c "od -An -c swn.txt | tr -s ' '"
chmod 741 sgperm swperm                                # both sides start at 741
sed -i "s/a/X/" sgperm                                 # GNU keeps the mode bits
./wutils sed -i "s/a/X/" swperm
check "$(stat -c %a sgperm)" sh -c "stat -c %a swperm"
check "$(printf 'aa' | sed p | od -An -c | tr -s ' ')" sh -c "printf 'aa' | ./wutils sed p | od -An -c | tr -s ' '"
checkrc 2 ./wutils sed -i "s/a/X/" /nope/such          # GNU: can't read is exit 2
checkrc 2 ./wutils sed -i "s/a/X/" -                    # GNU: "-" is not stdin under -i
checkrc 4 ./wutils sed -i "s/a/X/"                      # GNU: no input files is exit 4
checkrc "$(grc sed "s/a/X/" /nope/such)" ./wutils sed "s/a/X/" /nope/such   # the stdout path is exit 2 as well
check "$(sed "s/a/b/" sedbase)" ./wutils sed "s/a/b/" sedbase
check "$(printf 'aa\nbb\n' | sed -n p)" sh -c "printf 'aa\nbb\n' | ./wutils sed -n p"
printf 'aa\n' > real1
check "$(sed "s/a/X/" real1 /nope/bbb 2>/dev/null)" sh -c './wutils sed "s/a/X/" real1 /nope/bbb 2>/dev/null'   # one real, one missing: the real one still prints
checkrc "$(grc sed "s/a/X/" real1 /nope/bbb)" ./wutils sed "s/a/X/" real1 /nope/bbb

echo "--- sort -t, GNU-diffed ---"
check "$(sort -t: -k2 sk1)" ./wutils sort -t: -k2 sk1      # the key runs to the end of the line
check "$(sort -t: -k1 sk2)" ./wutils sort -t: -k1 sk2      # -k1 is the whole line (GNU's optimisation)
check "$(sort -t: -k2 sk3)" ./wutils sort -t: -k2 sk3      # fewer fields sort with an empty key
check "$(sort -t: -k2 sk4)" ./wutils sort -t: -k2 sk4      # adjacent seps, the key still runs to EOL
check "$(sort -t: -k2 -n sk5)" ./wutils sort -t: -k2 -n sk5
check "$(sort -t: -k2 -u sk6)" ./wutils sort -t: -k2 -u sk6
check "$(sort -t: -k2 -r sk8)" ./wutils sort -t: -k2 -r sk8
check "$(sort -t: -k1 -f sk10)" ./wutils sort -t: -k1 -f sk10
check "$(sort -t: f1missing -k2 sk7 2>/dev/null)" sh -c "./wutils sort -t: f1missing -k2 sk7 2>/dev/null"   # GNU aborts: no output
checkrc "$(grc sort -t: f1missing -k2 sk7)" ./wutils sort -t: f1missing -k2 sk7                              # GNU: exit 2
check "$(sort -t: -k2 sk7)" ./wutils sort -t: -k2 sk7
check "$(sort -t: -k2 sk9)" ./wutils sort -t: -k2 sk9      # a trailing sep is an empty field
check "$(sort -t: -k2 sk11)" ./wutils sort -t: -k2 sk11    # the key starts after the FIRST sep
check "$(sort -t: -k3 sk12)" ./wutils sort -t: -k3 sk12
check "$(sort -t: -k1 sk13)" ./wutils sort -t: -k1 sk13    # whole-line: :za < a
check "$(sort -t: -k1 sk14)" ./wutils sort -t: -k1 sk14
checkrc 2 ./wutils sort -t ab skdbg                        # GNU: multi-character tab
checkrc 2 ./wutils sort -t "" skdbg                        # GNU: empty tab
check "$(printf 'a:2\nb:1\n' | sort -rt: -k2)" sh -c "printf 'a:2\nb:1\n' | ./wutils sort -rt: -k2"
check "$(printf 'a:2\nb:1\n' | sort -t : -k2)" sh -c "printf 'a:2\nb:1\n' | ./wutils sort -t : -k2"
check "$(sort -t: -k2 skdbg)" sh -c "./wutils sort -t: -k2 skdbg"   # --debug parity on one line

echo "--- ln: the POSIX branch the junction code mirrors ---"
ln -sf dtarget dlinkg; ln -sf dtarget dlinkw
check "$(readlink dlinkg)" ./wutils readlink dlinkw
mkdir -p dtarget; ln -sf dtarget ddirg 2>/dev/null; ln -sf dtarget ddirw
check "$(readlink ddirg)" ./wutils readlink ddirw
printf 'content\n' > realfile
checkrc 0 ./wutils ln realfile hardw; checkrc 0 ln realfile hardg
check "$(cat hardg)" cat hardw
checkrc "$(grc ln realfile hardw)" ./wutils ln realfile hardw   # GNU: an existing name fails
checkrc "$(grc ln -sf realfile hardw)" ./wutils ln -sf realfile hardw

echo "--- wish picks the new surface up through the shared table ---"
check "foo
foo" ./wish -c 'printf "foo x\nfoo\n" | grep -o foo'
check "ab" ./wish -c 'printf "ab\n" | grep -Eo "a|ab"'
check "b:1
a:2" ./wish -c 'printf "a:2\nb:1\n" | sort -t: -k2'
checkrc 0 ./wish -c 'sed -i "s/a/W/" wsf.txt'
check "Wa" cat wsf.txt                                  # s/a/W/ replaces the first a only
checkrc 0 ./wish -c 'grep -o foo gx >/dev/null'

echo
echo "r31 replica: $PASSES checks, $FAILS failures"
[ "$FAILS" = 0 ] && echo "r31 replica: all checks green" || exit 1
