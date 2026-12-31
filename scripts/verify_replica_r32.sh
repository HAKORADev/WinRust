#!/bin/bash
# verify_replica_r32.sh — the host replica of round 32: wish arrays, the printf applet and
# the ( ) groups in the -E regex engine. Three live oracles, the strongest round yet:
#   - the array expectations are computed LIVE from real GNU bash on this host (the same
#     expressions, the same quoting), so every array diff below is bash's own output;
#   - the regex and printf expectations are computed LIVE from GNU grep/sed and GNU
#     /usr/bin/printf, like round 31's battery;
#   - the Windows-side code paths (the junction ln, _putenvs, the in-process subshell
#     snapshot) compile only on CI — CI is the Windows half's compile check.
# Error TEXT is ours, so stdout and exit codes are diffed (the array section runs the same
# expression under bash and wish and compares the pair).
#   bash scripts/verify_replica_r32.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r32 replica: compiler = $CC"
echo "oracles: $(bash --version | head -1) / $(grep --version | head -1) / $(printf --version | head -1)"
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
both() { # runs the SAME expression under real bash and wish -c and compares the pair
    local expr="$1"
    local b w
    b="$(bash -c "$expr" 2>/dev/null)"
    w="$("$WORK/wish" -c "$expr" 2>/dev/null)"
    if [ "$b" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(both): $expr -> bash[$b] wish[$w]"; fi
}
bothrc() { # the same pair, exit codes only
    local expr="$1"
    bash -c "$expr" >/dev/null 2>&1; local b=$?
    "$WORK/wish" -c "$expr" >/dev/null 2>&1; local w=$?
    if [ "$b" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(bothrc): $expr -> bash rc $b, wish rc $w"; fi
}
wchk() { # a GNU tool pair on the same input: the words before "--" run the GNU oracle
         # (grep/sed/printf as themselves), the words after run our wutils applet
    local -a oracle=() ours=()
    local seen=0 a
    for a in "$@"; do
        if [ "$a" = "--" ]; then seen=1; continue; fi
        if [ "$seen" = 0 ]; then oracle+=("$a"); else ours+=("$a"); fi
    done
    local g w
    g="$("${oracle[@]}" 2>/dev/null)"
    w="$("$WORK"/wutils "${ours[@]}" 2>/dev/null)"
    if [ "$g" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(gnu): ${ours[*]} -> ours[$w], gnu[$g]"; fi
}

echo "--- unit harness ---"
"$WORK/wu_tests" || exit 1

cd "$WORK"
echo "--- wish arrays, every expectation is real bash on the same expression ---"
both 'arr=(a b c); echo "${arr[0]} ${arr[1]} ${arr[2]}"'
both 'arr=(a b c); echo "${#arr[@]}"; echo "${arr[@]}"'
both 'arr=(a b c); echo "${arr[*]}"'
both 'arr=(a b c); for x in "${arr[@]}"; do echo "got:$x"; done'
both 'arr=(a b c); for x in ${arr[@]}; do echo "bare:$x"; done'
both 'arr=("a b" c); echo "${arr[0]}"; for x in "${arr[@]}"; do echo "[$x]"; done'
both 'x="p q"; arr=($x r); echo "${#arr[@]}"; echo "${arr[0]}|${arr[1]}|${arr[2]}"'
both 'arr=(a b c); arr[1]=X; echo "${arr[1]}"'
both 'arr[2]=z; echo "${#arr[@]}"; echo "[${arr[1]}]"'
both 'i=1; arr=(a b c); echo "${arr[i]}"; arr[i]=Q; echo "${arr[1]}"'
both 'i=1; arr=(a b c); echo "${arr[i+1]}"'
both 'arr=(a b c); echo "${#arr[1]}"'
both 'arr=(a b c); echo "${arr[3]}"; echo "len=${#arr[@]}"'
both 'arr=(a); arr+=(b c); echo "${#arr[@]}"; echo "${arr[@]}"'
both 'arr=(ab); arr+=x; echo "${arr[0]}"'
both 'x=ab; x+=cd; echo "$x"'
both 'arr=(); echo "empty:${#arr[@]}"; echo "[${arr[@]}]"'
both 'arr=(a b); unset arr; echo "[${#arr[@]}]"'
both 'arr=(a b c); unset arr[1]; echo "${#arr[@]}"; for x in "${arr[@]}"; do echo "<$x>"; done'
both 'arr=(a b); echo "$arr"'
both 'x=hello; echo "${x[3]}"; echo "${#x[@]}"'
both 'arr=(a b); x=hi; echo "${x[@]} ${x[*]}"'
both 'arr=(3 5); echo $(( arr[0] + arr[1] ))'
both 'arr=(1 2 3); echo $(( arr[arr[0]] ))'
both 'arr=(5); (( arr[0] += 2 )); echo "${arr[0]}"'
both 'arr=(1 2); (( arr[1] = 9 )); echo "${arr[1]}"'
both 'arr=(a b); f() { echo "fn:${#arr[@]} ${arr[1]}"; }; f'
both 'arr=(a); (arr=(z)); echo "${arr[0]}"'
both 'arr=(a); echo "$(arr=(z); echo ${arr[0]})"; echo "${arr[0]}"'
both 'arr=(a b); echo "${arr[@]}" | tr " " "-"'
both 'arr=(a b c); set -- "${arr[@]}"; echo "$#: $*"'
both 'arr=("x;y"); echo "${arr[0]}"'
bothrc 'arr[0]=x; echo ok'
bothrc 'arr=(a b c); echo "${arr[9]}"'
both 'arr=(a b); if [[ "${arr[1]}" == b ]]; then echo yes; fi'
both 'arr=(a b); case "${arr[0]}" in a) echo A;; *) echo other;; esac'
both 'arr=(one two); printf "%s-%s\n" "${arr[@]}" 2>/dev/null || printf "%s\n" "${arr[@]}"'
# the array never reaches the child environment (bash keeps arrays out of env too)
both 'arr=(secret); env | grep -c secret || true'
# a scalar converts to an array and back like bash's single storage slot
both 'v=scalar; v=(arr); echo "${v[0]}"; echo "${#v[@]}"'
both 'arr=(arr); arr=scalar; echo "$arr"; echo "[${#arr[@]}]"'

echo "--- ( ) groups in -E, every expectation is GNU grep/sed on the same input ---"
printf 'abx\nababc\nxac xbc\nababab\ncolor colour\na|b\n' > rgx
wchk grep -Eo '(a|b)c' rgx -- grep -Eo '(a|b)c' rgx
wchk grep -Eo '(ab)+' rgx -- grep -Eo '(ab)+' rgx
wchk grep -Eo '(a|ab)x' rgx -- grep -Eo '(a|ab)x' rgx
wchk grep -Eo '(ab){2,3}' rgx -- grep -Eo '(ab){2,3}' rgx
wchk grep -Eo '((a)b)+' rgx -- grep -Eo '((a)b)+' rgx
wchk grep -Eo 'colou?r' rgx -- grep -Eo 'colou?r' rgx
wchk grep -Eo '(colou?)r' rgx -- grep -Eo '(colou?)r' rgx
wchk grep -Eoc '(ab)+' rgx -- grep -Eoc '(ab)+' rgx
wchk grep -Eo 'a|b' rgx -- grep -Eo 'a|b' rgx
wchk grep -Eo 'x(a|b)y' rgx -- grep -Eo 'x(a|b)y' rgx
checkrc "$(grep -E '(ab' rgx >/dev/null 2>&1; echo $?)" ./wutils grep -E '(ab' rgx   # unmatched ( errors
check "$(grep -Eo 'a)' rgx)" ./wutils grep -Eo 'a)' rgx                             # unmatched ) is literal (GNU)
wchk sed -E 's/(ab)+c/X/' rgx -- sed -E 's/(ab)+c/X/' rgx
wchk sed -E 's/colou?r/R/g' rgx -- sed -E 's/colou?r/R/g' rgx
wchk sed -r 's/(a|b)c/D/g' rgx -- sed -r 's/(a|b)c/D/g' rgx
check "$(sed -E '/(a|b)c/d' rgx)" ./wutils sed -E '/(a|b)c/d' rgx
check "$(sed -E '2s/(ab)+/>/' rgx)" ./wutils sed -E '2s/(ab)+/>/' rgx
check "$(grep -E '(group)' rgx)" ./wutils grep -E '(group)' rgx                      # no group text: no output

echo "--- the printf applet, every expectation is GNU /usr/bin/printf on the same input ---"
wchk /usr/bin/printf 'a %s b\n' x y -- printf 'a %s b\n' x y
wchk /usr/bin/printf '%d\n' 5 6 7 -- printf '%d\n' 5 6 7
wchk /usr/bin/printf '%s|%s\n' only -- printf '%s|%s\n' only
wchk /usr/bin/printf '%5.2s|\n' abcdef -- printf '%5.2s|\n' abcdef
wchk /usr/bin/printf '%b' 'a\tb\n' -- printf '%b' 'a\tb\n'
wchk /usr/bin/printf '%x %o %X\n' 255 8 255 -- printf '%x %o %X\n' 255 8 255
wchk /usr/bin/printf '%c\n' abc -- printf '%c\n' abc
wchk /usr/bin/printf '100%%\n' -- printf '100%%\n'
wchk /usr/bin/printf '%-5s|\n' ab -- printf '%-5s|\n' ab
wchk /usr/bin/printf '%05d\n' 42 -- printf '%05d\n' 42
wchk /usr/bin/printf '%u\n' -1 -- printf '%u\n' -1
wchk /usr/bin/printf '%f\n' 3.5 -- printf '%f\n' 3.5
wchk /usr/bin/printf '%e\n' 1234.5 -- printf '%e\n' 1234.5
wchk /usr/bin/printf '%g\n' 0.00001234 -- printf '%g\n' 0.00001234
wchk /usr/bin/printf '%g\n' 123456 -- printf '%g\n' 123456
wchk /usr/bin/printf '%.2f\n' 3.14159 -- printf '%.2f\n' 3.14159
wchk /usr/bin/printf '%f\n' 3 -- printf '%f\n' 3
wchk /usr/bin/printf '%*d\n' 5 42 -- printf '%*d\n' 5 42
wchk /usr/bin/printf '%*.*f\n' 8 2 3.14159 -- printf '%*.*f\n' 8 2 3.14159
wchk /usr/bin/printf '%+d % d\n' 5 5 -- printf '%+d % d\n' 5 5
wchk /usr/bin/printf '%#x\n' 255 -- printf '%#x\n' 255
wchk /usr/bin/printf '%d\n' 0x10 -- printf '%d\n' 0x10
wchk /usr/bin/printf '%s\n' -- printf '%s\n'
wchk /usr/bin/printf 'noargs' -- printf 'noargs'
wchk /usr/bin/printf '%d' -- printf '%d'           # a missing argument is silent 0, rc 0
wchk /usr/bin/printf '%q\n' 'abc-1_2' -- printf '%q\n' 'abc-1_2'
wchk /usr/bin/printf '%q\n' 'a&b' -- printf '%q\n' 'a&b'
wchk /usr/bin/printf '%q\n' 'a`b' -- printf '%q\n' 'a`b'
wchk /usr/bin/printf '%q\n' "it's" -- printf '%q\n' "it's"
wchk /usr/bin/printf '%q\n' '' -- printf '%q\n' ''
wchk /usr/bin/printf '\x41\0101\n' -- printf '\x41\0101\n'
wchk /usr/bin/printf '%%%%\n' -- printf '%%%%\n'
wchk /usr/bin/printf '%b after\n' 'x\cy' -- printf '%b after\n' 'x\cy'   # \c stops everything
wchk /usr/bin/printf 'a\cb\n' -- printf 'a\cb\n'
wchk /usr/bin/printf '\q\n' -- printf '\q\n'                             # an unknown escape keeps the backslash
wchk /usr/bin/printf 'a%' -- printf 'a%'
checkrc "$(/usr/bin/printf '%d\n' abc >/dev/null 2>&1; echo $?)" ./wutils printf '%d\n' abc
checkrc "$(/usr/bin/printf '%y\n' 1 >/dev/null 2>&1; echo $?)" ./wutils printf '%y\n' 1
checkrc "$(/usr/bin/printf '-x\n' >/dev/null 2>&1; echo $?)" ./wutils printf '-x\n'   # a leading - is still the format

echo "--- wish picks the new surface up end to end ---"
check "a-b-c" ./wish -c 'arr=(a b c); echo "${arr[@]}" | tr " " "-"'
check "3" ./wish -c 'arr=(a b c); echo ${#arr[@]}'
check "abab-" ./wish -c 'printf "ababc\n" | grep -Eo "(ab)+" | tr "\n" "-"'
check "ababab" ./wish -c 'echo ababab | grep -Eo "(ab)+"'
check "00042" ./wish -c 'printf "%05d\n" 42'
check "x y" ./wish -c 'printf "%s %s\n" x y'
check "X" ./wish -c 'echo ababc | sed -E "s/(ab)+c/X/"'
both 'arr=(w1 w2); printf "%s\n" "${arr[@]}" | cat'
checkrc 0 ./wish -c 'arr=(a); unset arr[0]; echo "${#arr[@]}" >/dev/null'

echo
echo "r32 replica: $PASSES checks, $FAILS failures"
[ "$FAILS" = 0 ] && echo "r32 replica: all checks green" || exit 1
