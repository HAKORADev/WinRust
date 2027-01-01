#!/bin/bash
# verify_replica_r27.sh — the host replica of round 27: the wave-2 coreutils subset
# (sort uniq sed find ln rmdir dirname basename tee sleep true false yes date df du),
# the wave-1 gap-fills (ls -R, head/tail -c, grep -w, mkdir -v), and wish's cd-independent
# fallback to wutils. Builds the unit harness and the real exes with the POSIX branch, then
# runs everything against a real temp tree. Same sources the CI compiles with clang/cl
# (scripts/build-plugins.ps1).
#   bash scripts/verify_replica_r27.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r27 replica: compiler = $CC"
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
./wutils mkdir -p tree/sub/deeper
printf "banana\napple\ncherry\n10\n9\n" > tree/words.txt
printf "abcdefgh" > tree/data.bin
printf "f1 body\n" > tree/f1.txt
printf "f2 body" > tree/sub/f2.txt
printf "log line\n" > tree/sub/f3.log

# ------------------------------------------------------------------- sort ---
check "10
9
apple
banana
cherry" ./wutils sort tree/words.txt
check "10
9
cherry
banana
apple" ./wutils sort -n -r tree/words.txt
printf "b\nA\na\nc\n" | ./wutils sort -f -u > sorted.txt
check "A
b
c" cat sorted.txt
printf "x 2\ny 10\nz 1\n" | ./wutils sort -k2 -n > ksort.txt
check "z 1
x 2
y 10" cat ksort.txt
checkrc 2 ./wutils sort -k 0 </dev/null

# ------------------------------------------------------------------- uniq ---
printf "a\na\nb\nc\nc\nc\n" | ./wutils uniq > u1.txt
check "a
b
c" cat u1.txt
printf "a\na\nb\nc\nc\nc\n" | ./wutils uniq -c > u2.txt
check "      2 a
      1 b
      3 c" cat u2.txt
printf "a\na\nb\nc\nc\nc\n" | ./wutils uniq -d > u3.txt
check "a
c" cat u3.txt
printf "a\na\nb\nc\nc\nc\n" | ./wutils uniq -u > u4.txt
check "b" cat u4.txt
printf "Foo\nFOO\nbar\n" | ./wutils uniq -i > u5.txt
check "Foo
bar" cat u5.txt

# -------------------------------------------------------------------- sed ---
printf "hello world\nbye world\n" | ./wutils sed 's/world/WinRust/g' > s1.txt
check "hello WinRust
bye WinRust" cat s1.txt
printf "aaa\n" | ./wutils sed 's/a/X/' > s2.txt
check "Xaa" cat s2.txt
printf "aaa\n" | ./wutils sed 's/a/X/g' > s3.txt
check "XXX" cat s3.txt
printf "one\ntwo\nthree\nfour\n" | ./wutils sed '2,3d' > s4.txt
check "one
four" cat s4.txt
printf "one\ntwo\nthree\n" | ./wutils sed '$d' > s5.txt
check "one
two" cat s5.txt
printf "keep1\ndrop\nkeep2\n" | ./wutils sed '/drop/d' > s6.txt
check "keep1
keep2" cat s6.txt
printf "one\ntwo\nthree\n" | ./wutils sed -n '/t/p' > s7.txt
check "two
three" cat s7.txt
printf "one\ntwo\nthree\n" | ./wutils sed '/two/q' > s8.txt
check "one
two" cat s8.txt
printf "a.b axb\n" | ./wutils sed 's/a\.b/HIT/g' > s9.txt
check "HIT axb" cat s9.txt
printf "abc\n" | ./wutils sed 's/b/[&]/' > s10.txt
check "a[b]c" cat s10.txt
printf "x\n" | ./wutils sed 's/x/\ty/' > s11.txt # escapes in the replacement
check "$(printf '\ty')" cat s11.txt
# r34 moved sed's script compile errors to GNU's exit 1 (probed on GNU sed: the
# invalid-ref and every compile error is rc 1); the r27 pin kept the old rc 2
checkrc 1 ./wutils sed 's/a[/b/' </dev/null      # an unmatched [ stays a bad pattern
checkrc 1 ./wutils sed 's/a/b' </dev/null        # unterminated s
printf "one\ntwo\n" | ./wutils sed -e 's/o/0/' -e 's/t/T/' > s12.txt
check "0ne
Tw0" cat s12.txt
printf "no-change\n" | ./wutils sed 's/zzz/yyy/' > s13.txt # no match: line passes through
check "no-change" cat s13.txt

# ------------------------------------------------- find (read-only checks) ---
check "tree/f1.txt
tree/sub/f2.txt
tree/words.txt" sh -c './wutils find tree -name "*.txt"'
check "tree
tree/sub
tree/sub/deeper" sh -c './wutils find tree -type d'
check "tree/data.bin
tree/f1.txt
tree/words.txt" sh -c './wutils find tree -maxdepth 1 -type f'
check "tree/f1.txt
tree/sub/f2.txt
tree/words.txt" sh -c './wutils find tree -iname "*.TXT"'
check "5" sh -c './wutils find tree -type f | wc -l'
# r33 moved find to GNU fidelity: an unknown predicate exits 1 (probed on GNU find,
# was 2 under the old flat-predicate parser)
checkrc 1 ./wutils find tree -perm 777

# ---------------------------------------------- the wave-1 gap-fills ---
check "tree:
data.bin
f1.txt
sub
words.txt

tree/sub:
deeper
f2.txt
f3.log

tree/sub/deeper:" ./wutils ls -R tree
printf "abcdefg" | ./wutils head -c 3 > hc.txt
check "abc" cat hc.txt
printf "abcdefg" | ./wutils tail -c 4 > tc.txt
check "defg" cat tc.txt
printf "cat concat cat5 cats\n" | ./wutils grep -cw cat > gw.txt
check "1" cat gw.txt
printf "concatenate\n" | ./wutils grep -w cat > gw2.txt
check "" cat gw2.txt
checkrc 1 ./wutils grep -w cat tree/sub/f3.log
checkrc 0 ./wutils grep -w log tree/sub/f3.log
./wutils mkdir -v verdir 2> mv.err
check "mkdir: created directory 'verdir'" cat mv.err
checkrc 0 test -d verdir
./wutils mkdir -pv v1/v2 2> mv2.err
check "mkdir: created directory 'v1'
mkdir: created directory 'v1/v2'" cat mv2.err

# --------------------------------------------------------- date df du ---
year=$(date +%Y)
check "$year" ./wutils date +%Y
today=$(date +%F)
check "$today" ./wutils date +%F
checkrc 1 ./wutils date badformat
dfout="$(./wutils df .)"
case "$dfout" in
    "filesystem"*) ;;
    *) echo "FAIL: df header [$dfout]"; fails=$((fails + 1)) ;;
esac
exp_bytes=$(cat tree/words.txt tree/data.bin tree/f1.txt tree/sub/f2.txt tree/sub/f3.log | wc -c)
check "$(printf '%s\ttree' "$exp_bytes")" sh -c './wutils du -s tree'
duh="$(./wutils du -s -h tree)"
case "$duh" in
    *[0-9]$'\t'tree) ;;
    *) echo "FAIL: du -h shape [$duh]"; fails=$((fails + 1)) ;;
esac

# ------------------------------------------------------ find -delete ---
./wutils find tree/sub -name "f2.txt" -delete
checkrc 1 test -f tree/sub/f2.txt
checkrc 0 test -f tree/sub/f3.log

# ----------------------------------------------------------- ln rmdir ---
printf "hard content\n" > tree/hardsrc.txt
./wutils ln tree/hardsrc.txt hard.txt
check "hard content" cat hard.txt
printf "more\n" >> tree/hardsrc.txt
check "hard content
more" cat hard.txt
./wutils ln -s tree slink
checkrc 0 test -L slink
checkrc 0 test -e slink/f1.txt
./wutils ln -f tree/hardsrc.txt hard.txt
checkrc 0 test -f hard.txt
checkrc 1 ./wutils ln tree/hardsrc.txt hard.txt # exists without -f
./wutils mkdir -p rd1/rd2/rd3
./wutils rmdir -p rd1/rd2/rd3
checkrc 1 test -d rd1
checkrc 1 ./wutils rmdir tree # not empty
./wutils mkdir emptyd
checkrc 0 ./wutils rmdir emptyd

# ------------------------------------------ dirname basename tee and co ---
check "c" ./wutils basename a/b/c.txt .txt
check "c.txt" ./wutils basename a/b/c.txt
check "c.txt" ./wutils basename a/b/c.txt/
check "/" ./wutils basename /
check "a/b" ./wutils dirname a/b/c.txt
check "a" ./wutils dirname a/b/
check "." ./wutils dirname bare
check "/" ./wutils dirname /usr
checkrc 0 ./wutils true
checkrc 1 ./wutils false
checkrc 0 ./wutils sleep 0.01
checkrc 1 ./wutils sleep notanumber
checkrc 1 ./wutils sleep 0 notanumber
check "y
y
y" sh -c './wutils yes | head -n 3'
check "spam
spam" sh -c './wutils yes spam | head -n 2'
printf "tee line\n" | ./wutils tee t1.txt t2.txt > teed.txt
check "tee line" cat teed.txt
check "tee line" cat t1.txt
check "tee line" cat t2.txt
printf "appended\n" | ./wutils tee -a t1.txt > /dev/null
check "tee line
appended" cat t1.txt

# ------------------------------------------- wish's cd-independent fallback ---
check "tree/f1.txt
tree/hardsrc.txt
tree/words.txt" env PATH= /bin/sh -c './wish -c "find tree -name \"*.txt\""'
check "wish" env PATH= /bin/sh -c "./wish -c \"echo hello | sed 's/hello/wish/'\""
check "5" env PATH= /bin/sh -c './wish -c "cd tree; cat words.txt | wc -l"'
checkrc 0 env PATH= /bin/sh -c './wish -c "cd tree; true"'
checkrc 127 env PATH= /bin/sh -c './wish -c "definitely-not-a-command"'

# ------------------------------------------------------------- the story ---
if [ $fails -eq 0 ]; then
    echo "replica r27: OK (wave 2 unit + end-to-end, gap-fills, wish fallback)"
else
    echo "replica r27: FAILED ($fails)"
fi
exit $fails
