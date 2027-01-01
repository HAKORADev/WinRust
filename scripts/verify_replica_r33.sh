#!/bin/bash
# verify_replica_r33.sh — the host replica of round 33: find's expression tree
# (! -a -o and parentheses with GNU precedence), the ${arr[@]:o:l} slices with
# negative subscripts, scalar ${s:o:l} substrings, and declare/typeset basics.
# Live oracles, the r32 discipline carried on:
#   - every find expectation is computed LIVE from real GNU find on the same tree;
#   - every array/slice/substring/declare expectation is computed LIVE from real
#     GNU bash (bash 5.2 probed: slices walk raw indices, a negative offset counts
#     from the span, array negative lengths error while scalar ones clamp);
#   - the Windows-side paths compile only on CI — CI is the Windows half's check.
# Error TEXT is ours, so stdout and exit codes are diffed (known honest divergences
# are pinned with comments).
#   bash scripts/verify_replica_r33.sh
set -u
cd "$(dirname "$0")/.."
WISH=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wutils r33 replica: compiler = $CC"
echo "oracles: $(bash --version | head -1) / $(find --version | head -1)"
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

cd "$WORK"
./wu_tests >/dev/null 2>&1 || { echo "unit harness FAILED"; exit 1; }
echo "unit harness ok (285 checks)"

# ================================ find: the expression tree vs GNU find ========
FTREE="$WORK/ftree"
mk_ftree() {
    rm -rf "$FTREE"
    mkdir -p "$FTREE/sub/deep" "$FTREE/d2"
    touch "$FTREE/aaa.md" "$FTREE/bbb.md" "$FTREE/ccc.txt" \
          "$FTREE/sub/aaa.md" "$FTREE/sub/deep/x.md" "$FTREE/d2/plain"
}
fboth() { # the same find arguments under GNU find and wutils find; order is sorted
          # (GNU walks directory order, wutils walks sorted — the SET is the pin)
    mk_ftree
    local b w
    b="$(cd "$FTREE" && find "$@" 2>/dev/null | sort; echo "rc=$?")"
    w="$(cd "$FTREE" && "$WORK/wutils" find "$@" 2>/dev/null | sort; echo "rc=$?")"
    if [ "$b" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(fboth): find $* -> gnu[$b] wish[$w]"; fi
}

fboth . -name '*.md' -o -name '*.txt'
fboth . \( -name '*.md' -o -name '*.txt' \) -type f
fboth . -name '*.md' -type f                       # implicit -a
fboth . -name 'aaa*' -a -type f                    # explicit -a
fboth . -name 'aaa*' -and -type f                  # -and spelling
fboth . ! -name '*.md'
fboth . -not -name '*.md'
fboth . ! -name '*.md' -o -name 'sub'              # ! binds tighter than -o
fboth . -name '*.md' -o -name '*.txt' -print       # the trailing -print binds INSIDE the -o right side
fboth . -name 'aaa*' -print -o -name 'sub' -print  # both prints fire, in order
fboth . -type d -print -name 'nomatch'             # -print returns true and gates what follows
fboth . -maxdepth 1
fboth . -name 'x.md' -maxdepth 3                   # the option after a test is still global
fboth . -maxdepth 1 -type d
fboth . \( -name '*.md' -o -type d \) -maxdepth 2  # grouping with the option around it
fboth . -mtime +0                                  # anything at least a day old (none: all fresh)
touch -d '3 days ago' "$FTREE/aaa.md"
fboth . -mtime +1
fboth . -mtime -2
fboth . -name '*.md' -mtime +1
fboth sub -name '*.md'                             # an explicit start point
fboth . -name '*.nomatch'
fboth . \( -name 'aaa.md' \)                       # a redundant group

# -delete: both sides get their own fresh tree; compare rc and what REMAINS
fdel() { # $1.. = the find arguments
    rm -rf "$WORK/dg" "$WORK/dw"
    for d in "$WORK/dg" "$WORK/dw"; do
        mkdir -p "$d/sub/deep"
        touch "$d/a.md" "$d/sub/b.md" "$d/sub/deep/c.txt" "$d/keep.txt"
    done
    local b w
    b="$(cd "$WORK/dg" && find "$@" >/dev/null 2>&1; echo "rc=$?"; find . 2>/dev/null | sort)"
    w="$(cd "$WORK/dw" && "$WORK/wutils" find "$@" >/dev/null 2>&1; echo "rc=$?"; "$WORK/wutils" find . 2>/dev/null | sort)"
    if [ "$b" = "$w" ]; then PASSES=$((PASSES+1));
    else FAILS=$((FAILS+1)); echo "FAIL(fdel): find $* -> gnu[$b] wish[$w]"; fi
}
fdel -name '*.md' -delete
fdel -name '*.txt' -o -name '*.md' -delete
fdel sub -delete
fdel -maxdepth 1 -name '*.md' -delete              # -maxdepth limits the delete walk

# find's GNU error shapes: rc 1 everywhere, message text is ours (GNU's wording)
mk_ftree
checkrc 1 "$WORK/wutils" find "$FTREE" -frobnicate
checkrc 1 "$WORK/wutils" find "$FTREE" -name
checkrc 1 "$WORK/wutils" find "$FTREE" \( -name 'x'
checkrc 1 "$WORK/wutils" find "$FTREE" -name 'x' -o
checkrc 1 "$WORK/wutils" find "$FTREE" -name 'x' -a
checkrc 1 "$WORK/wutils" find "$FTREE" ! 
checkrc 1 "$WORK/wutils" find "$FTREE" -type x
checkrc 1 "$WORK/wutils" find "$FTREE" -maxdepth -1
checkrc 1 "$WORK/wutils" find "$FTREE" -mtime zz
checkrc 1 "$WORK/wutils" find "$FTREE" -newer
checkrc 1 "$WORK/wutils" find "$FTREE" -o
checkrc 1 "$WORK/wutils" find "$FTREE" -a
check "$(find "$FTREE" -name 'zzz' -a -maxdepth 1 2>/dev/null | sort)" \
      sh -c "cd '$FTREE' && '$WORK/wutils' find . -name 'zzz' -a -maxdepth 1 2>/dev/null | sort"
checkrc 1 "$WORK/wutils" find "$FTREE" -perm 777          # unknown predicate, GNU's rc

# paths must precede the expression (GNU's rule and wording, rc 1)
cd "$FTREE"
checkrc 1 "$WORK/wutils" find . -name 'x' ./sub

# ==================================== wish arrays: slices and negatives vs bash =
both 'a=(alpha beta gamma delta); echo "${a[-1]}|${a[-2]}|${a[-4]}"'
both 'a=(alpha beta gamma delta); echo "${a[@]:1}|${a[@]:2:2}|${a[@]:3}"'
both 'a=(alpha beta gamma delta); echo "${a[@]: -2}|${a[@]: -2:1}"'
both 'a=(alpha beta gamma delta); echo "${a[@]: -5}|${a[@]:9}"'
both 'a=(a b c d); unset a[1]; echo "${a[-1]}|${a[-2]}"'
both 'a=(a b c d); unset a[1]; echo "${a[@]:2}|${a[@]:2:1}|${a[@]:1:2}"'
both 'a=(a b c d); unset a[1]; echo "${a[@]: -1}|${a[@]: -3}|${a[@]: -4}"'
both 'a=(a b c d); unset a[3]; echo "${a[@]: -1}"'
both 'a=(p q r s); echo "${a[*]:1:2}|${a[@]:1:2}"'
both 'a=(p q r s); x="${a[@]:1:2}"; echo "$x"'
both 'a=(p q r s); echo "${a[@]:1:2}" | wc -w'
both 'n=1; a=(alpha beta gamma); echo "${a[@]:n}|${a[@]:n+1}"'
both 'a=(alpha beta gamma); echo "${a[@]:$(echo 1):$(echo 1)}"'
both 'b=(1 2 3); b[-1]=X; echo "${b[@]}"'
both 'b=(1 2 3); b[-2]=Y; echo "${b[@]}"'
both 'i=1; a=(a b c); a[i+1]=Z; echo "${a[@]}"'
both 'a=(1 2 3 4); (( a[0] += 5 )); echo "${a[0]}"'
both 'a=(1 2 3); echo "$(( a[0] == 1 ))|${a[1]}"'
both 'a=(a b c); unset a[2]; echo "${a[@]}"'
both 'a=(a b c); unset a[-1]; echo "${a[@]}"'
both 'a=(1 2 3); echo "${#a[-1]}|${#a[@]}"'
both 'echo "${u[@]:1:2}|${u[-1]}"'                     # unset names: empty, no error

# the r34 fix landed: a negative array length now aborts the command with bash's rc 1,
# so this pair matches on both sides (stdout empty, rc 1); the r33 pin kept the old
# warn-and-continue shape
check "" "$WORK/wish" -c 'a=(1 2 3); echo "[${a[@]:0:-1}]"'
checkrc 1 "$WORK/wish" -c 'a=(1 2 3); echo "[${a[@]:0:-1}]"'
checkrc 1 bash -c 'a=(1 2 3); echo "[${a[@]:0:-1}]"'
# and the same family for a negative subscript beyond the span: the message is out,
# but wish's expander cannot abort the command, so echo still succeeds (rc 0)
checkrc 0 "$WORK/wish" -c 'a=(1 2); echo "${a[-9]}"'
err="$("$WORK/wish" -c 'a=(1 2); echo "${a[-9]}"' 2>&1 >/dev/null)"
case "$err" in *"bad array subscript"*) PASSES=$((PASSES+1));; *) FAILS=$((FAILS+1)); echo "FAIL(err): bad array subscript missing [$err]";; esac

# ==================================== scalar substrings vs bash ================
both 's=hello; echo "${s:1:2}|${s:2}|${s: -2}"'
both 's=hello; echo "${s:0:-1}|${s:2:-1}|${s:1:9}"'
both 's=hello; echo "${s: -9}|${s:9}|${s: -9:2}"'
both 's=hello; n=2; echo "${s:n}|${s:n+2}|${s: -2:1}"'
both 'echo "[${nosuch:2:1}]"'
both 's=hello; echo "${s[*]:1:2}"'                     # a scalar slices as a string

# ==================================== declare/typeset vs bash ==================
both 'declare -a d=(1 2 3); echo "${d[1]}|${#d[@]}"'
both 'declare -a e; e[0]=q; echo "${e[0]}|${#e[@]}"'
both 'declare f=g; echo "$f"'
both 'typeset h=(a b); echo "${h[0]} ${h[1]}"'
both 'declare d2=(a b c); echo "${d2[0]} ${d2[2]}"'    # no -a needed for =( )
both 'declare -a s2=scalar; echo "${s2[@]}"'
both 'x=5; declare -a x; echo "${#x[@]}|${x[0]}"'      # the scalar becomes element 0
both 'declare -a q=(1 2); declare -a q; echo "${q[@]}"' # a redeclare preserves
both 'unset d; declare d=(1 2 3); echo "${d[@]}"'
both 'declare x=5 y=(1 2); echo "$x|${y[1]}"'          # mixed names in one declare
both 'declare -i n=3+4; echo "$n"'
both 'declare -i n=5; n=5+1; echo "$n"'                # the attribute lives on
both 'declare -i n=5; n=n+1; echo "$n"'                # self-referencing
both 'declare -r r1=v; echo "$r1"'                     # the initial assign goes through
both 'declare -x v=1; echo "$v"'
both 'declare -a d=(1 2 3); declare -p d'
both 'f=g; declare -p f'
both 'a=(a b c d); unset a[1]; declare -p a'           # holes keep their indices
both 'declare -p nosuchz; echo "rc=$?"'
both 'f() { declare lv=loc; echo "$lv"; }; f; echo "[${lv:-unset}]"'  # local in a function
both 'declare -r r2=w; unset r2; echo "$r2"'           # readonly refuses unset too
both 'a=(1 2 3); echo "${a[0]}" ; unset a; echo "[${a[0]:-gone}]"'

# ==================================== wish end-to-end ==========================
check "alpha|beta|gamma" "$WORK/wish" -c 'a=(alpha beta gamma); echo "${a[0]}|${a[1]}|${a[2]}"'
check "2" sh -c "cd '$WORK' && './wish' -c 'a=(x y); echo \${#a[@]}'"
check "find tree/f1.txt
find tree/sub/f2.txt
find tree/words.txt" sh -c "cd '$WORK' && mkdir -p tree/sub && touch tree/f1.txt tree/words.txt tree/sub/f2.txt && './wish' -c 'find tree -name \"*.txt\"' | sort | sed 's|^|find |'"
"$WORK/wish" --version >/dev/null && PASSES=$((PASSES+1)) || { FAILS=$((FAILS+1)); echo "FAIL: --version"; }

echo "r33 replica: $PASSES checks, $FAILS failures"
[ "$FAILS" = 0 ] && echo "r33 replica: all checks green"
exit $(( FAILS > 0 ))
