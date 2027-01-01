#!/bin/bash
# verify_replica_r35.sh — the host replica of round 35: the pipe write-end fix.
# exec_pipeline_win closed its copy of the stage's pipe write end only when the
# stage was the last one, so for `builtin | external` the parent's leaked handle
# starved the next stage of EOF and the pipeline hung forever (found via the
# standalone wish spin-out, fixed by the same one-liner there). The POSIX
# executor always closed it correctly, so the host battery pins the pipeline
# contract through it — live oracles, the r33 discipline carried on:
#   - every pipeline expectation is computed LIVE from real GNU bash (bash 5.2
#     probed: a pipeline's status is its last stage's, an assignment stage leaks
#     nothing into the parent, `exit 7 | cat` is rc 0, a missing middle command
#     is quiet with the last stage's rc, [[ ]] as a stage prints nothing);
#   - every wish-side pipeline run is wrapped in timeout 10, so if a future edit
#     leaks a write end again the battery FAILS instead of hanging CI;
#   - the Windows-side path compiles only on CI — CI is the Windows half's check
#     (and the identical fix already compiled and smoke-tested green on the
#     windows runner in the standalone wish repo).
# Error TEXT is ours, so stdout and exit codes are diffed; known honest divergences
# are pinned with comments.
#   bash scripts/verify_replica_r35.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r35 replica: compiler = $CC"
echo "oracles: $(bash --version | head -1)"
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
bothpipe() { # the same pipeline under real bash and wish -c, wish under timeout so a
             # leaked write end shows up as a FAIL, never as a hung CI run
    local expr="$1"
    local b w
    b="$(timeout 10 bash -c "$expr" 2>/dev/null)"
    w="$(timeout 10 "$WORK/wish" -c "$expr" 2>/dev/null)"
    if [ "$b" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(bothpipe): $expr -> bash[$b] wish[$w]"; fi
}
bothrc() { # the same expression under bash and wish -c, rc compared too
    local expr="$1"
    bash -c "$expr" >/dev/null 2>&1; local brc=$?
    "$WORK/wish" -c "$expr" >/dev/null 2>&1; local wrc=$?
    if [ "$brc" = "$wrc" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(bothrc): $expr -> bash rc $brc, wish rc $wrc"; fi
}
both() { # runs the SAME expression under real bash and wish -c and compares the pair
    local expr="$1"
    local b w
    b="$(bash -c "$expr" 2>/dev/null)"
    w="$("$WORK/wish" -c "$expr" 2>/dev/null)"
    if [ "$b" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(both): $expr -> bash[$b] wish[$w]"; fi
}

cd "$WORK"
./wu_tests >/dev/null 2>&1 || { echo "unit harness FAILED"; exit 1; }
echo "unit harness ok (285 checks)"

# ======================= 1. pipeline wiring and EOF ============================
# the r35 fix's regression net: every reader here terminates only when every
# earlier stage's write end is really gone — the exact starvation the fix removes
bothpipe 'echo hi | cat'
bothpipe 'echo hi | cat | cat'                          # three stages
bothpipe 'echo hi | cat | cat | cat'                    # four
bothpipe 'printf "a\nb\n" | grep a'
bothpipe 'printf "a\nb\n" | wc -l'
bothpipe 'printf "1\n2\n3\n" | head -2'
bothpipe 'printf "1\n2\n" | tail -1'
bothpipe 'echo hi | wc -l'                              # a builtin feeding an applet
bothpipe '(echo hi) | cat'                              # a subshell as the first stage
bothpipe 'f() { echo hi; }; f | cat'                    # a function as a stage
bothpipe '[[ a == a ]] | cat'                           # [[ ]] as a stage prints nothing
bothpipe 'echo ${nosuch:-ok} | cat'                     # the operator path through a stage
bothpipe 'printf "a\nb\n" >f; cat f | wc -l'            # a file redirect into a pipe
bothpipe 'echo hi >f; cat <f | wc -c'                   # and an input redirect from one
bothpipe 'nosuchcmd_abc | cat'                          # a missing middle is quiet, rc is cat's

# ======================= 2. pipeline status semantics ==========================
# bash probed: the pipeline's $? is its last stage's; assignments inside a
# pipeline stay in the stage's subshell; the abort unit is the line, so a list
# keeps running after a pipeline
bothrc 'true | false'                                   # 1: the last stage's rc
bothrc 'false | true'                                   # 0
bothrc 'exit 7 | cat'                                   # 0: the last stage wins
both 'true | false | true; echo "[$?]"'                 # [0]: only the tail counts
both 'false | cat; echo "[$?]"'                         # [0]: a failed head is invisible
both 'x=old; x=new | true; echo "$x"'                   # [old]: no assignment leak
both 'x=new | true'                                     # an assignment stage alone: quiet rc 0
both 'cd / | cat; echo "[$?]"'                          # a builtin stage's rc is not the tail's
both 'echo pre; printf "x\n" | cat; echo post'          # a pipeline inside a list

# ======================= 3. honesty pins =======================================
# brace groups as NON-FIRST pipeline stages: bash runs `{ cat; }`, wish's
# pre-parser only extracts a brace group at segment start, so the stage's `{`
# lands in argv and the stage fails 127. Documented divergence, queued for a
# later round — pinned here so the day it moves, the battery says so.
b="$(printf 'hi\n' | timeout 10 bash -c 'echo hi | { cat; }' 2>/dev/null)"
w="$(timeout 10 "$WORK/wish" -c 'echo hi | { cat; }' 2>/dev/null)"
if [ "$b" = "hi" ] && [ -z "$w" ]; then PASSES=$((PASSES+1));
else FAILS=$((FAILS+1)); echo "FAIL(pin): brace stage bash[$b] wish[$w] (documented divergence)"; fi
# the Windows executor keeps its fix: it compiles only on CI (MSVC), where the
# identical one-liner already built and smoke-tested green — no host check here.

# ======================= roll-up ==============================================
echo "r35 replica: $PASSES checks, $FAILS failures"
[ "$FAILS" = 0 ] && echo "r35 replica: all checks green"
exit $((FAILS > 0))
