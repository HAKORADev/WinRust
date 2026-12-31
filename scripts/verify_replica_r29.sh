#!/bin/bash
# verify_replica_r29.sh — the host replica of round 29: wish moves to bash syntax.
# Builds the full wish (lex/parse/expand/glob/ctrl/exec/main) and wutils with the host compiler,
# runs the unit harness, then an end-to-end battery: real .sh files exercising compound
# commands, command substitution, functions, arithmetic, [[ ]], heredocs, field splitting,
# the new builtins, .wishrc, wish -c with arguments and the script-entry paths.
#   bash scripts/verify_replica_r29.sh
set -u
cd "$(dirname "$0")/.."
SRC=plugins/winrterminal/wish
WU=plugins/winrterminal/wutils
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
echo "wish r29 replica: compiler = $CC"
$CC -O1 -Wall -Wextra -o "$WORK/wish_tests" \
    "$SRC/wish_util.c" "$SRC/wish_utf.c" "$SRC/wish_lex.c" "$SRC/wish_parse.c" "$SRC/wish_expand.c" \
    "$SRC/wish_glob.c" "$SRC/wish_ctrl.c" "$SRC/wish_exec.c" "$SRC/wish_tests.c" || exit 1
$CC -O1 -Wall -Wextra -o "$WORK/wish" \
    "$SRC/wish_util.c" "$SRC/wish_utf.c" "$SRC/wish_lex.c" "$SRC/wish_parse.c" "$SRC/wish_expand.c" \
    "$SRC/wish_glob.c" "$SRC/wish_ctrl.c" "$SRC/wish_exec.c" "$SRC/wish_main.c" || exit 1
$CC -O2 -Wall -o "$WORK/wutils" \
    "$SRC/wish_util.c" "$SRC/wish_utf.c" \
    "$WU/wu_main.c" "$WU/wu_fs.c" "$WU/wu_text.c" "$WU/wu_wave2.c" "$WU/wu_wave3.c" "$WU/wu_wave4.c" "$WU/wu_wave5.c" || exit 1

cd "$WORK"
./wish_tests || exit 1

fails=0
checks=0
check() { checks=$((checks + 1)); if ! eval "$1"; then fails=$((fails + 1)); echo "FAIL: $1"; fi }
# run_script FILE [args...]: stdout of wish FILE into $OUT, status into $ST
run_script() {
    OUT=$(./wish "$@" 2>/dev/null)
    ST=$?
}
run_err() {
    OUT=$(./wish "$1" 2>&1 >/dev/null)
    ST=$?
}

# ---------------------------------------------------------- if / elif / else ---
cat > t_if.sh << 'EOF'
x=5
if [ "$x" -gt 10 ]; then echo big
elif [ "$x" -gt 3 ]; then echo middle
else echo small
fi
if false; then echo never; fi
echo "after=$?"
EOF
run_script t_if.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "middle
after=0" ] # bash: an if with no branch taken returns 0'

# inline one-liner if, exactly like bash
run() { OUT=$(./wish -c "$1" 2>/dev/null); ST=$?; }
run 'if [ 2 -eq 2 ]; then echo inline-ok; fi'
check '[ "$ST" = 0 ] && [ "$OUT" = inline-ok ]'

# -------------------------------------------------------------------- for ---
cat > t_for.sh << 'EOF'
for fruit in apple banana cherry; do echo "fruit=$fruit"; done
for i in 1 2 3; do printf "%s" "$i"; done
echo
words="one two three"
for w in $words; do echo "w=$w"; done
for a; do echo "pos=$a"; done
EOF
run_script t_for.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "fruit=apple
fruit=banana
fruit=cherry
123
w=one
w=two
w=three" ]'

# ------------------------------------------------------- while / until ---
cat > t_while.sh << 'EOF'
n=0
while [ "$n" -lt 4 ]; do
  n=$((n + 1))
  if [ "$n" = 2 ]; then continue; fi
  if [ "$n" = 4 ]; then break; fi
  echo "n=$n"
done
until [ "$n" -ge 6 ]; do n=$((n+1)); done
echo "end=$n"
EOF
run_script t_while.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "n=1
n=3
end=6" ]'

# ------------------------------------------------------------------- case ---
cat > t_case.sh << 'EOF'
for name in alice bob carol; do
  case "$name" in
    alice|Alicia) echo "first: $name" ;;
    bo*) echo "second: $name" ;;
    *) echo "other: $name" ;;
  esac
done
EOF
run_script t_case.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "first: alice
second: bob
other: carol" ]'

# ------------------------------------------------------- functions / local ---
cat > t_func.sh << 'EOF'
greet() {
  local who="$1"
  local greeting="hello"
  echo "$greeting $who"
  return 0
}
add() {
  echo $(($1 + $2))
}
counter=global
scope() {
  counter=func
}
greet world
echo "sum=$(add 2 3)"
scope
echo "counter=$counter"
greet > /dev/null
echo "greet-rc=$?"
nosuch_fn 2>/dev/null
echo "missing-rc=$?"
EOF
run_script t_func.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "hello world
sum=5
counter=func
greet-rc=0
missing-rc=127" ]'

# ------------------------------------------- command substitution / capture ---
cat > t_subst.sh << 'EOF'
mkdir cdir
cd cdir
touch a.txt b.txt
list=$(ls)
echo "count=$(echo "$list" | wc -l)"
rm a.txt b.txt
cd ..
rmdir cdir
echo "bt: `echo backtick`"
dq="in quotes: $(echo captured)"
echo "$dq"
nested="$(echo "outer $(echo inner)")"
echo "$nested"
EOF
run_script t_subst.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "count=2
bt: backtick
in quotes: captured
outer inner" ]'
check '[ ! -d cdir ]'

# ------------------------------------------------------------- arithmetic ---
cat > t_arith.sh << 'EOF'
x=3
echo "$((x * 4))"
echo "$(( (x + 1) / 2 ))"
y=$((x ** 2))
echo "$y"
((x += 10))
echo "$x"
if (( x == 13 )); then echo "thirteen"; fi
if (( x > 100 )); then echo big; else echo small; fi
EOF
run_script t_arith.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "12
2
9
13
thirteen
small" ]'

# ------------------------------------------------------------ [[ ]] / test ---
cat > t_dbl.sh << 'EOF'
touch exists.txt
if [[ -f exists.txt && -d . ]]; then echo "both true"; fi
if [[ -f missing.txt || -f exists.txt ]]; then echo "or true"; fi
s="hello world"
if [[ "$s" == hello* ]]; then echo "glob match"; fi
if [[ "$s" == "hello world" ]]; then echo "literal match"; fi
if [[ ! -f missing.txt ]]; then echo "negated"; fi
if [[ 5 -lt 10 ]]; then echo "num ok"; fi
[ -f exists.txt ] && echo "test bracket ok"
test -z "" && echo "test empty ok"
EOF
run_script t_dbl.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "both true
or true
glob match
literal match
negated
num ok
test bracket ok
test empty ok" ]'

# ---------------------------------------------------------------- heredocs ---
cat > t_hd.sh << 'EOF'
cat <<END
line one $USER_LIKE
line two
END
cat <<'LIT'
no $expansion here
LIT
cat <<-TABS
	indentation stripped
TABS
EOF
run_script t_hd.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "line one 
line two
no \$expansion here
indentation stripped" ]' # the unset var leaves bash's trailing space

# ------------------------------------------------- field splitting / "$@" ---
cat > t_split.sh << 'EOF'
list="alpha beta gamma"
echo $list
echo "$list"
show() { echo "n=$# first=$1"; }
show "$@"
set -- p1 "p 2" p3
show "$@"
show $@
echo "$*"
echo "$#"
EOF
run_script t_split.sh p1 p2 p3
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "alpha beta gamma
alpha beta gamma
n=3 first=p1
n=3 first=p1
n=4 first=p1
p1 p 2 p3
3" ] # unquoted $@ word-splits "p 2" like bash'

# ------------------------------------------------------ ${} parameter forms ---
cat > t_param.sh << 'EOF'
v="a-b-c"
echo "${v#*-}"
echo "${v##*-}"
echo "${v%-c}"
echo "${v%%-b*}"
echo "len=${#v}"
unset nosuch
echo "def=${nosuch:-fallback}"
echo "or=${nosuch:+never}end"
w="hello"
echo "$w"
EOF
run_script t_param.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "b-c
c
a-b
a
len=5
def=fallback
or=end
hello" ]' # the literal or= text plus the empty alt expansion

# -------------------------------------------------- assignment prefixes ---
cat > t_assign.sh << 'EOF'
FOO=bar
echo "$FOO"
FOO=inline cmd_probe() { true; }
env_probe() { true; }
NAME=one
NAME=two
echo "$NAME"
export EV=exported
echo "$EV"
shift_probe() { true; }
EOF
run_script t_assign.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "bar
two
exported" ]'
run 'A=1 sh -c "echo \$A"'
check '[ "$OUT" = 1 ]' # the prefix reaches the child, the parent's A stays unset
run 'echo "leak=$A"'
check '[ "$OUT" = "leak=" ]'

# ------------------------------------------------------------ set -e / ! ---
cat > t_sete.sh << 'EOF'
set -e
echo before
false || echo rescued
echo after-or
EOF
run_script t_sete.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "before
rescued
after-or" ]'

cat > t_sete2.sh << 'EOF'
set -e
echo one
false
echo never
EOF
run_script t_sete2.sh
check '[ "$ST" = 1 ]'
check '[ "$OUT" = one ]'

run '! false; echo "neg=$?"'
check '[ "$OUT" = "neg=0" ]'
run '! true; echo "neg=$?"'
check '[ "$OUT" = "neg=1" ]'

# ------------------------------------------------------------ subshell ( ) ---
run 'x=outer; (x=inner); echo "$x"'
check '[ "$OUT" = outer ]'
run 'cd /; (cd /tmp; pwd >/dev/null); pwd'
check '[ "$OUT" = / ]'

# ----------------------------------------------------------------- printf ---
run 'printf "%s=%d\n" answer 42'
check '[ "$OUT" = "answer=42" ]'
run 'printf "[%5s][%-5s][%03d]\n" ab ab 7'
check '[ "$OUT" = "[   ab][ab   ][007]" ]'
run 'printf "%x %o %u\n" 255 8 5'
check '[ "$OUT" = "ff 10 5" ]'

# ------------------------------------------------------------------ read ---
printf 'one two   three end\n' | ./wish -c 'read a b c; echo "a=$a b=$b c=$c"' > r.out 2>/dev/null
check '[ "$(cat r.out)" = "a=one b=two c=three end" ]'

# ------------------------------------------------------------------ eval ---
run 'cmd="echo evaluated"; eval "$cmd"'
check '[ "$OUT" = evaluated ]'

# ----------------------------------------------------------------- source ---
cat > lib.sh << 'EOF'
LIB_VAR=sourced
lib_fn() { echo "lib fn $1"; }
EOF
cat > use_lib.sh << 'EOF'
. ./lib.sh
echo "$LIB_VAR"
lib_fn works
EOF
run_script use_lib.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "sourced
lib fn works" ]'

# -------------------------------------------------------------- shift / exit ---
run 'set -- a b c d; shift 2; echo "$1$2$#"'
check '[ "$OUT" = cd2 ]'

cat > t_exit.sh << 'EOF'
echo going
exit 7
echo never
EOF
run_script t_exit.sh
check '[ "$ST" = 7 ]'
check '[ "$OUT" = going ]'

# ------------------------------------------------------------- comments / # ---
cat > t_comment.sh << 'EOF'
# a full-line comment
echo visible # trailing comment
echo "hash in # quotes"
x=#hash
echo "$x"
EOF
run_script t_comment.sh
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "visible
hash in # quotes
#hash" ]'

# ---------------------------------------------------------- echo -e / tilde ---
run 'echo -e "a\tb\nc"'
printf 'a\tb\nc\n' > expected_tab.txt
check '[ "$OUT" = "$(cat expected_tab.txt)" ]' # a literal tab and two lines

run 'echo -n no-newline; echo'
check '[ "$OUT" = no-newline ]'

# --------------------------------------------------------------- globbing ---
mkdir -p gdir
touch gdir/a.c gdir/b.c gdir/readme.txt
run 'cd gdir && echo *.c'
check '[ "$OUT" = "a.c b.c" ]'
run 'cd gdir && for f in *.c; do printf "%s " "$f"; done; echo'
check '[ "$OUT" = "a.c b.c " ]'

# ------------------------------------------------------ positional in scripts ---
cat > t_args.sh << 'EOF'
echo "script=$0 first=$1 count=$#"
for a in "$@"; do echo "arg=$a"; done
EOF
OUT=$(./wish t_args.sh one "two three" 2>/dev/null); ST=$?
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "script=t_args.sh first=one count=2
arg=one
arg=two three" ]'

# ------------------------------------------------------------- wish -c args ---
run2() { OUT=$(./wish -c "$1" NAME VAL1 VAL2 2>/dev/null); ST=$?; }
run2 'echo "$0 $1 $2"; echo $#'
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "NAME VAL1 VAL2
2" ]'

# --------------------------------------------------------------- --version ---
OUT=$(./wish --version 2>/dev/null); ST=$?
check '[ "$ST" = 0 ]'
check 'echo "$OUT" | grep -q "wish 2.0"'
check 'echo "$OUT" | grep -q "not GNU bash"'

# --------------------------------------------------------------- the wishrc ---
mkdir -p fakehome
printf 'WISHRC_LOADED=yes\nalias_probe() { echo "from rc"; }\n' > fakehome/.wishrc
OUT=$(HOME="$WORK/fakehome" ./wish -c 'echo "rc=${WISHRC_LOADED:-not-loaded}"' 2>/dev/null); ST=$?
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "rc=not-loaded" ] # -c is not an interactive shell: no rc, like bash -c'
OUT=$(HOME="$WORK/fakehome" script -qec "./wish" /dev/null << 'REPL_EOF' 2>/dev/null
echo "rc=$WISHRC_LOADED"
alias_probe
exit
REPL_EOF
)
check 'echo "$OUT" | grep -q "rc=yes"'
check 'echo "$OUT" | grep -q "from rc"'

# --------------------------------------------- stdin filter keeps working ---
OUT=$(printf 'echo from-stdin\nx=1\necho "x=$x"\n' | ./wish 2>/dev/null); ST=$?
check '[ "$ST" = 0 ]'
check '[ "$OUT" = "from-stdin
x=1" ]'

# -------------------------------------------------- pipelines and fallback ---
run 'echo hello | grep ell'
check '[ "$OUT" = hello ]'
OUT=$(PATH=/nonexistent ./wish -c 'echo data | grep dat' 2>/dev/null); ST=$?
check '[ "$ST" = 0 ]'
check '[ "$OUT" = data ]' # the applet fallback answers when PATH has nothing

# ------------------------------------------------------- errors look bash-y ---
OUT=$(./wish -c 'nosuchcmd_zz' 2>&1 >/dev/null); ST=$?
check '[ "$ST" = 127 ]'
check 'echo "$OUT" | grep -q "command not found"'
OUT=$(./wish -c 'if true; then echo x' 2>&1 >/dev/null); ST=$?
check '[ "$ST" = 2 ]'
check 'echo "$OUT" | grep -q "unexpected end"'

# ------------------------------------------------------------ status codes ---
run 'true; echo $?'
check '[ "$OUT" = 0 ]'
run 'sh -c "exit 3"; echo $?'
check '[ "$OUT" = 3 ]'
run 'false || echo saved; echo $?'
check '[ "$OUT" = "saved
0" ]'

# ---------------------------------------------------------- wutils regressed ---
OUT=$(./wish -c 'seq 1 5 | tail -n 2' 2>/dev/null)
check '[ "$OUT" = "4
5" ]'

# ------------------------------------------------------------------ summary ---
echo "replica r29: $checks checks, $fails failures"
if [ "$fails" = 0 ]; then
    echo "r29 replica: all checks green"
    exit 0
fi
echo "r29 replica: FAILED ($fails)"
exit 1
