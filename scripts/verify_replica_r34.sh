#!/bin/bash
# verify_replica_r34.sh — the host replica of round 34: the expander error signal
# (${x?msg} and the slice aborts with bash's rc 1, the script-exit rule), the
# double-expansion fix (in-process builtin diagnostics print once), the
# ${@:o:l} positional-parameter slices, and sed's \1..\9 replacement backrefs
# (BRE \(..\) groups now compile; the capture spans come from the engine).
# Live oracles, the r33 discipline carried on:
#   - every expander/slice expectation is computed LIVE from real GNU bash (bash
#     5.2 probed: a negative array/positional length aborts the command rc 1,
#     a slice with non-arithmetic words aborts rc 1, ${x?msg} aborts AND ends a
#     non-interactive script with rc 1, beyond-span offsets stay empty and quiet,
#     ${@:0} includes $0, "${@:-w}" glued to - is the default operator, never a
#     negative offset);
#   - every sed expectation is computed LIVE from real GNU sed on the same input;
#   - the Windows-side paths compile only on CI — CI is the Windows half's check.
# Error TEXT is ours, so stdout and exit codes are diffed; known honest divergences
# are pinned with comments.
#   bash scripts/verify_replica_r34.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r34 replica: compiler = $CC"
echo "oracles: $(bash --version | head -1) / $(sed --version | head -1)"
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
check() { # $1 = expected stdout, $2.. = the command
    local want="$1"; shift
    local got
    got="$("$@" 2>/dev/null)"
    if [ "$got" = "$want" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL: $* -> [$got], want [$want]"; fi
}
checkrc() { # $1 = expected rc, $2.. = the command
    local wantrc="$1"; shift
    "$@" >/dev/null 2>&1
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
bothrc() { # the same expression under bash and wish -c, rc compared too
    local expr="$1"
    bash -c "$expr" >/dev/null 2>&1; local brc=$?
    "$WORK/wish" -c "$expr" >/dev/null 2>&1; local wrc=$?
    if [ "$brc" = "$wrc" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(bothrc): $expr -> bash rc $brc, wish rc $wrc"; fi
}
bothsh() { # the same script file under bash and wish: $0 is the same path for both,
           # so the $0-bearing forms (${@:0}) can pin live
    printf '%s\n' "$1" > "$WORK/bs.sh"
    local b w
    b="$(bash "$WORK/bs.sh" 2>/dev/null)"
    w="$("$WORK/wish" "$WORK/bs.sh" 2>/dev/null)"
    if [ "$b" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(bothsh): $1 -> bash[$b] wish[$w]"; fi
}
bothshrc() { # the script pair's rc compared
    printf '%s\n' "$1" > "$WORK/bs.sh"
    bash "$WORK/bs.sh" >/dev/null 2>&1; local brc=$?
    "$WORK/wish" "$WORK/bs.sh" >/dev/null 2>&1; local wrc=$?
    if [ "$brc" = "$wrc" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(bothshrc): $1 -> bash rc $brc, wish rc $wrc"; fi
}

cd "$WORK"
./wu_tests >/dev/null 2>&1 || { echo "unit harness FAILED"; exit 1; }
echo "unit harness ok (285 checks)"

# ======================= 1. the double-expansion fix ==========================
# the pipeline executor used to expand a builtin's argv twice (the r32 trace:
# `echo "${nosuch"` printed "unsupported" twice); the pre-expanded argv now goes
# straight to the builtin executor, so diagnostics print exactly once
n=$("$WORK/wish" -c 'echo "${nosuch"' 2>&1 >/dev/null | grep -c unsupported)
check "1" echo "$n"
n=$("$WORK/wish" -c 'a=(1 2); echo ${a[@]:1:-1}' 2>&1 >/dev/null | grep -c "substring expression < 0")
check "1" echo "$n"                                    # the abort message prints once, not twice
check "hello" "$WORK/wish" -c 'x=hello; echo $x'       # stdout is untouched by the fix
check "$(printf 'a\nb')" "$WORK/wish" -c 'echo a|tr -d " ";echo b'   # pipelines wire up
check "2" "$WORK/wish" -c 'echo ${nosuch:-2}'          # the operator path still expands once

# ======================= 2. the expander error signal =========================
# bash's rules, probed live: the command with a bad expansion never runs, $? is 1,
# the script keeps its next commands except for ${x?msg}, which ends the script
both 'echo pre; echo ${a[@]:1:-1}; echo post'          # an unset name slices empty: no abort
checkrc 1 "$WORK/wish" -c 'a=(1 2); echo ${a[@]:1:-1}'
checkrc 1 bash -c 'a=(1 2); echo ${a[@]:1:-1}'
check "pre" "$WORK/wish" -c 'echo pre; echo "${nosuch?msg}"; echo post'
checkrc 1 "$WORK/wish" -c 'echo "${nosuch?msg}"'
# the script rule: bash ENDS the script on ? (probed rc 1, nothing after)
printf 'echo pre\necho "${nosuch?msg}"\necho post\n' > s1.sh
check "pre" bash s1.sh
check "pre" "$WORK/wish" s1.sh
checkrc 1 bash s1.sh
checkrc 1 "$WORK/wish" s1.sh
# :? fires on unset AND null; the bare ? only on unset (bash's rule)
bothsh 'x=""; echo pre; echo "${x:?m}"; echo post'     # :? on null aborts the command only
checkrc 1 "$WORK/wish" -c 'x=""; echo "${x:?m}"'
both 'x=""; echo "[${x?m}]"; echo post'                 # set-null: the bare ? is quiet, both sides
check "val" "$WORK/wish" -c 'x=val; echo "${x?m}"'
bothsh 'x=val; echo "[${x?m}]"'                        # set: the value, quiet
# bare ${x-w} / ${x-w} family now parses (only-unset trigger, bash's rule)
both 'echo "[${unsetvar-w}]"'
both 'x=""; echo "[${x-w}]"'
both 'echo "[${unsetvar+w}]"'
both 'x=""; echo "[${x+w}]"'
both 'echo "[${unsetvar:-w}]"'
# slice arithmetic errors abort (bash rc 1; the message TEXT is ours — pinned shape)
checkrc 1 "$WORK/wish" -c 'a=(1 2); echo ${a[@]:x+}'
checkrc 1 bash -c 'a=(1 2); echo ${a[@]:x+}'
# the scalar end-below-0 abort (bash probed rc 1)
checkrc 1 "$WORK/wish" -c 's=abc; echo ${s:1:-4}'
bothrc 's=abc; echo ${s:1:-4}'                          # last command aborting: rc 1 both sides
bothsh 's=abc; echo pre; echo ${s:1:-4}; echo post'    # the end-below-0 abort, script continues
checkrc 0 "$WORK/wish" -c 's=abc; echo ${s:1:-2}'      # end == start clamps quietly
checkrc 0 bash -c 's=abc; echo ${s:1:-2}'
# beyond-span offsets stay empty and quiet on both sides (bash probed rc 0)
both 'a=(x y); echo "[${a[@]:5:2}]|post"'
both 'a=(x y); echo "[${a[@]: -5:1}]|post"'
checkrc 0 "$WORK/wish" -c 'a=(x y); echo "${a[@]:5:2}"'
checkrc 0 bash -c 'a=(x y); echo "${a[@]:5:2}"'
# the $? of an aborted command is 1 and the next command runs (script shape)
printf 'a=(1 2)\necho ${a[@]:0:-2}\necho done\n' > s2.sh
check "done" "$WORK/wish" s2.sh
check "done" bash s2.sh
checkrc 0 "$WORK/wish" s2.sh
checkrc 0 bash s2.sh
# the command-abort flag resets between commands
bothrc 'echo ${a[@]:0:-2}; echo ok'                     # an UNSET name slices quiet (bash probed)
checkrc 1 "$WORK/wish" -c 's=""; echo ${s:0:-2}; echo ok'   # SET-but-null: the abort (bash probed)
checkrc 1 bash -c 's=""; echo ${s:0:-2}; echo ok'
checkrc 0 "$WORK/wish" -c 'echo ${a[@]:0:-2}; echo rcprobe' # unset stays quiet in wish too
# a [[ ]] with a hard error aborts rc 1 too
checkrc 1 "$WORK/wish" -c 'a=(1 2); [[ ${a[@]:1:-1} == x ]]'
checkrc 1 bash -c 'a=(1 2); [[ ${a[@]:1:-1} == x ]]'

# ======================= 3. ${@:o:l} positional slices ========================
# the raw walk is [$0, $1, ..]: offset 0 starts at $0 (bash probed)
bothsh 'set -- a b c; echo "[${@:0}]|[${@:1:2}]|[${@:3}]"'
bothsh 'set -- a b c; echo "[${@:0:1}]|[${*:4-1}]|[${@:2}]"'
both 'set -- a b c; echo "[${@: -1}]|[${@: -2:1}]"'     # negative offsets from the span
both 'set -- a b c; echo "[${@:5:1}]|post"'             # beyond span: empty, quiet
bothsh 'echo "[${@:0:1}]|[${*:0}]"'                     # no args: $0 alone
bothsh 'set -- "" x; echo "[${@:1}]|[${#@}]|[${#*}]"'   # empty args occupy the walk; ${#@} is $#
both 'set -- a b c; printf "[%s]" "${@:2:2}"; echo'     # "${@:o:l}" one field per element
both 'set -- a b c; printf "[%s]" "${*:2:2}"; echo'     # ${*:o:l} joins, then splits
bothrc 'set -- a b c; echo ${@:1:-1}'                   # negative length aborts rc 1
checkrc 1 "$WORK/wish" -c 'set -- a b; echo ${@:1:-1}'
checkrc 1 bash -c 'set -- a b; echo ${@:1:-1}'
both 'set -- a b c; echo "[${@:3:1}]|[${@:9}]"'
# the r33 lesson lives in code now: a ':' glued onto an operator is the operator
both 'set -- a b c; echo "[${@:-1}]|[${@:+1}]"'
both 'a=(x y); echo "[${a[@]:-1}]|[${a[@]:+1}]"'
both 'a=(); echo "[${a[@]:-def}]|[${a[@]:+def}]"'
both 'a=(""); echo "[${a[@]:-def}]|[${a[@]:+def}]"'     # an only-empty array is null, bash probed
both 'a=(x y); printf "[%s]" "${a[@]:-1}"; echo'        # nonempty: one field per element in dquote
bothsh 'set -- a b c; echo "[${@:=z}]|"'               # the value when positionals exist
bothshrc 'echo "[${@:=z}]"'                            # null $@: bash's assign error, rc 1 (probed)
bothsh 'set -- a b c; echo "[${@:?m}]|[post]"'          # :? nonempty is the value
bothshrc 'echo "${@:?m}"'                               # null $@: the ? abort ends the script

# ======================= 4. sed \1..\9 replacement backrefs ===================
sin="$WORK/sed_in"
printf 'ab a1b2 aXbXc yy\n' > "$sin"
sdiff() { # $1 = extra sed flags ("" for none), $2 = the sed script; GNU and wutils must agree
    local flags="${1:-}"
    local script="$2"
    local g w
    g="$(sed $flags "$script" "$sin")"
    w="$("$WORK/wutils" sed $flags "$script" "$sin")"
    if [ "$g" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(sed): $flags $script -> GNU[$g] wish[$w]"; fi
}
sdiff "" 's/\(a\)\(b\)/\2\1/'
sdiff "" 's/\([a-z]\)\([0-9]\)/\2\1/g'
sdiff "" 's/\(\([a-z]\)\([0-9]\)\)/<\2\3>/'                # nested groups number by encounter order
sdiff "" 's/\(a\)\([0-9]\)/\1-\2/gi'
sdiff -E 's/(a)(b)/\2\1/'
sdiff -E 's/([a-z])X([a-z])/\2-\1/g'
sdiff -E 's/(x)?(y)/[\1\2]/g'                          # an unset group expands empty (GNU probed)
sdiff "" 's/b/\0\0/'                                      # \0 is the whole match, GNU's rule
sdiff "" 's/a1/&-\1/'                                     # & and \1 in one replacement
sdiff "" 's/yy/Y\&Y/'
sdiff -E 's/(a|ab)x/<\1>/g'                            # alternation inside a group, leftmost-longest
# GNU's invalid-reference refusal: the exact message shape, rc 1, nothing runs
sed 's/x/\1/' "$sin" >/dev/null 2>/dev/null; grc=$?
"$WORK/wutils" sed 's/x/\1/' "$sin" >/dev/null 2>/dev/null; wrc=$?
[ "$grc" = "$wrc" ] && [ "$grc" = "1" ] && PASSES=$((PASSES+1)) || { FAILS=$((FAILS+1)); echo "FAIL(rc): invalid-ref rc GNU[$grc] wish[$wrc]"; }
gerr="$(sed 's/x/\1/' "$sin" 2>&1 >/dev/null)"
werr="$("$WORK/wutils" sed 's/x/\1/' "$sin" 2>&1 >/dev/null)"
case "$werr" in
    *"invalid reference \1 on \`s' command's RHS"*) PASSES=$((PASSES+1));;
    *) FAILS=$((FAILS+1)); echo "FAIL(text): invalid-ref message [$werr]";;
esac
# the char offset anchors on the closing delimiter: both must print the same number
gchar="$(sed 's/x/\1/' "$sin" 2>&1 >/dev/null | sed -n 's/.*char \([0-9]*\):.*/\1/p')"
wchar="$("$WORK/wutils" sed 's/x/\1/' "$sin" 2>&1 >/dev/null | sed -n 's/.*char \([0-9]*\):.*/\1/p')"
if [ -n "$gchar" ] && [ "$gchar" = "$wchar" ]; then PASSES=$((PASSES+1));
else FAILS=$((FAILS+1)); echo "FAIL(char): invalid-ref char GNU[$gchar] wish[$wchar]"; fi
check "" "$WORK/wutils" sed 's/x/\1/' "$sin"            # refused before any input is read
# honesty pin: pattern-side \1 backrefs are NOT in the engine (GNU matches abab->X)
g="$(printf 'abab\n' | sed 's/\(ab\)\1/X/')"
w="$(printf 'abab\n' | "$WORK/wutils" sed 's/\(ab\)\1/X/')"
if [ "$g" = "X" ] && [ "$w" = "abab" ]; then PASSES=$((PASSES+1));
else FAILS=$((FAILS+1)); echo "FAIL(pin): pattern-side backref GNU[$g] wish[$w] (documented divergence)"; fi
# BRE \( groups now WORK for grep too (the engine change is shared)
g="$(printf 'abab\n' | grep -c '\(ab\)')"
w="$(printf 'abab\n' | "$WORK/wutils" grep -c '\(ab\)')"
check "$g" echo "$w"
# sed -i keeps working with the new engine (r31 pin)
printf 'a1b2\n' > "$WORK/f.txt"
"$WORK/wutils" sed -i 's/\([a-z]\)\([0-9]\)/\2\1/' "$WORK/f.txt"
check "1ab2" cat "$WORK/f.txt"

# ======================= roll-up ==============================================
echo "r34 replica: $PASSES checks, $FAILS failures"
[ "$FAILS" = 0 ] && echo "r34 replica: all checks green"
exit $((FAILS > 0))
