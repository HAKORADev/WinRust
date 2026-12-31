#!/bin/bash
# verify_replica_r28.sh — the host replica of round 28: the wave-3 coreutils subset
# (seq cut tr env which stat nl), the wave-2 gap-fills (uniq -f/-s/-w, sort -h, sed
# address negation with !, find -newer), and the fallback picking the new applets up
# through the shared table. Builds the unit harness and the real exes with the POSIX
# branch, then runs everything against a real temp tree. Same sources the CI compiles
# with clang/cl (scripts/build-plugins.ps1).
#   bash scripts/verify_replica_r28.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r28 replica: compiler = $CC"
CFLAGS="-O1 -Wall -Wextra"
$CC $CFLAGS -o "$WORK/wu_tests" \
    "$WISH/wish_util.c" "$WISH/wish_utf.c" "$WU/wu_text.c" "$WU/wu_fs.c" \
    "$WU/wu_wave2.c" "$WU/wu_wave3.c" "$WU/wu_wave4.c" "$WU/wu_wave5.c" "$WU/wu_tests.c" || exit 1
$CC $CFLAGS -o "$WORK/wutils" \
    "$WISH/wish_util.c" "$WISH/wish_utf.c" "$WU/wu_main.c" "$WU/wu_text.c" \
    "$WU/wu_fs.c" "$WU/wu_wave2.c" "$WU/wu_wave3.c" "$WU/wu_wave4.c" "$WU/wu_wave5.c" || exit 1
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

# ------------------------------------------------------------------- seq ---
check "1
2
3" ./wutils seq 3
check "2
3
4
5" ./wutils seq 2 5
check "1
3
5
7
9" ./wutils seq 1 2 9
check "" ./wutils seq 3 1                       # a descending pair with step 1: nothing
check "08
09
10
11
12" ./wutils seq -w 8 12                        # -w zero-pads to the widest value
check "1 2 3" ./wutils seq -s ' ' 1 3
check "0.5
1.5" ./wutils seq 0.5 1.5
checkrc 1 ./wutils seq 1 0 3                    # a zero step is an error, like GNU
checkrc 1 ./wutils seq xyz                      # a non-number operand is an error
checkrc 2 ./wutils seq                          # no operand: usage

# ------------------------------------------------------------------- cut ---
printf "a:b:c\n:no-del\nx:y\n" | ./wutils cut -d: -f2 > cu1.txt
check "b
no-del
y" cat cu1.txt                        # a delimiter-less line prints whole
printf "a:b:c\n:no-del\n" | ./wutils cut -d: -f2 -s > cu2.txt
check "b
no-del" cat cu2.txt                   # -s kills only the no-delimiter line
printf "abcdef\n" | ./wutils cut -c2-4 > cu3.txt
check "bcd" cat cu3.txt
printf "abcdefg\n" | ./wutils cut -c1-3,5 > cu4.txt
check "abce" cat cu4.txt
printf "a:b:c:d\n" | ./wutils cut -d: -f3-,1 > cu5.txt
check "a:c:d" cat cu5.txt             # GNU orders the output ascending, not by list
printf "a:b\na:b\n" | ./wutils cut -d: -f1,1,2 > cu6.txt
check "a:b
a:b" cat cu6.txt                      # duplicates collapse
printf "x:y\n" | ./wutils cut -d, -f1-2 > c1.txt
check "x:y" cat c1.txt               # the default delimiter is TAB, ',' never matches
checkrc 1 ./wutils cut -d: -f0                # fields are 1-based
checkrc 1 ./wutils cut -d:                    # no list at all
checkrc 1 ./wutils cut -c1 -f2                # byte and field lists cannot mix

# -------------------------------------------------------------------- tr ---
printf "Hello\n" | ./wutils tr a-z A-Z > tr0.txt
check "HELLO" cat tr0.txt
printf "a\tb\n" | ./wutils tr '\t' '|' > tr1.txt
check "a|b" cat tr1.txt
printf "aabbbcc\n" | ./wutils tr -s 'abc' > tr2.txt
check "abc" cat tr2.txt
printf "hello123\n" | ./wutils tr -c 'a-z' 'X' > tr3.txt
check "helloXXXX" cat tr3.txt
printf "hello123world\n" | ./wutils tr -d -c 'aeiou' > tr4.txt
check "eoo" cat tr4.txt
printf "hello123world\n" | ./wutils tr -d '0-9' > tr5.txt
check "helloworld" cat tr5.txt
printf "abcdef\n" | ./wutils tr 'a-f' 'X' > tr6.txt
check "XXXXXX" cat tr6.txt                    # a short SET2 repeats its last char, like GNU
printf "aabbbcc\n" | ./wutils tr -s 'abc' 'xy' > tr7.txt
check "xy" cat tr7.txt                        # translate then squeeze the new letters
checkrc 1 ./wutils tr 'b-a' 'X' </dev/null               # a reversed range is an error
checkrc 1 ./wutils tr '[:upper:]' 'x' </dev/null         # the class form is rejected, honestly
checkrc 1 ./wutils tr '[x*3]' 'y' </dev/null             # so is the repeat form
checkrc 1 ./wutils tr 'abc' </dev/null                   # translating needs two sets (GNU rc 1)

# ------------------------------------------------------------------- env ---
./wutils env | grep -c '^PATH=' > envc.txt
check "1" cat envc.txt
./wutils env -u PATH > envout.txt
check "0" grep -c '^PATH=' envout.txt
./wutils env FOO=bar true > /dev/null; checkrc 0 ./wutils env FOO=bar true
./wutils env -i ./wutils pwd > envpwd.txt
check "$(pwd)" cat envpwd.txt
./wutils env FOO=bar ./wutils env > envset.txt
check "1" grep -c '^FOO=bar$' envset.txt
./wutils env FOO=first FOO=second ./wutils env > envdup.txt
check "1" grep -c '^FOO=second$' envdup.txt   # the last assignment wins
checkrc 127 ./wutils env nosuchcmd_xyz        # GNU's not-found code
checkrc 2 ./wutils env -q true                # an unknown flag

# ----------------------------------------------------------------- which ---
PATH="$PWD" ./wutils which wutils > w1.txt
check "$PWD/wutils" cat w1.txt
checkrc 1 env PATH="$PWD" ./wutils which nosuch_thing
PATH="$PWD:/bin" ./wutils which wutils ls > w2.txt   # ls is a wish/PATH thing; /bin/ls exists
check "$PWD/wutils
/bin/ls" cat w2.txt
mkdir -p wA wB && cp wutils wA/ && cp wutils wB/
PATH="$PWD/wA:$PWD/wB" ./wutils which -a wutils > w3.txt
check "$PWD/wA/wutils
$PWD/wB/wutils" cat w3.txt
PATH="$PWD/wA:$PWD/wB" ./wutils which wutils > w4.txt
check "$PWD/wA/wutils" cat w4.txt             # without -a only the first match
checkrc 1 ./wutils which                      # no command given

# ------------------------------------------------------------------ stat ---
printf "body\n" > statc.txt
check "statc.txt|5|regular file|666" ./wutils stat -c '%n|%s|%F|%a' statc.txt
./wutils stat statc.txt > sdef.txt
check "1" grep -c '^  File: statc.txt$' sdef.txt
check "1" grep -c '^  Size: 5                 Type: regular file$' sdef.txt
mkdir -p statdir
check "statdir|directory|777" ./wutils stat -c '%n|%F|%a' statdir
./wutils stat statc.txt statdir > stwo.txt    # two files: a blank line between the blocks
check "2" grep -c '^  File:' stwo.txt
checkrc 1 ./wutils stat nosuchstat             # a missing file is rc 1
checkrc 1 ./wutils stat                        # no operand is an error too

# -------------------------------------------------------------------- nl ---
# the wants are printf-built so the tabs are real tabs, not editor-dependent bytes
printf "a\n\nb\n" | ./wutils nl > nl1.txt
want=$(printf '     1\ta\n       \n     2\tb')
check "$want" cat nl1.txt                     # non-numbered lines keep GNU's blank prefix
printf "a\n\nb\n" | ./wutils nl -ba > nl2.txt
want=$(printf '     1\ta\n     2\t\n     3\tb')
check "$want" cat nl2.txt
printf "a\n\nb\n" | ./wutils nl -w3 -s'XY' > nl3.txt
check "  1XYa
     
  2XYb" cat nl3.txt
printf "a\nb\n" | ./wutils nl -nrz -ba -w2 > nl4.txt
want=$(printf '01\ta\n02\tb')
check "$want" cat nl4.txt
printf "a\n" | ./wutils nl -nln -w4 > nl5.txt
want=$(printf '1   \ta')
check "$want" cat nl5.txt
printf "x\ny\n" | ./wutils nl -ba -v10 -i5 > nl6.txt
want=$(printf '    10\tx\n    15\ty')
check "$want" cat nl6.txt
printf "x\ny\n" > nl_in.txt
./wutils nl nl_in.txt > nl7.txt
want=$(printf '     1\tx\n     2\ty')
check "$want" cat nl7.txt

# ------------------------------------------------- the wave-2 gap-fills ---
printf "1M\n2K\n999\n1G\n" | ./wutils sort -h > h1.txt
check "999
2K
1M
1G" cat h1.txt
printf "1M\n2K\n999\n" | ./wutils sort -h -r > h2.txt
check "1M
2K
999" cat h2.txt
printf "1K\n1024\n500\n" | ./wutils sort -h -u > h3.txt
check "500
1024" cat h3.txt                              # 1K and 1024 are the same human value
printf "abc\n1K\nzz\n" | ./wutils sort -h > h4.txt
check "1K
abc
zz" cat h4.txt                                # unparseable keys fall back to the string order
checkrc 2 ./wutils sort -h -n
printf "x a\ny a\nz a\n" | ./wutils uniq -f 1 > u1.txt
check "x a" cat u1.txt
printf "aaa\nbbb\naaa\nccc\n" | ./wutils uniq -s 1 > u2.txt
check "aaa
bbb
aaa
ccc" cat u2.txt
printf "ab1\nab2\nxy\n" | ./wutils uniq -w 2 > u3.txt
check "ab1
xy" cat u3.txt
printf "x a\ny a\nb\n" | ./wutils uniq -c -f 1 > u4.txt
check "      2 x a
      1 b" cat u4.txt
checkrc 2 ./wutils uniq -f                    # -f without a number
printf "1
2
3
4
5\n" | ./wutils sed '2,4!d' > sd1.txt
check "2
3
4" cat sd1.txt
printf "a1\na2\na3\n" | ./wutils sed '/2/!d' > sd2.txt
check "a2" cat sd2.txt
printf "aa\naa\n" | ./wutils sed '1!s/a/X/' > sd3.txt
check "aa
Xa" cat sd3.txt
printf "1\n2\n3\n4\n5\n" | ./wutils sed '2,4!d;s/2/two/' > sd4.txt
check "two
3
4" cat sd4.txt                                # negation and substitution compose
printf "1\n2\n3\n4\n5\n" | ./wutils sed '2,4!s/./X/' > sd5.txt
check "X
2
3
4
X" cat sd5.txt                                # only the negated-out lines substitute
touch newer_ref.txt
sleep 1
touch newer_one.txt
touch newer_two.txt
./wutils find . -maxdepth 1 -newer newer_ref.txt -name 'newer_*' > f1out.txt
check "./newer_one.txt
./newer_two.txt" cat f1out.txt
checkrc 1 ./wutils find . -maxdepth 1 -newer nosuch_newer_ref

# ---------------------------------------------------- the wish fallback ---
mkdir -p fallback/sub && cp wutils fallback/ && cp wish fallback/
cd fallback
env PATH= ./wish -c 'seq 1 3' > fb1.txt
check "1
2
3" cat fb1.txt
env PATH= ./wish -c 'echo a,b,c | cut -d, -f2' > fb2.txt
check "b" cat fb2.txt
env PATH= ./wish -c 'echo hi | tr a-z A-Z' > fb3.txt
check "HI" cat fb3.txt
env PATH= ./wish -c 'echo x | nl' > fb4.txt
want=$(printf '     1\tx')
check "$want" cat fb4.txt
env PATH= ./wish -c 'stat -c %n wutils' > fb5.txt
check "wutils" cat fb5.txt
# wish's own env builtin wins over the applet, like bash's builtin wins over /usr/bin/env;
# the applet route is the direct spawn
env PATH= ./wish -c './wutils env -i ./wutils pwd' > fb6.txt
check "$(pwd)" cat fb6.txt
cd ..

# ------------------------------------------------------------------ report ---
if [ "$fails" -eq 0 ]; then
    echo "r28 replica: all checks green"
else
    echo "r28 replica: $fails failures"
    exit 1
fi
