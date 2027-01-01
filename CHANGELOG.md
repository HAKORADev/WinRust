# WinRust patch log

WinRust moves in patches, not versions: every fix lands as a patch, and every change of a patch is
written down here while it is made, so the record and the code cannot drift apart. The newest patch
is on top.

## Patch 2 — started 2026-12-23 (branch `patch-2`)

Focus: the explorer's search bar and toolbar states first, then the Tinkers tools, the task
manager's numbers and controls, and the settings fixes from the test report. One line per change;
every change of this patch is listed as it lands.

### wutils round 35 — the pipeline write-end fix

- **the pipe write-end fix** (wish_exec.c): `exec_pipeline_win` closed its copy of a
  stage's pipe write end only when the stage was the LAST one, so for
  `builtin | external` the parent kept the write end alive after the writer stage
  exited — the reader never saw EOF and the pipeline hung forever (found by the
  standalone wish spin-out's CI smoke test, fixed there first; WinRust's bundled
  copy had the identical bug at the identical line). The close is now unconditional
  for every stage that owns the write end, exactly like the POSIX executor, which
  always did this right (`if (!last) close(pfd[1])`). Battery: verify_replica_r35.sh
  pins the pipeline contract live against bash 5.2 through the POSIX executor —
  wiring and EOF (15 probes, wish side under timeout so a future leak FAILS instead
  of hanging CI), status semantics (the tail's rc wins, `exit 7 | cat` is 0, an
  assignment stage leaks nothing, a missing middle command is quiet), and one
  honesty pin: brace groups as NON-first pipeline stages still run 127 wish-side
  (the pre-parser only extracts them at segment start; queued for a later round).

### wutils round 34 — the expander error signal, positional slices, and sed backrefs

- **the double-expansion fix** (wish_exec.c): the pipeline executor expanded a plain
  builtin's argv, then `run_builtin` expanded it AGAIN — stdout was right but expander
  diagnostics printed twice (the r32 trace: `echo "${nosuch"` printed "unsupported"
  twice). The pre-expanded argv now goes straight to `run_builtin_argv` at both call
  sites (the plain-builtin stage and `run_in_process`, which also keeps its
  redirections), so diagnostics print exactly once.
- **the expander error signal** (wish.h / wish_expand.c / wish_exec.c / wish_ctrl.c /
  wish_main.c): a hard expansion error no longer warns-and-continues. `${x?msg}` and
  `${x:?msg}` on their trigger conditions, a negative slice length that would actually
  read (arrays, positional parameters), a scalar substring whose end lands below 0
  while the parameter is SET, and slice words that are not arithmetic all ABORT the
  command with rc 1 — the message lands on stderr, the expansion yields nothing, and
  the executor skips the command (`expand_argv` resets the flag per pipeline, checks
  it after every word and hands NULL back). Probed against bash 5.2, including its
  quirks: the abort unit is the whole LINE (one line stops, the next line runs), a
  bare `?` never fires on a set-but-null parameter, an UNSET name slices quiet where
  a SET-but-null one aborts, and beyond-span offsets stay empty on both sides.
  `${x?msg}` (both forms) additionally ENDS a non-interactive script with rc 1 like
  bash (the chunk loop polls the pending flag; interactive prompts keep going).
  The bare `${x-w} ${x=w} ${x+w} ${x?w}` forms now parse too (unset-only triggers).
  [[ ]] and case check the flag and abort rc 1; the r33 divergence pins
  (`${a[@]:0:-1}` rc 0 wish-side) are updated to the now-matching behavior.
- **${@:o:l} positional-parameter slices** (wish_expand.c): the walk is
  [$0, $1, .. $N] raw — offset 0 starts at $0 (bash: "${@:0}" is the script name plus
  every argument), a negative offset counts from that span, beyond-span is empty and
  quiet, a negative length aborts, `"${@:o:l}"` in double quotes emits one field per
  element and bare (or `${*:o:l}`) joins like $*. Arithmetic offsets work
  (`${*:4-1}`); `${#@}`/`${#*}` are now $# (the count, not the join length).
- **the `:`-glued operator rule from the r33 lesson is code now**: a ':' glued straight
  onto `- = + ?` is bash's operator, never a negative offset — `${a[@]:-1}` and
  `${@:-1}` are the default operators. On arrays and @ the operators see the $@ view
  (bash probed: `a=(x y); ${a[@]:-1}` is "x y", `a=()` gives the default word);
  `${@:=z}` with positionals is the value, and on a NULL $@ it is bash's
  "$@: cannot assign in this way" error; `${a[@]:?m}` / `${@:?m}` fire the ? abort on
  null, `${a[@]:=z}` on an empty array is bash's "bad array subscript".
- **sed \1..\9 replacement backrefs** (wu_text.c + wu_wave2.c): the shared engine
  gained BRE `\( \)` capture groups (round 32 gave the -E engine `( )`; the old
  literal-`\(` behaviour is gone, which also makes `grep '\(ab\)'` GNU-correct) and a
  capture-recovery pass — the bitset engine knows THAT a match exists and how long it
  is, so after it pins the overall span a small backtracking matcher re-walks the
  winning branch with the end pinned and records each group's span (the last
  application of a repeated group wins, glibc's rule; greedy-first, first alternation
  that lets the whole match complete). `wu_rx_search_caps` exposes the spans and
  `wu_rx_count_groups` the group count; sed's replacement speaks `&`, `\0` (the whole
  match, GNU's rule) and `\1..\9`, an unset group expands empty, and a `\N` past the
  group count is GNU's refusal before any input is read —
  "sed: -e expression #1, char N: invalid reference \N on `s' command's RHS", rc 1,
  char anchored on the closing delimiter, char-for-char on the GNU probes. sed's
  script compile errors moved to GNU's exit 1 (the r27 rc-2 pins updated with
  comments). Honest scope: pattern-side backrefs (`\1` INSIDE the regex) stay out of
  the engine; the arith parser no longer accepts a missing operand (`$(( x+ ))` was a
  silent 0, now "unexpected end of arithmetic" like bash's syntax error).
- **gates**: the unit harness stays at 285 checks; **verify_replica_r34.sh** (new, 84
  checks, live bash and live GNU-sed oracles, script-file pairs for the $0-bearing
  forms); r25-r33 all green (r27's two sed rc-2 pins moved to GNU's rc 1 with
  comments; r33's `${a[@]:0:-1}` divergence pin is now a matching pair);
  ASan/UBSan/LSan clean over the 15 new error/slice/backref flows; zh-TW 0 errors (no
  new UI strings); clippy -D warnings green on both gates. wish's honest-notes help
  text covers the abort semantics and the slices; wutils' usage text covers the sed
  refs and find's tree (the stale "no -o, no ( )" line is gone).

### wutils round 33 — find's expression tree, array slices, and declare/typeset

- **find grew a real expression tree** (wu_wave2.c): the flat ANDed predicate struct is
  gone; `-name -iname -type -mtime -newer` are tests, `-print -delete` are actions, and
  `!` `-a`/`-and` `-o`/`-or` plus `( )` grouping parse with GNU's precedence (`!` over
  `-a` over `-o`, adjacent terms join with an implicit `-a`). Evaluation is GNU's
  left-to-right short-circuit per file, and actions fire in order and return their
  success — `-print` and `-delete` gate what follows them, `find . -name '*.md' -o -name
  '*.txt' -print` prints only the txt side (the trailing `-print` binds inside the `-o`
  right operand), and with no action anywhere the whole tree is wrapped as
  `( expr ) -a -print`. `-maxdepth` is the global option GNU accepts anywhere in the
  expression (after tests too). `-delete` anywhere makes the walk depth-first
  (children before their directory) and suppresses the implicit wrap; the literal `.`
  start point is never deleted, silently, like GNU; delete failures report
  `find: cannot delete 'P': reason` with the real errno text (the Windows wrappers
  now map GetLastError to errno) and keep walking. Parse errors carry GNU's wording
  and exit 1 (`unknown predicate`, `missing argument to`, the expecting-`)'` message,
  `you have too many ')'`, `expected an expression after '-o'/'-a'/'!'`, the
  binary-operator-with-nothing-before-it shape, and `paths must precede expression`) —
  the old rc 2 is GNU's rc 1 now. The r33 battery diffs every expression LIVE against
  real GNU find on the same tree (output sorted both sides; GNU walks directory order,
  wutils walks sorted).
- **`${arr[@]:o:l}` slices and negative subscripts** (wish_expand.c/ctrl): the slice
  walks RAW indices — holes print nothing but still occupy the walk — a negative offset
  counts from the span (one greater than the highest SET index; holes at the top lower
  it), a negative offset beyond the span is empty without error, and a negative length
  is bash's `N: substring expression < 0` error for arrays. `arr[-1]` reads from the
  end everywhere (subscripts, `${#arr[-1]}`, `(( arr[-1] += 2 ))`, `arr[-1]=v`,
  `unset arr[-1]`), with beyond-the-span reads erroring `NAME: bad array subscript`
  like bash. Offsets and lengths are arithmetic (`${a[@]:n}`, `${a[@]:n+1}`,
  `${a[@]:$(echo 1)}`); `"${a[@]:o:l}"` yields one field per element; `${a[*]:o:l}`
  joins; a scalar name slices as a string (bash's `${s[*]:1:2}` rule).
- **scalar `${s:o:l}` substrings**: a negative offset counts from the end (beyond the
  length → empty, no error), a negative length takes the text up to |len| from the end
  (an end below 0 is the error), lengths clamp, and the offset/length evaluate
  arithmetically. `${a[N]:-default}` and `${a[N]:o:l}` run on the element value; the
  other operator forms on a single element stay honest rejections.
- **declare/typeset basics** (wish_ctrl.c): `-a` marks or converts (a scalar becomes
  element 0, a re-declare preserves, `declare x=(a b)` arrays without `-a` like bash),
  plain assigns, `-i` integer (the value re-evaluates arithmetically on every later
  assignment, self-references included), `-r` readonly (every write and unset refuses
  with `readonly variable` / `cannot unset`, the initial assign still lands, a refused
  plain assignment is rc 1), `-x` plain export, `-p` prints `declare -- n="v"` /
  `declare -i n="7"` / `declare -a a=([0]="x" [2]="c")` (holes keep their indices) with
  `not found` rc 1 for unknown names; `typeset` is the same builtin. Inside a function
  a scalar declare is frame-local like bash's. The help text covers the new forms and
  stays honest about the subset.
- **two battery-pinned divergences, stated not hidden**: bash aborts the whole command
  when an array slice gets a negative length or a subscript reads beyond the span (rc
  1) — wish's expander cannot abort a command, so it warns on stderr, yields an empty
  expansion and the command still runs (rc 0); and bash treats a non-numeric array
  element in `(( ))` as an error while wish coerces it to 0 (the r32 arithmetic
  behaviour).
- **gates**: the unit harness stays at 285 checks; **verify_replica_r33.sh** (new, 100
  checks: 22 live GNU-find expression diffs + 4 live delete diffs, 14 GNU-shaped error
  rcs, 25 live-bash array/slice pairs, 6 scalar-substring pairs, 21 declare pairs,
  divergence pins, wish end-to-end); r25-r32 all green (r26's `ls -l` shape pin lost
  its hard-coded 2026 — the clock rolled into 2027; r27's `-perm` pin moved to GNU's
  rc 1); ASan/UBSan/LSan clean over the new find, slice, declare and error flows;
  zh-TW 0 errors; clippy `-D warnings` green on both gates.

### wutils round 32 — wish arrays, the printf applet, and ( ) groups in -E

- **wish arrays** (patch 2, round 32): the biggest missing bash chunk is in. `arr=(a b c)`
  creates/replaces (elements expand and field-split per word, quoted stay whole),
  `arr+=(x y)` appends elements, `arr+=x` appends to element 0 (a scalar `x+=cd` appends
  too, both bash rules), `arr[i]=v` sets one element, `arr=()` makes an empty one, `unset
  arr` drops it and `unset arr[i]` clears one slot. Reads: `${arr[i]}`, `${arr[@]}`,
  `${arr[*]}`, `${#arr[@]}`, `${#arr[i]}` and bare `$arr` (element 0). Subscripts are
  arithmetic everywhere — `${arr[i+1]}`, `${arr[$i]}`, `(( arr[0] += 2 ))` and
  `$(( arr[0] + arr[1] ))` all work. Storage is a shell-side table (never in the child
  environment, like bash), dense with unset holes; subshells snapshot/rollback it, so
  `(arr=(z))` and `$(arr=(z); ...)` cannot leak. The r32 battery diffs every expression
  LIVE against real bash on the host.
- **the printf applet** (wu_wave5.c, 41 applets now): the /usr/bin/printf shape — the
  format repeats over the arguments, missing arguments are empty/0 (rc stays 0), escapes
  `\n \t \0NNN \xHH` and `\c` stop, `%b` re-escapes its argument, `%q` shell-quotes
  (GNU's bare/double/single algorithm), and the `%d %i %u %o %x %X %f %e %g %s %c`
  conversions take the `- + 0 space #` flags, width, precision and `*`. A non-numeric
  argument warns and yields 0 with exit 1; an invalid conversion warns and stops. Every
  expectation in the battery is GNU's own output, computed live.
- **( ) groups in the -E regex engine**: grep and sed (which also gained `-E`/`-r`) now
  compile groups with nesting, `|` inside groups and `{m,n}` on a group. The matcher was
  rewritten as a position-set fold (every node maps a set of reachable offsets; groups
  recurse over their alternation branches), which keeps GNU's leftmost-longest exact and
  makes `(a|ab)x` on "abx" print "abx". An unmatched `)` stays a literal (GNU's rule); an
  unmatched `(` errors. BRE parens stay literals.
- **two pre-existing shell gaps the new bash-live battery exposed, fixed**: `(( x += 2 ));
  echo more` swallowed the rest of the line (the `((` executor returned without running
  the tail), and `x=5; f(){ ...; }` failed because a function definition was only
  recognised at the start of a chunk — `name() {` is now a compound opener anywhere a
  command can start.
- **two latent correctness bugs fixed along the way**: scan_group/scan_word_to_brace
  dropped the closer when reconstructing a nested `$(...)`/`${...}` inside a command
  substitution (so `echo "$(echo ${x})"` failed with "unexpected end of input" since the
  r29 API landed), and `local name=value` rejected the value part as a bad name.
- Gates: wutils unit harness 285 checks (a full group-pin block), the new
  `verify_replica_r32.sh` with 106 checks (arrays vs live bash, groups vs live GNU
  grep/sed, printf vs live /usr/bin/printf), r25-r31 all green (their build lines gained
  wu_wave5.c), ASan/LSan clean over the success and error flows, zh-TW 0 errors, clippy
  `-D warnings` green on plugin-launcher and winrterminal.

### wutils round 31 — grep -o, sed -i, sort -t, and the ln junction fallback

- **grep -o** (patch 2, round 31): prints each match on its own line with the usual
  prefix/`-n` decoration. Probed against GNU on the host: `-c` still counts LINES with `-o`
  (not matches); a line whose only matches are empty still counts as matched (`-o 'a*'` on
  "bbb" is rc 0 and `-c` gives 1) but prints nothing; `-w` counts only word-bounded matches;
  `-v` selects lines first and then `-o` prints matches within them (normally none); `-c`,
  `-q` and `-l` suppress the match printing as usual.
- **the alternation engine now speaks GNU's leftmost-longest**: with `-E`, the earliest
  start wins and the longest branch match at that start wins — so `-o 'a|ab'` on "ab"
  prints "ab" where the old branch-ordered engine printed "a". grep and sed share the same
  engine, so every regex call benefits. The engine also stopped reading one byte past a
  string when a search started at an offset beyond it (a latent bug since the search API
  landed; the new unit pin `"b"` from=5 on "abcb" caught it under ASan).
- **sed -i[SUFFIX]**: rewrites each operand in place through a temp file in the same
  directory plus a rename; `-i.bak` keeps a backup of the original bytes. GNU probed and
  matched: line numbers restart per file, the last `-i` wins, a missing trailing newline
  survives (on stdout too — `p` always ends its own copy in `\n`, only the cycle-end print
  honours the missing newline), permissions are kept (POSIX mode bits), `-` is not stdin
  under `-i`, an unreadable operand is exit 2 (the remaining operands still run, on the
  stdout path too), and no operands at all is exit 4 with "no input files".
- **sort -t C**: fields split on single occurrences of one separator — keys still run to
  the end of the line (`-k2` on "a:b:c" is "b:c", confirmed with GNU `sort --debug`), `-k1`
  sorts as the whole line (GNU's whole-line key optimisation), fewer fields sort with an
  empty key, and a multi-character or empty `-t` argument is rejected (GNU's "multi-
  character tab" / "empty tab", exit 2). sort also gained GNU's flag/operand permutation
  (`sort f1 -k2` works) and now aborts on the first unreadable input with no output and
  exit 2, like GNU. The key extraction lives in the pure `wu_sort_key_ex`, pinned by the
  unit harness.
- **ln -s falls back to a directory junction on stock Windows**: when CreateSymbolicLinkW
  fails (no symlink privilege) and the target is an existing directory, `ln -s` builds a
  junction with FSCTL_SET_REPARSE_POINT (the mount-point buffer written byte for byte with
  the SubstituteName NUL-included length rule) — no privilege needed, and readlink decodes
  it like wave 4 already does. The POSIX symlink branch is host-tested; the junction path
  is compile-checked on CI.
- **Gates**: the unit harness grew to 252 checks (leftmost-longest alternation, sort key
  starts), `verify_replica_r31.sh` runs 77 end-to-end checks whose expectations are computed
  live from the host's real GNU grep/sed/sort, and r25-r30 all stay green. ASan/LSan clean
  over the success and error flows.

### wutils round 30 — coreutils wave 4, the by-use extras

- **wutils grows from 36 to 40 applets** (patch 2, round 30): `xargs realpath readlink tac`
  join the busybox table, and wish's exec fallback picks them up through the shared applet
  table with no changes on its side. Honest scope printed in wutils' usage, verified
  byte-for-byte against GNU coreutils 9.7 on the host (the expectations in the new
  `verify_replica_r30.sh` are GNU's own output).
- **xargs**: builds command lines from stdin items — the default splits on whitespace runs
  without quote processing, `-0`/`-d C` take exact items, `-n N` caps items per invocation,
  `-I STR` substitutes per trimmed line, `-r` skips an empty run, `-t` traces to stderr, and
  with no command the items are echoed (GNU defaults to /bin/echo). Child exits 1-125 map to
  123; a child's own 126/127 stops the run and is returned. The spawned child's argv[0] is
  the command itself (execvp convention — the first draft shifted every argument by one and
  the GNU diff caught it).
- **realpath**: canonicalizes paths — default requires every component but the last to exist
  (GNU's readlink -f rule), `-e` requires all, `-m` checks nothing. POSIX follows symlinks
  through realpath(3); Windows makes the path absolute and resolves . and .. but does not
  follow symlinks (rare and privileged on stock Windows — use readlink for a link's target)
  and rejects drive-relative operands like `C:file` instead of guessing that drive's own
  current directory.
- **readlink**: prints a symlink's or junction's target — POSIX uses readlink(2); Windows
  opens the reparse point and decodes it (IO_REPARSE_TAG_SYMLINK / MOUNT_POINT, print name
  first, a `\??\` substitute-name device prefix stripped). `-f` canonicalizes like realpath's
  default, `-n` omits the trailing newline but only for a single operand (GNU's rule).
  Failures are silent with rc=1, exactly like GNU readlink.
- **tac**: reverses records — the default separator is a newline placed after each record,
  `-s SEP` names a fixed-string separator (newlines stay ordinary bytes), `-b` attaches the
  separator before the record so unterminated text reverses cleanly, and `-r` (regex
  separators) is rejected rather than mis-read. GNU reverses each file's records separately
  in multi-file runs, and so does ours.
- **wc -m**: counts UTF-8 code points through a new step decoder (complete sequences count
  one; invalid or truncated sequences count ZERO — probed against GNU 9.7, whose
  `printf '\xff' | wc -m` is 0). The column order is GNU's (lines words chars bytes), and the
  column WIDTH now follows GNU's compute_number_width: bare numbers when there are no file
  operands or exactly one file with exactly one column, otherwise the digits of the summed
  regular-file sizes, floored at 7 when any successfully statted operand is not a regular
  file — so `wc f` pads like GNU and `wc - f` pads to 7 while a lone stdin column stays bare.
- **head/tail -q/-v**: `-q` suppresses the `==> file <==` headers, `-v` forces them (also for
  stdin as `==> standard input <==`), the last of -q/-v wins, and both tools now permute
  options like GNU (`head f1 -n2` works) instead of stopping at the first operand. wc
  permutes too.
- **Wave-4 latent fix**: env's Windows spawn passed GetEnvironmentStringsW's sequential block
  where `_wspawnvpe` wants an array of pointers to environment strings (CreateProcess's
  format, not the CRT's — the child would have read pointer garbage). xargs' Windows spawn
  builds the proper array; env now does too.
- **Gates**: the new unit harness pins the path normalizer (POSIX and Windows flavours,
  including UNC shares and the drive-relative rejection), xargs' whitespace splitter and the
  UTF-8 counter (227 checks); `verify_replica_r30.sh` adds 84 end-to-end checks whose
  expectations were diffed against GNU on the host. All prior batteries stay green (r25 95,
  r26/r27/r28 195 each, r29 177+76) after their build lines gained `wu_wave4.c` and their
  pins moved to the GNU-accurate wc output shape.

### wish round 29 — bash syntax, .sh files, wishrc, PATH, icon

- **wish moves to bash syntax** (patch 2, R — round 29): the shell gained the compound-command
  layer it was missing, so real .sh scripts run the way they do under bash. New: `if/then/elif/
  else/fi`, `for [in ...]; do ...; done` (no `in` iterates "$@"), `while`/`until` loops with
  `break`/`continue N`, `case ... in pat|pat) ... ;; esac` with optional leading `(` and glob
  and literal matching, `name() { ...; }` and `function name` definitions with calls (in
  pipelines too on the POSIX side; Windows reports honestly and runs plain calls in-process),
  `( list )` subshells with fresh variables, `{ list }` grouping, `!` negation, `[[ ... ]]`
  (== / != glob when the right side is unquoted, -f -d -e -s -r -w -x -z -n, string and
  arithmetic compares, && || ! ( ) — no =~), `test`/`[` with the same operators, heredocs
  `<<EOF`/`<<-` (quoted delimiters stay literal, `<<-` strips leading tabs), command
  substitution `$(...)` and backticks (POSIX runs them as a fork subshell; Windows runs them
  in-process with an environment and flag snapshot so nothing leaks out), arithmetic
  `$(( ))` and `(( ))` (integer only: + - * / % ** ( ) shifts, comparisons, && || !, ~, & ^ |,
  assignments x= / x+= -= /= %=), bash field splitting for unquoted expansions (`"$@"` makes
  one argument per parameter, `echo $list` splits, quoted text never splits), `${VAR:-def}`,
  `${VAR:=def}`, `${VAR:+alt}`, `${VAR:?msg}`, `${#VAR}`, `${VAR#pat}`/`##`/`%`/`%%`, `$#`,
  `$!`, `${10}`-style parameters, a leading `~` on an unquoted word, `NAME=value cmd` as a
  per-command assignment prefix (restored after the command), `NAME=value` alone as a
  persistent assignment, `#` comments, `echo -n/-e/-E` with escapes, and the builtins
  `printf` (%s %d %i %u %o %x %X %c %b with width/flags and bash's format-reuse loop),
  `read [-r]`, `eval`, `source`/`.`, `local` (real function-scoped shadows over the flat
  exported variable space), `shift`, `set -e`/`-o errexit` (unwinds scripts, returns to the
  prompt interactively), `set -- words`, and `return`. `wish -c 'line' name args...` now sets
  $0..$N like bash, unknown options print a usage line and exit 2, and `wish --version` prints
  an honest version line. Multi-line input works everywhere: the REPL prompts with PS2 until
  the construct closes, scripts are parsed whole (so compounds and heredocs in files just
  work), and a trailing `&&`/`||`/`|` keeps the command open across lines. `~/.wishrc` is
  sourced at startup of an interactive shell, like bash's ~/.bashrc. Compound openers after
  `&&`/`;` on one line (`cd d && for f in *; do ...; done`) work as one command. Honest
  limits, listed in `wish help`: no arrays, trap, getopts, aliases, job tables, ${v/p/r},
  [[ =~ ]], process substitution or line-editing history; all variables are exported; IFS is
  fixed to space/tab/newline.
- **wish.exe carries an icon and the install wires it up** (patch 2, R — round 29): a small
  terminal-prompt icon (`wish.ico`, generated, 16-256 px) is embedded through `wish.rc` with
  whatever resource compiler the chosen C toolchain ships (llvm-windres / windres / rc.exe);
  a missing compiler costs the icon, never the build. The installer now adds the WinRust
  folder to the user PATH (HKCU\Environment, REG_EXPAND_SZ preserved, WM_SETTINGCHANGE
  broadcast so new CMD/PowerShell windows resolve `wish` immediately) and registers the .sh
  file type with that icon (ProgID `WinRust.WishScript`, default handler for .sh plus an
  Open With entry — stock Windows ships no .sh handler). Uninstall removes exactly its own
  PATH entry and registry keys, and wish now has a "wish" Start menu shortcut beside the
  WinRTerminal one.

### wutils wave 3 (round 28 of the terminal track)

- **wutils wave 3, seven more applets in the same multi-call exe** (patch 2, R — round 28):
  `wu_wave3.c` adds `seq cut tr env which stat nl` to the busybox table (36 applets total),
  and wish's fallback picks them up automatically through the shared `wu_applets.h`. The
  honest scope is printed in wutils' usage and pinned by tests: `seq` speaks -w (zero-pad to
  the widest value) and -s SEP — plain integers stay exact in long long arithmetic, anything
  else goes through doubles printed like GNU's plain shape, no -f printf formats; `cut`
  speaks -b/-c LIST (byte-based both — a -c is not character-wise through UTF-8), -d DELIM
  (one byte), -f LIST and -s, with GNU's list grammar (N, N-, -M, N-M), ranges normalized
  into ascending merged spans (`wu_ranges_parse`) and the whole line printed when a field
  line carries no delimiter; `tr` speaks literals, a-z ranges (raw endpoints), \n \t \r \a
  \b \f \v \\ and \NNN octal escapes with -d -s -c, translates positionally through the
  first-occurrence order (`wu_tr_build`, short SET2 repeats its last char like GNU, -c
  complements in ascending byte order) and **rejects** [:class:] and [c*n] with an honest
  error instead of mis-reading them; `env` prints the environment or runs a command after
  -i / -u NAME / NAME=VALUE tweaks (the merge is the pure `wu_env_apply`; the Windows spawn
  hands `_wspawnvpe` an explicit UTF-16 block, the POSIX side `execvpe`s with an envp —
  127 on not-found like GNU); `which` walks PATH (-a lists every match, a slash-holding
  name is tested as-is, Windows adds the .exe/.com/.bat/.cmd candidates, an empty POSIX
  PATH entry is the current directory); `stat` gives a compact default block and a small
  -c subset (%n %s %F %a %y %Y) with %a derived from the mode string's triads; `nl` speaks
  -b a|t|n -w -s -v -i -n ln|rn|rz and keeps GNU's shape for non-numbered lines (the whole
  prefix padded with width + separator-width spaces, the separator itself replaced).
- **The wave-2 gap-fills** (patch 2): `uniq -f N -s N -w N` (GNU's skip rule — the blanks
  after the skipped fields stay, -s leaps after -f, -w compares only the first w chars);
  `sort -h` (human sizes K through E, 1024-based, unparseable keys fall back to GNU's
  last-resort string compare, -h and -n refuse to combine); `sed` addresses may carry `!`
  (the range state still advances, only the answer flips); `find -newer FILE` (the
  reference mtime is resolved once before the walk, missing reference is rc 1).
- **The wish fallback story stays honest** (patch 2): wish's own builtins still win, so
  `env` and `which` inside wish answer from wish itself (print-only env, PATH-only which)
  while `wutils env ...` and `wutils which ...` reach the applets directly; the usage notes
  say so.
- `scripts/verify_replica_r28.sh`: 195 unit checks (the wave-3 pure helpers — cut's LIST
  grammar, tr's set grammar incl. the bracket-form rejections, uniq's -f/-s skip and
  sort -h's human numbers — plus the r26/r27 suites) and an end-to-end battery of every
  new applet and gap-fill against a real temp tree, then the fallback picking seq, cut,
  tr, nl and stat up through wish with an empty PATH. r25 (95 checks), r26 and r27 stay
  green on the same sources; their build lines now carry wu_wave3.c.

### wutils wave 2 (round 27 of the terminal track)

- **wutils wave 2, sixteen more applets in the same multi-call exe** (patch 2, R — round 27):
  `wu_wave2.c` adds `sort uniq sed find ln rmdir dirname basename tee sleep true false yes
  date df du` to the busybox table (29 applets total), and wish's fallback picks them up
  automatically through the shared `wu_applets.h`. The honest scope is printed in wutils'
  usage and pinned by tests: `sort` speaks -r -n -u -f and -k N (field-to-end, blank
  separated); `uniq` speaks -c -d -u -i; `sed` speaks s/RE/repl/[g][i] with any delimiter,
  `&` as the whole match and \n \t \\ \& escapes, plus d/p/q and the addresses N, $, /RE/
  and N,M / /re/,N / /re/,$ / /re/,/re2/ — no ( ) groups, no backreferences, no -i; `find`
  ANDs -name -iname -type f|d -maxdepth -mtime [-+]N with -print (implied) and -delete
  (depth-first, and refusing . .. and roots), with its own glob subset in `wu_fnmatch`;
  `df`/`du` report byte sizes, not allocated blocks (du prints children before their
  directory); `date`'s +FORMAT knows %Y %m %d %H %M %S %T %F %%; `ln` does hard links
  (CreateHardLinkW / link()) and -s symlinks (CreateSymbolicLinkW with the unprivileged
  flag, honest error when stock Windows refuses). The usage also says what wish users see
  on Windows: System32's own find.exe/sort.exe win on PATH, `wutils find ...` reaches the
  applets directly.
- **The wave-1 gap-fills** (patch 2): `ls -R` (subdirectories in listing order, each with
  its own header, GNU block spacing preserved); `head`/`tail -c N` (tail buffers the
  stream; documented); `grep -w` (word-boundary matching for both the regex subset and -F,
  with GNU's word-constituent rule — `_id` inside `my_id` is not a whole word); `mkdir -v`
  (the created-directory line goes to stderr, matching coreutils' error()).
- **The regex engine gained positions** (patch 2): the wave-1 backtracker is refactored
  into one shared engine behind `wu_rx_match_ex`, the new `wu_rx_search_ex` (first match at
  or after an offset, with its offsets — what sed's s command needs) and
  `wu_rx_word_match_ex` (grep -w). Anchor-only patterns got fixed on the way: `^$` now
  matches an empty line and `$` anchors the end of any line (the r26 loop never tried the
  end position). 129 unit checks in `wu_tests.c` now cover the engine, the -name glob and
  the grown applet table.
- **wish's POSIX fallback is cd-independent** (patch 2): the replica branch used to look
  for `wutils` in the current directory, so `cd` stranded it; it now resolves the exe's own
  folder first (procfs), then argv[0]'s folder, then the legacy cwd copy — the same story
  the Windows branch always had. The r27 battery exercises the fallback through an empty
  PATH after a cd.
- **The host replica r27** (patch 2): `scripts/verify_replica_r27.sh` — 129 unit checks
  plus an end-to-end battery: every wave-2 applet's happy paths and exit codes (sort
  flags, uniq counts, sed addresses and the honest bad-pattern rejections, find with
  -delete on a real tree, ln hard+symlink with -f, rmdir -p chains, tee to several files,
  sleep/true/false/yes, date against the system clock, df's header, du's byte totals), the
  four gap-fills, and wish's fallback. r25 (95 checks) and r26 stay green on the same
  sources.

### wutils (the wave-1 tools, round 26 of the terminal track)

- **wutils v1, the wave-1 file and text tools in bare C** (patch 2, R — round 26):
  `plugins/winrterminal/wutils/` carries the GNU-coreutils-flavoured subset from the plan's
  wave 1 — `cat cp echo grep head ls mkdir mv pwd rm tail touch wc` — as ONE multi-call exe,
  busybox-style: `wutils ls ...` dispatches on the first argument, a copy under an applet name
  dispatches on its own basename, anything else prints the honest usage. The Windows side does
  its path work through wide APIs (FindFirstFileW, CreateDirectoryW, MoveFileExW with a
  copy+delete cross-volume fallback, CopyFileW, SetFileTime) with UTF-8 in and out through the
  shell's codec; the POSIX branch mirrors every primitive so the host replica builds and tests
  the same logic. Honest scope, printed in the usage: grep speaks a regex subset (literal, `.`,
  `*`, `^`, `$`, `[class]` with ranges/negation/leading `]`, `\x` escapes; `-E` adds top-level
  `|`, `+`, `?` and `{m}` `{m,}` `{m,n}` — no `( )` grouping, `-F` is plain text), `ls -l`
  shows mode/size/date but no owners, `touch` has no `-t`, `head`/`tail` count lines only.
- **The host replica r26** (patch 2): `scripts/verify_replica_r26.sh` compiles the unit harness
  (`wu_tests.c`: 84 checks over the regex subset incl. anchors, classes, escapes, braces,
  alternation, the `( )` rejection and a pathological-pattern bound; the applet table and
  basename dispatch incl. `.exe` stripping; mode strings; path joins) and then runs the real
  multi-call exe and a real `wish` through an end-to-end battery on a temp tree: every applet's
  happy path and exit codes (2 usage, 1 errors, grep 0/1/2), `cp`/`mv` into directories,
  `cp -r`, `rm -r` with the dot and preserve-root guards, `ls -1`/plain/`-l` shapes, `echo -n`
  /`-e`, and the shell fallback (`cd a; ls -1`, `cat | wc -l`, `echo | grep | wc -l`).
- **wish falls back to wutils** (patch 2): `wish_exec.c` includes the shared
  `wu_applets.h` table, and an external command CreateProcess cannot resolve (error 2/3) whose
  name is an applet is retried through the `wutils.exe` that ships beside wish — so `ls`,
  `grep`, `wc` & friends work in the shell with one exe in the payload, a real tool on PATH
  still wins, and a name in no table still reports `command not found` (127). The POSIX replica
  branch retries through `wutils` in the same folder. wish without a sibling wutils keeps
  working, it just reports not-found.
- **The build and the payload** (patch 2): `build-plugins.ps1` gained the same compiler cascade
  for `wutils.exe` (clang, cl, vswhere, gcc — refactored into `Build-CExe`/`Outdated` helpers
  shared with the wish block; wutils links the shell's `wish_util.c`/`wish_utf.c`), payload.txt
  carries it beside wish.exe, and the installer's Terminal component installs and removes it in
  the WinRust folder with no shortcut of its own (plugin_files_for, the update targets and the
  payload-name stale check all list it).

### wish (the shell, round 25 of the terminal track)

- **wish v1, a new shell in bare C** (patch 2, R — round 25): `plugins/winrterminal/wish/` carries
  the shell the user named — lex / parse / exec, pipes, redirections (`< > >> 2> 2>> &> 2>&1`),
  environment variables (`$VAR ${VAR} $? $$ $0..$9 $*`), globs (`* ? [abc] [!abc] [a-z]`),
  `&& || ; &` connectors, and the builtins `cd pwd echo exit export unset env set which type
  clear help`. It compiles as `wish.exe` against the Windows CRT (CreateProcessW with explicit
  inherited stdio handles, UTF-16 command line and UTF-8 I/O; a builtin inside a pipeline or
  under a redirection re-enters the exe as `wish --exec`, because Windows has no fork; a plain
  builtin runs in-process). The same source has a POSIX branch so the host replica builds and
  tests it. Honest naming, from the user's own words: a NEW shell inspired by bash — not GNU
  bash, full compatibility neither promised nor attempted; v1 also skips IFS word splitting of
  `$var`, job tables, command substitution, functions and arithmetic, and the `help` builtin
  says so. CLI: `wish` (interactive REPL, PS1 with `\u \h \w \$`), `wish -c "<line>"`,
  `wish script args...`, `--cwd <dir>` for the emulator and the context menu.
- **The host replica r25** (patch 2): `scripts/verify_replica_r25.sh` compiles the pure halves
  plus the executor's POSIX branch with the host compiler and runs `wish_tests.c` — 95 checks
  over the lexer (quoting, escapes, the `2>` word-boundary rule), the parser (pipelines,
  connectors, redirects, background), expansion (vars, quotes, `$?`, positional), the pure glob
  matcher, the UTF-8<->UTF-16 codec (round trips of 1..4-byte chars, surrogate pairs, rejection
  of overlongs, encoded surrogates, truncated and stray bytes, lone surrogates), and end-to-end
  lines through a real child `wish -c` (redirects to files, pipes, `&& ||`, `$?` propagation,
  `export` reaching children, `cd`, status 127 for a missing command, sorted globs, unmatched
  patterns kept literal).
- **The CI-fix round on wish** (patch 2): the first Windows compile surfaced what the POSIX
  replica structurally cannot see — the `_WIN32` branches. wish_glob's Windows half was missing
  its `windows.h`; wish_main needed `io.h` for `_isatty`; `wish_utf16`/`wish_utf8` were declared
  and called but never defined (a link failure the host would never hit), so wish_utf.c now
  carries a hand-rolled strict codec tested on the host; and the secure-CRT deprecation noise
  is silenced once in wish.h (every .c includes it first) while build-plugins.ps1 stops pwsh
  from escalating native stderr into a fatal error — clang's exit code alone decides.

### winrterminal (the wish profile)

- **The emulator gains a wish profile** (patch 2): the default profiles are now Command Prompt,
  PowerShell and `wish` (`cmd` = `wish.exe`). CreateProcessW with a bare command line searches
  the directory of the calling exe first, so the profile needs no absolute path — wish.exe sits
  next to winrterminal.exe. A user config that lists its own profiles still replaces the
  defaults wholesale (existing behaviour), so a custom list that wants wish carries a
  `profile wish = wish.exe` line. Tests pin the three defaults and the round trip.

### rust-explorer (the open bash terminal row)

- **"Open bash terminal" joins the terminal menus** (patch 2, round 25): the same four places
  that carry "Open in WinRTerminal" since round 24 — the selection menu, the folder background's
  quick menu, the Quick access pane's menu and the desktop "Terminal" submenu — gain a wish row
  (`MENU_WISH`, 0x9020) whenever both the Terminal and wish.exe are installed. The click starts
  `winrterminal.exe --profile wish --cwd <folder>`: the emulator opens a tab on its wish
  profile, so the shell gets tabs, fonts and themes for free. The row reuses round 23's
  `--cwd`/`cwd_arg` contract.

### rust-settings (the bash verb row)

- **The right-click page gains the bash verb** (patch 2): `WinRustWish` joins
  `WinRustTerminal` on the desktop-background page — the HKCU verb is
  `"...\winrterminal.exe" --profile wish --cwd "%V"`, offered only when both exes are
  installed. `verb_specs` grew the third parameter and the test pins the row order (prompts,
  terminal, bash, NVIDIA).

### plugin-launcher (wish ships with the Terminal)

- **wish.exe rides the Terminal component** (patch 2): `payload.txt` lists it, the Terminal's
  install writes it next to winrterminal.exe (no Start-menu shortcut of its own), uninstall
  removes it, the layout and the updater's targets/plugin lists carry it, and
  `winrust_common::install::wish_exe()` finds it in the WinRust folder or the old per-plugin
  folder for the menu row and the verb.
- **The build compiles the shell** (patch 2): `scripts/build-plugins.ps1` builds
  `target\release\wish.exe` from the C sources before the payload copy — clang first, then cl,
  the VS developer environment via vswhere (CI's plain step has no cl on PATH), gcc last;
  a source change rebuilds it, `wish_tests.c` never ships.

### rust-explorer (Open in WinRTerminal)

- **The suite's terminal joins the right-click** (patch 2, K — round 24 of the terminal track):
  where a folder can host a console, the menus gain an **"Open in WinRTerminal"** row next to the
  Windows Terminal row — the file selection menu (with the console rows), the folder background's
  quick menu, the Quick access pane's menu, and the desktop's "Terminal" submenu. The row exists
  only when the Terminal is installed (`winrust_common::install::winrterminal_exe()` sees the
  WinRust folder and the old per-plugin folder), and the click starts `winrterminal.exe --cwd
  <folder>` — the argument contract of round 23, so the tab's shell lands in the clicked folder.
  The path is handed over through `cwd_arg`: Win32 quoting treats a trailing backslash as the
  escape of the closing quote, so a bare drive root goes over as `C:\.` (a test of the shape runs
  in the host replica; the plain-folder case is the identity).

### rust-settings (the terminal verb row)

- **The right-click page writes the terminal's verb** (patch 2): the desktop background page — the
  one that already offers "Open command prompt here" as a HKCU `Directory\Background\shell` verb —
  gains an **"Open WinRTerminal here"** row when the Terminal is installed. The verb key is
  `WinRustTerminal`, its command is the exe in quotes with `--cwd "%V"` (Windows fills the clicked
  folder in), toggling it off deletes the key tree as with every row of that page. `verb_specs`
  now takes the terminal's command; its test covers the row's key, command, non-elevation and that
  it does not displace the two prompt rows or the NVIDIA row.

### winrterminal (the design-study pass: themes, the opacity slider, the icon)

- **Five color schemes** (patch 2, K — the Windows Terminal design reference): the right-click
  menu gains a **"Theme"** submenu — `dark` (the look the terminal shipped with, now pinned
  byte-exact by a test so the refactor cannot shift a color), and Windows Terminal's own schemes
  with the exact values of its MIT defaults.json: **Campbell, One Half Dark, One Half Light,
  Solarized Dark**. The choice is checked in the menu, persisted as `theme = <name>` in the
  config file (an unknown name self-heals to `dark` on the next write — `theme_of` canonicalizes
  case too), and a pick repaints the whole pane in the new scheme; the tab strip stays the shared
  graphite chrome, as Windows Terminal keeps its own chrome outside the scheme. The palette table
  moved from a BGR constant to the config crate's `Theme` (0xRRGGBB, like the scheme files it
  mirrors) with four new config tests; the round-23 replica keeps compiling it.
- **The opacity slider is real** (patch 2): the Opacity submenu keeps its presets and gains a
  **"Slider"** row — a small graphite popup with a track, an accent fill and a live percentage.
  Dragging it applies the transparency to the main window at once (the layered attribute follows
  the drag, not just the release); letting go (button up, Esc, or a click anywhere else) writes
  the value to the config file. The track mapping ([60..255] over the track's span) and its
  percentage rounding are pure functions, pinned in the host replica. The popup is owned by the
  main window, tool-window styled (no taskbar entry), and closes on deactivation.
- **The exe has an icon** (patch 2): `winrterminal.exe` embeds `app.ico` (the suite's variant-C
  look — the paper plate, the brand orange strip and prompt glyph on the dark face, the soft
  shadow) in the same 16-256 PNG-frame shape the other exes use, and the window class loads the
  same resource, so the taskbar and the title bar match the file. The .rc carries the usual
  VERSIONINFO (FileDescription "WinRTerminal (WinRust)").

### winrust-common and the updater (the terminal is a known component)

- **The updater can see the terminal** (patch 2): `component_exe_paths` — the process-detection
  list the update flow uses to close running components — had no `winrterminal` arm, so an update
  would not have known a running terminal is its own file. The arm covers the WinRust folder and
  the old per-plugin folder, and `winrterminal_exe()` is the shared finder the explorer and
  Settings rows use.

### plugin-launcher (the installer)

- **The installer says what it detected, version included** (patch 2, L5): re-running the installer
  on a machine with the suite already installed auto-detects the state everywhere — the first page
  counts the installed components, the custom page starts with exactly those ticked, "Recommended"
  says what it would still add (and hands over to "Choose yourself" when there is nothing left),
  "Remove WinRust" appears only when something is installed, the Update page offers only the
  components whose files differ from this installer (#539, #1411), an installer older than the
  installed release offers nothing (#836), and since L4 even a not-yet-consolidated install is seen
  in its old folder. What was never shown is WHICH version is installed: the first page's subtitle
  now says "N components installed (v0.8.8)" — from the installed copy's `version.txt`, falling
  back to the Installed-apps entry when the marker file is gone.
- **One `WinRust\` folder in Program Files** (patch 2, L4): the suite used to scatter a dozen folders
  across Program Files — `rs-search`, `topbar`, `rtaskmgr`, `winrust-disk`, `photoview`,
  `rust-settings`, `rust-shortcuts`, `winrust-files`, `wintools`, `debloat`, `purge` — one per
  plugin, next to the launcher's own `WinRust` folder and its journal. Every plugin now installs
  into that one **`Program Files\WinRust`** folder. Nothing is moved behind the user's back: a
  plugin keeps running from its old folder until its next install (its registered tasks, IFEO
  entries and shortcuts still point there), and every install click and update still reaches it
  where it lives — the updater updates the old folder's copies in place, never resurrecting a file
  a removal deliberately deleted. Each **install consolidates**: the freshly installed plugin's old
  folder is removed (the new install re-registered everything from WinRust), as are the old folders
  of not-installed plugins; the running ones move on their next install. With one shared folder the
  dangerous parts were rewritten, not adapted: a removal deletes only the plugin's **own files** and
  the folder only when the last one left (the launcher, the journal and the other plugins' exes
  share it now); the **holder scan is per file** — a holder of a plugin is a process started from
  one of that plugin's own exes, not "anything running from the folder", which since L4 is the whole
  suite; the **installed checks see both places**, so an un-consolidated install is still shown
  installed, updated, and removable (the honesty gate and the force removal complete an uninstall in
  the old folder too). `rs.exe` (rust-search) got the same treatment in its own crate: it copies
  itself into WinRust and its uninstall removes only its own exe and logs. The wiztree folder map
  keeps its #410 guard: `Program Files\wiztree` may be the real WizTree's home, our old folder was
  `winrust-disk`, and only our marked exe is ever taken out of the real one. Pinned by tests on the
  layout (every plugin's files inside the one folder, complete old-folder file lists, the WizTree
  guard) and on the per-file holder match.
- **The trial is a real thing now, not a box that blocks** (patch 2, R17): the old trial showed one
  message box for the whole trial, took 1–120 minutes from the command line only, and if its process
  died — a closed installer window's parent, a crash, a reboot, a shutdown — the bar kept running
  from a folder nobody would clean up. Reworked end to end. The duration is **clicked in the
  installer**: a chip next to "Try without installing" cycles ten minutes → fifteen → thirty → one,
  two, four and **six hours**, wraps around, and the choice is remembered (`trial.state` in
  %ProgramData%\plugin-launcher); `try N` on the command line takes the same 10–360 range. While a
  trial runs, the installer's own button says **"End trial"** (a one-second watcher keeps it fresh
  even for a trial started from the command line), and a topbar install, uninstall or rollback
  finishes the trial quietly first, so installing during a trial is just the normal install — the
  same config steps, the real bar, nothing fighting anything. The trial writes its state (start
  time, length, owner process, payload folder) before the bar starts, so a closed installer, a
  crash, a reboot and a shutdown all end in the same **removal step** on the next start: what runs
  from the trial folder is ended, the taskbar is restored, the folder is removed, nothing is left
  behind — the machine returns to how it was before the trial instead of glitching. When the time
  is up the trial no longer kills anything from the dark: a **tray balloon plus a message box** asks
  for one OK click and the removal happens then and there, nothing removed or broken that wasn't
  asked for. Pinned by tests on the range, the preset cycle, the per-preset labels, the state
  roundtrip, the tolerant reader and the full verdict matrix (running, deadline hit, end asked,
  interrupted with the owner dead).
- **A removal whose files are held names the holders, closes them and removes again** (patch 2, L3):
  the uninstall functions end the plugin's exe names they know, but a copy started from another
  folder, or a second exe of the same plugin, kept a file locked, and the honesty gate could only say
  "a running program or an antivirus". After a removal that left files behind, the uninstaller now
  scans the plugin's folder for running processes started from it (exe path inside the folder, so a
  renamed or relocated copy is caught too), logs them, ends them — never the system processes and
  never the uninstaller itself — and asks the removal to run once more, which the uninstalls are
  built for ("close it and remove again" is the gate's own remedy). The honesty gate decides
  afterwards; whoever still holds the files is named in the error. The registry-only plugins
  (rtaskmgr sits next to taskmgr.exe in System32, svckill has no folder) keep the plain gate. Pinned
  by tests on the folder rule, the kill guard and the message.
- **An uninstall that left the plugin behind is an error now, not a success** (patch 2, L2): the
  uninstall functions swallow a locked file — a running program or an antivirus holds it, the folder
  stays for a retry — and the uninstaller still said "removed", so the row silently came back at the
  next start. After every uninstall (a single one, the "remove everything" rollback and the automatic
  rollback of a failed install) the plugin's own check is asked again: if its files are still on the
  disk the removal is reported as unfinished, naming the holder and the remedy (close the program or
  reboot and remove again). The services debloater does the same when its undo tool is gone instead
  of reporting a removal that could not undo anything. Pinned by a test on the gate's message.
- **The wizard's accent is Rust's own orange** (patch 2, L7): the installer wizard, the updater
  dialog and the update notifications drew their accent in lime green; they all take it from one
  constant, which now carries the Rust Foundation's brand orange `#D34516` (rustfoundation.org/
  brand-guide). The dark wizard's accent line, primary buttons, ticks and progress read
  Rust-branded now.
- **The wizard no longer burns a core while it waits** (patch 2, L1): the progress page's 40 ms
  timer repainted the whole window 25 times a second for the whole job — a core's worth of GDI+
  while nothing on screen moved, because a counted bar is a static fill and only the indeterminate
  sweep animates. The timer now ticks only while the sweep actually runs (pinned by a test on the
  sweep rule); counted steps repaint when each step ends, as before.
- Tracker hygiene: J5 "quick access editor" is verified done — the Quick access list is editable
  end to end already: "Pin to Quick access" / "Unpin from Quick access" rows on folder menus, drag
  a pin to reorder it in the left pane (#692), the order persisted to the Quick access file and
  filled from Explorer's own pins the first time (#1109). A dedicated editor dialog would be new
  work and needs the report's wording.

### winrterminal (new: the terminal, patch 2 item K)

- **WinRTerminal v1 lands** (patch 2, K — the user's spec is section R of the scope doc): a new
  `plugins/winrterminal` crate builds `winrterminal.exe`, a ConPTY-backed terminal emulator with
  the WinRust graphite look. One window, many tabs (Ctrl+Shift+T / Ctrl+Shift+W / Ctrl+Tab), each
  tab its own pseudo console. Profiles: Command Prompt, PowerShell, and the user's own — lines in
  `%APPDATA%\winrterminal\config.txt` like `profile Python env = C:\env\activate.bat`, so a .bat
  that activates a Python env or sets up a C/C++ build is one menu row away. The "opacity stuff"
  is real (a layered window, presets 100..60 % in the right-click menu, persisted), the font is
  configurable (family/size, Ctrl+= / Ctrl+-, a monospaced ClearType face, DPI-aware), and the
  renderer is a full VT parser written as a pure std module (`vt.rs`): SGR 16/256/truecolor,
  bold/underline/reverse, cursor moves, erase/insert/delete, scroll regions (DECSTBM), alt
  screens (?1049), bracketed paste, app cursor keys, OSC titles, DSR/DA replies — so cmd,
  PowerShell and full-screen apps render right, and CJK/emoji take their two cells (wide-aware
  wrapping, no half glyphs). Scrollback up to 2000 lines on the wheel, drag-to-select +
  Ctrl+Shift+C copies, Ctrl+Shift+V pastes (bracketed when the shell asks), the tab shows the
  shell's title from OSC, an exited shell leaves the tab open with an "Enter closes" note, and
  `--cwd` / `--profile` arguments let other components open it in a folder later. The installer
  carries it as a new "Terminal" component (file + Start menu shortcut, honestly labelled, nothing
  else in the system changes). Tests: 23 on the VT parser + 6 on the config parser, all pure std
  — host replica `scripts/verify_replica_r23.sh`; the Windows half is compile-checked
  (clippy `-D warnings` on the windows-gnu target). The wish shell (native bash in C) and the
  context-menu rows stay queued — rounds 24-25 of the terminal track.

### rust-explorer (This PC)

- **The folders join This PC with their own usage** (patch 2, J6, the folder half): This PC listed
  drives only, so the tester's "Folder usage" had nothing to sit on. The six user folders Windows'
  own This PC shows — Desktop, Documents, Downloads, Music, Pictures, Videos — now follow the
  drives, at the paths `SHGetKnownFolderPath` resolves (a redirected Documents opens the real one),
  with their own icons and the suite's words for names. Each folder's tile carries its dynamic
  usage line like a drive's bar: "N items" with the status line's own plurals, counted off the UI
  thread (Downloads can hold tens of thousands of entries) and refreshed with the listing — the
  details pane answers the same way ("User folder", the count, the location), the list columns do
  too, and the folder rows sort nowhere: they keep their places after the drives. Opening one is
  the ordinary path open, so nothing about folders-in-This-PC is special except being there.
- **A drive's big picture follows the tile** (patch 2, J3): drive rows sat out the thumbnail
  pipeline — their image was an index into the small 16 px list while the icon view reads the big
  one, so medium and large icon sizes showed blank cells for every drive. Drives now join the
  pipeline like every row: the drive's own icon shows until the pipeline's picture lands, and the
  title wraps to two lines like the other tiles. A network drive stays out: the shell's picture of
  a dead share can stall a worker, the same caution the volume query already takes.
- **The tiles carry their usage** (patch 2, J6): the This PC grid's drive tiles now draw the
  capacity bar and its "123 GB free of 456 GB" line — the same fill, the same red past 90 % and the
  same words the nav pane's rows use (`bar_used`/`bar_over`/`drive_usage_text`, now shared), and the
  tile grows the room the bar needs. The tester's "Folder usage" half stays open: This PC lists
  drives only, so what the folder half meant needs the report's wording.

### rtaskmgr (the task manager, numbers)

- **A service's autostart is a toggle on its row** (patch 2, J7): the Services page could start and
  stop a service but never touch its autostart — the tester's RustDesk row had a Start, a Stop and
  nothing to keep it from launching at boot. Right-clicking a service row now offers "Turn off
  autostart" when the service starts on its own (Start = auto) and "Turn on autostart" when it sits
  disabled (by us or by somebody else). The toggle goes through the Startup page's own path
  (`startup::set_enabled`, `sc.exe config` with the `StartupSvc` marker remembering a
  delayed-auto service), so both pages agree: a service switched off here keeps its delayed-auto
  state when switched back on there, and the same access-denied toast explains an unelevated
  attempt. Services that only start on demand stay out of it — there is nothing honest to flip.
- **The VBS row admits what the reboot still holds** (patch 2, J9): the Tinkers row reads the
  configured state honestly, but VBS itself turns over only at the next boot — after switching it
  off the row said On (the tweak applied) while Windows kept protecting the kernel, and the switch
  looked like it lied. The row now carries a note when the configured and running states disagree:
  "still runs until the reboot" or "takes effect after the reboot", from one `Win32_DeviceGuard`
  probe (`SecurityServicesRunning` contains service 2) taken in the background on the Boost page's
  first build — it cannot change while the process runs, so one probe is the whole truth. The pure
  decision (`vbs_restart_note`) is pinned by a test in both directions.
- **All the disks side by side** (patch 2, J4): every physical disk already had its own entry on the
  Performance page; seeing them at once meant clicking through them. The page's "…" menu gains
  "Disks side by side" (remembered in the settings next to the graph summary, and the two wide
  views trade places instead of stacking): the right pane fills with every disk's graph in equal
  cells — one row when the cells fit, wrapping to more rows when they do not — each with its own
  title, drawn by the same graph block the single view uses. The geometry is a pure function
  (`side_by_side_cells`), pinned by a test: equal cells, the row fills the area, six disks wrap
  without clipping, a degenerate area returns nothing. Selection stays in the left list.
- Tracker hygiene (no code): E5 "the monitor's own CPU/disk appetite" is verified done — the
  monitor lists itself with its real CPU and disk numbers like every other row, pinned by the
  model's own-process tests since #476. J4 "disks-side-by-side view" keeps its recon note: every
  physical disk already has its own graph entry on the Performance page, so if the ask was an
  all-graphs-at-once layout, that is new work and needs the report's wording.

### topbar (an app's icon follows its button)

- **A starting app's real icon no longer waits out the cache** (patch 2, H6): the bar reads a
  window's app id and icon once and keeps the reading for 4 seconds, because asking again costs two
  40 ms message round trips per window — but a reading taken in the first moments of an app's life
  is incomplete: the icon is missing (the generic "application" picture went up instead) and a Store
  app's window may still be without its app id, so the wrong picture and the wrong grouping sat
  there until the cache expired. An incomplete reading now goes stale in a blink (700 ms) instead of
  the full TTL: the icon and the app id arrive when the app sets them, about a second after the
  button instead of four; complete readings keep the 4-second cache. The TTL rule is pinned by a
  test. (The tester's "taskbar icon appears late": the button was first, its icon followed when the
  cache ran out.)

### wintools (notepad: open anyway, rendered Markdown)

- **Syntax colors for code, wave 2** (patch 2, Q3): the highlighter reads twenty-six languages now —
  wave 2 adds Go, PHP, Ruby, Lua, SQL, Kotlin, Swift, Shell, PowerShell, INI, Makefile and Diff to
  wave 1's fourteen, each with the same guarantees. Go's backtick raw strings span lines without
  escapes, Lua's `--[[ ]]` block comments and `[[ ]]` long strings span lines (the block form is
  matched before the `--` line comment that shares its prefix), SQL's keywords match in any case
  (`select` and `SELECT` color alike), PHP reads both of its comment markers (`//` and `#`),
  PowerShell's `<# #>` blocks span lines, Kotlin's and Swift's `"""` strings span lines, INI colors
  its `[sections]`, keys and `;`/`#` comment lines, Makefile colors the variable and target names
  before `=` or `:` and leaves the tab-run recipe lines (real shell) plain — and a makefile is
  recognized by its bare name too, since "Makefile" has no extension — and a unified patch colors
  its added (`+`) and removed (`-`) lines and `@@` hunk headers while the `+++`/`---` file headers
  stay plain. The block-comment check now runs before the line-comment check everywhere, which only
  moves a match that the old order got wrong. 6 more tests pin the new languages (19 total); the
  host replica `scripts/verify_replica_r21.sh` runs them all.
- **Go to line** (patch 2, Q3 wave 3): the Edit menu gains "Go to line…" (Ctrl+G). It asks for a
  line number and puts the caret at that line's start, scrolled into view — 1-based, 0 counts as 1,
  a number past the end lands on the last line, a non-number says "Type a line number". The mapping
  from a 1-based ask to a 0-based line start is a pure function (`goto_target`) pinned by a test
  that the host replica runs, so the CRLF endings the editor keeps and the overshoot rule are
  pinned on Linux before CI runs the Windows suite.
- **Syntax colors for code, wave 1** (patch 2, Q3 — the highlighter project starts): the View menu
  gains "Syntax colors" for code files — the tab's own text (unsaved edits included) goes through a
  new tokenizer (`highlight.rs`) into the same read-only rich-text window the Markdown view uses,
  colored from the user's own theme: keywords take a lightened accent, strings and numbers fixed
  hues pulled toward the text colour, comments recede into the dim colour — so a dark, a light and
  a user-overridden background all keep every token readable. Wave 1 reads fourteen languages:
  Rust, C, C++, C#, Java, Python, JavaScript, TypeScript, JSON, TOML, YAML, XML, HTML and CSS,
  chosen by the tab's extension. The tokenizer's one guarantee is that nothing is ever shown
  wrongly: the token slices always rebuild the source exactly (pinned by a test that walks a dozen
  tricky files), keywords the tables miss stay plain-coloured, an unterminated string or comment
  colors to its end instead of eating the file, Rust's raw strings count their `#`s and its
  lifetimes (`'a`) do not pair with quotes far ahead, the C family's `#` directives color as one,
  Python's triple quotes span lines, XML tag names color with their attribute values, and CSS hex
  colors read as numbers. A format the wave does not know says so in a message instead of guessing.
  13 tests pin the tokenizer, the palette derivation and the RTF structure.
- **"Open anyway" for files that are not text** (patch 2): a file whose bytes refuse every decoding
  (an exe, a zip) opened to a bare "not a text file" note and an empty tab. The note now comes with
  a question — show it as text anyway? — and "Open anyway" puts the bytes into a read-only window:
  the BOM branches read lossily, the rest reads as the ANSI code page, NULs show as ␀. Read-only on
  purpose: text that cannot survive a round trip through the code page is never written back over
  the file. `decode_force` is pinned by tests.
- **The View menu renders Markdown** (patch 2): a tab whose file is Markdown (`.md` and friends)
  gains "Rendered view" (Ctrl+M): the tab's own text — unsaved edits included — goes through a new
  small Markdown → RTF writer (`md.rs`) into the read-only rich-text window: headings in three
  sizes, bold, italic and `code`, links by their text, images by their alt, bullet and numbered
  lists, block quotes, fenced code in Consolas, a rule for `---`; anything the writer does not know
  stays as its plain text, and the stream stays pure ASCII (`\uN` for the rest) so RichEdit takes it
  through EM_SETTEXTEX. The writer is pinned by tests.

### rust-explorer

- **The magnifier button closes search as well as opening it** (patch 2): pressed while the address
  box takes a search, it returns to the address bar and puts the focus back on the list; pressed
  while the list shows hits, it clears them and brings the folder listing back. It was a one-way
  door before — the only way out was clicking elsewhere.
- **The scope chip is a drop-down now, not a cycle** (patch 2): clicking it opens a menu with
  "This folder", "This disk", every lettered disk separately and "All drives", so a search can be
  pointed at one specific disk from anywhere. The old behavior cycled through three scopes and
  could not name a disk that was not the current one.
- **`SearchScope::DriveOf(char)`** joins the scope enum for that named disk: it survives everywhere
  (This PC included), searches that drive's index or walks it directly, and the cycling falls back
  to treating it as the current drive's scope.
- **Search mode ends itself on navigation** (patch 2): switching tabs, opening a tab from a folder,
  or loading any folder clears the query mode, so a tab you come back to shows its own path as an
  address and never as search text.
- **A new tab never opens on a search result** (patch 2): `tab_new` brings the pre-search folder
  back first when the listing shows hits.
- **The pill's magnifier is clickable** (patch 2): in search mode it runs the search typed in the
  box (the same as Enter); otherwise it focuses the address bar like the rest of the pill.
- **The command buttons gray out until a click would do anything** (patch 2): cut, copy, rename and
  delete need a selection, paste needs files on the clipboard and a real folder, rename and delete
  also stay off inside a zip view. They keep their old shortcut-guarded handlers; the drawing and
  the click dispatch both honor the same `cmd_enabled` flags.
- **"Fast file transferring" (the Tinkers switch) routes pastes through the shell's own copy engine**
  (patch 2): when the switch is on, a paste goes to IFileOperation — the engine Windows Explorer uses —
  with its own progress dialog, conflict boxes and undo; a same-drive cut stays the plain rename, and
  WinRust's parallel copier remains the stock behavior while the switch is off. The switch is a marker
  file the task manager writes (`C:\ProgramData\winrust-fastcopy.txt`), read once per paste
  (`fastcopy.rs`).
- **The extract menu is one entry with two rows** (patch 2): right-clicking an archive shows
  "Extract ▸" with "Extract here" — which now really unpacks straight into the folder, an entry whose
  name is taken getting " (2)" beside it instead of being overwritten — and "Extract to \"<name>\\\"",
  the named-folder behavior the old single "Extract here" actually had while claiming otherwise.
  Several selected archives each land in their own folder. The menu inside a browsed archive grew the
  same two rows ("here" meaning next to the archive), and the long shell menu lists both entries flat.
- **Folder windows carry their name, not their path, and the WinRust mark** (patch 2): the title
  bar, the taskbar button, Alt-Tab and the task manager's expanded rows read "Downloads (WinRust)",
  "This PC (WinRust)", "Local disk (D:) (WinRust)" — the same name the sidebar gives the drive —
  instead of the raw path like "C:\Users\me\Downloads". The address bar keeps the full path; only
  the title got the short name.
- **A device that goes away empties the view instead of leaving a ghost list** (patch 2): the
  device-change signal already rebuilt This PC and the sidebar, but a folder opened on the phone or
  camera kept showing its last rows for good — the folder poller skips portable paths on purpose and
  a load that cannot enumerate anything left the old list standing. Now the debounced device change
  reloads a portable folder too, and a load whose device is gone reads as an empty folder (the tab
  that was kept for it does the same when it is opened again).
- **"Hide empty optical drives"** (patch 2): This PC's own menu (right-click the empty space in
  This PC) gains the switch. On, a CD/DVD drive with no medium in it — the one Windows marks "no
  media", here a `GetVolumeInformation` that answers "not ready" — disappears from This PC and from
  the sidebar's This PC group until a disc goes in; the device-change signal brings it back the
  moment Windows sees media. Off (the default) keeps the filler row like Explorer does.
- **The 3-dots button on the toolbar is its own menu now** (patch 2): it carries the four view
  switches — "Preview on hover", "Hidden items", "Navigation pane" and the "'Map network drive'
  row" switch — while the folder's own menu (right-click on empty space) no longer repeats them.
  The button's tooltip reads "See more" to match what it opens.
- **A bare start opens This PC, not `C:\`** (patch 2): starting the explorer without a folder on its
  command line — Win+R typing its name, the taskbar's File Explorer pin, any bare launch — took its
  default from `C:\`, so the window (and the tab an open window gained from a bare launch) showed a
  drive root where a home view belongs. The default is This PC now, the same place Win+E and the
  address bar already land; an explicit folder on the command line still opens exactly what was
  asked, and a bare start with a remembered tab session still restores the session.
- **"Copy as path" now rides on a phone's menu too** (patch 2): right-clicking files or folders has
  had it since patch 1 — the row under "Copy", and Ctrl+Shift+C does the same anywhere — but an item
  on a portable device goes straight to the shell's own menu, which offers no path verb for MTP
  items. Our row now sits on top of that menu as well; the copied text is the address-bar path
  ("Portable devices\Phone\…"), one per line when several are selected.
- **A phone's rows carry their dates and sizes** (patch 2): a portable device's files are shell
  items with no file-system FindData, so the rows were built with an empty time and a zero size —
  the "Date modified" column read blank and its sort had nothing to sort on. The rows now take
  their stamps from the device's shell property store (System.DateModified, System.Size — the
  source Explorer reads), so dates fill in, the date and size sorts have values and the details
  pane follows; where a device reports nothing the row keeps its old blank look.
- **The sort arrow leaves the old column** (patch 2): clicking another header moved the sort and
  the clicked column drew its arrow, but the column sorted before kept its stale arrow on screen —
  the repaint after a sort only re-laid the list when a width actually changed and never touched
  the header bar, so only hovering a header cleared it. The header now repaints after every sort
  (and every folder load that changes it), so exactly one column carries the arrow.
- **A phone shows its model, not "MTP USB Device"** (patch 2): the device row under This PC took
  the shell's display name, which is whatever the driver registered — often the generic "MTP USB
  Device" — while Windows Explorer shows the model the device itself reports. The rows now ask the
  Windows Portable Devices manager for the friendly name first ("Pixel 9"), and the driver's name
  only stands in where the device reports none. The same model name labels every folder inside the
  device, in the address bar and on the device's own menu titles; it follows the device's USB mode
  (media transfer or full storage read-write — both are MTP, and the row disappears in charging
  mode exactly as it does in Explorer, because Windows exposes no device to name).
- **"New folder" works on a phone** (patch 2): portable folders were excluded from creation, so the
  New menu never showed and a Ctrl+Shift+N on a phone did nothing — silently, no crash, no box.
  A device folder has no file-system path, so `mkdir` could never be the answer: the folder is now
  made through the device's own content API (open the device, walk to the folder by name, create
  the object — what Explorer's shell does underneath). Taken names are skipped against the listing
  the device has already shown ("New folder (2)", …), and every refusal comes back as a message
  instead of silence. The undo journal only knows file-system paths, so a device creation marks the
  next Ctrl+Z as explained-unsupported rather than guessing; the New submenu on a phone offers the
  folder alone (no ShellNew file types), and plain flash or external drives keep their full menu.
- **A pasted file's size does not stay 0 on a phone** (patch 2): a device's shell folder keeps its
  whole tree inside one shell item, so re-enumerating the cached one kept reporting what the device
  said last time — a file pasted a second ago appeared with size 0 and empty date, and only
  reopening the folder (which rebuilt the chain from This PC) refreshed them. Every listing of a
  device folder now walks a fresh chain (This PC → device → storages → folder) instead of reusing
  the cached item, so a refresh shows the real sizes and stamps at once; a segment the device no
  longer shows reports "not found" instead of guessing.
- **Paste says how many items are waiting** (patch 2, KDE Dolphin's touch): the background menu's
  Paste row reads "Paste one item" or "Paste 3 items" — the count comes from the clipboard for
  real files, a phone's shell items and virtual files alike; where the count cannot be read the
  row keeps its plain "Paste".
- **Flash and external drives stay plain drives** (patch 2): the MTP work's own regression check.
  Everything device-shaped hangs on two gates, and both are pinned by tests now: a lettered drive
  can never enter the device paths (`is_device_item` asks for no file-system ancestry, so a flash
  stick on E: or an external USB disk is a drive exactly like C:), and `is_portable` sends only
  paths under "Portable devices" to the shell-item routes — every lettered drive, a network share
  and even a lookalike root name paste through the file system, and the device row itself is just
  the name the listing recorded. The New submenu's gate became one pure function with a test: the
  full list stays on any file-system folder, a phone keeps the folder row alone.

### rs-launcher (the Run box, Win+R)

- **The Run box opens from the first Win+R now** (patch 2): three things made the first press look
  dead and the second one work. The launcher never answered `WM_FORCE`, fg::force's last-resort
  self-activation, so an elevated window in front left the card visible but unfocused; it takes the
  foreground from its own loop now. WM_ACTIVATE's auto-hide could close a card that had just opened
  while the activation was still landing; a card ignores that hide for 400 ms after an open. And the
  recent-files existence probes (upstream #1629) ran on the launcher's UI thread, where one
  spun-down disk or dead network path in the history froze every open — they run on a worker and
  land as `WM_RECENT` now, and typing `\\server\share` no longer blocks per keystroke (nor does a
  disconnected mapped drive letter get probed).
- **A folder row keeps its folder icon** (patch 2): the icon lookup now strips the trailing `\` a
  folder suggestion carries (`C:\Users\`), which the shell answers with nothing or the generic file
  placeholder; the bare path returns the real folder icon. Drive roots (`C:\`) stay untouched.
- **`D:Folder` is the folder `D:\Folder`** (patch 2): a drive letter with a name but no backslash is
  joined and offered when the folder exists — the typed row, its icon and what Enter runs all show
  the joined path. Windows read the line as a drive-relative path, which is almost never what was
  meant. `D:` alone and `D:\Folder` stay as they are.
- **`cmd:` and `powershell:` run the rest in that shell** (patch 2): `cmd:ipconfig` starts Command
  Prompt with `/k ipconfig` (the window stays so the output can be read), `powershell:Get-Date`
  starts Windows PowerShell with `-Command`, and a bare `cmd:` / `powershell:` just opens the shell.
  Ctrl+Shift+Enter elevates it the same way, and the typed line still goes into the history.

### rtaskmgr (the task manager, numbers)

- **Disk activity is honest now** (patch 2): the `% Disk Time` counter lies on many NVMe drives — a
  steady 0% while data clearly moves. The number now comes from `% Idle Time` (100 − idle, the way
  Task Manager effectively derives it); `% Disk Time` stays as the fallback when the idle counter is
  absent.
- **Compressed memory reads from `Memory\Compressed Bytes`** (patch 2): the old path looked for a
  "Memory Compression" process, which a toolhelp snapshot never lists, so the field often stayed
  empty. The counter is read directly; the process lookup remains as a fallback.
- **Phantom RAM slots are dropped** (patch 2): the report saw 3 of 5 slots where the board has 2 of
  4. When the SMBIOS module sizes cannot all fit the memory the firmware itself reports as installed
  (`GetPhysicallyInstalledSystemMemory`), the smallest, least-attributed entries go until the sum
  fits — an impossible total is the signature of a phantom. A sane table is left untouched.

### rtaskmgr (the task manager, Tinkers page)

- **"Clean temp files now"** (patch 2): a one-time action that empties `%TEMP%` and `C:\Windows\Temp`
  without the Recycle Bin — files held by running programs are skipped and counted, and the result
  names how much was freed. A confirmation warns that nothing goes to the bin; the page shows the
  cached size of both folders (refreshed at most every 30 s, so the tick stays cheap).
- **"Fast file transferring"** (patch 2): the switch that flips the explorer's pastes to the shell's
  copy engine (see above). State reads from the same marker file, so the row tells the truth across
  apps.
- **"Pause updates until 2070"** (patch 2): writes the Windows Update policy `NoAutoUpdate=1` plus the
  Settings app's own pause window (feature/quality/expiry at `UX\Settings`, end time 2070-01-01) so
  nothing installs itself; turning it off deletes the policy values and restores the old behavior.
- **"Turn off Defender protection"** (patch 2): writes the Defender policies and asks PowerShell's
  `Set-MpPreference` to drop real-time protection; Tamper Protection may refuse or restore it, and
  the row reports what actually happened. Turning it back on deletes the policies and re-enables
  real-time protection. **It asks twice** — a warning about what stops being scanned, then a final
  "are you absolutely sure?" — before anything is written.
- **Update frequency and "Refresh now" live in the "…" menu on every page** (patch 2): the control
  existed before, but only on the Performance page's right-click, so every other page looked like it
  had none. The "View" section now carries "Refresh now" and the update speed everywhere, and the
  speed list gained the "once every 2 seconds" step (0.5/s) the report asked for, between the
  once-a-second and the once-every-4-seconds steps. The Performance page's own right-click now uses
  the same View section (it kept an older four-item speed list without the 2 s step).
- The undo pass ("undo everything from here") now knows the new rows, so uninstalling the task
  manager reverses the fast-copy switch, the Defender policies and the update pause as well.

### rtaskmgr (the task manager, names and menus)

- **WinRust's own processes wear real names** (patch 2): every plugin exe now carries a version
  description, so the process list reads "Task Manager (WinRust)", "File Explorer (WinRust)",
  "Taskbar (WinRust)", "Desktop Shell (WinRust)", "Search and Run (WinRust)", "Disk Usage (WinRust)"
  and so on instead of raw image names like "rust-explorer", "topbar" or "rs-shell" — the file's
  description is what the task manager and Explorer's details column show. `rs-wallpaper` had no
  version resource at all and gained one; `oxid-settings` reads "Oxid Dock (WinRust)" now.
- **"CPU cores" gained "Select cores…"** (patch 2): the third item opens a pop-up with one checkbox
  per physical core — "Core 0 (CPU 0, CPU 1)" on a hyperthreaded CPU, so whole physical cores are
  picked with one click — plus, for SMT machines, a "Logical processors" sub-list with every single
  CPU. Picking a checked entry takes its cores away from the process; a pick can never leave the
  process with no cores at all. "All cores" resets, exactly like the system Task Manager's own
  affinity picker, which this pop-up was modeled on.
- **The row hover follows the pointer, not the index it used to be** (patch 2): rows change under a
  still mouse (a process exits and the list shifts up), and the old index lit a row the pointer had
  left long ago. After every list refresh the hover is recomputed from where the pointer actually is.
- **The window and the tray tip say "(WinRust)"** (patch 2): the title was plain "Task Manager" (so
  taskbar, Alt-Tab and the expanded rows of the task manager itself carried no mark) and the tray tip
  still read "Task Manager (Rust)". Both match the process name now — and the single-instance lookup,
  which finds the running window by that same title, was changed with it.

### rust-settings

- **Pick lists clear their hover when the pointer leaves an item's vertical area** (patch 2): an
  open drop-down used to keep the last item it crossed lit (`it.or(old)`), so a row glowed from far
  away; now only the item under the pointer is lit, everywhere a list opens.
- **The window title carries the mark** (patch 2): "Settings" is the same title Windows' own
  Settings shows; the taskbar and Alt-Tab read "Settings (WinRust)" now. The photo viewer's title
  ("photo.jpg (1/8)  - Photo viewer") ends in "Photo viewer (WinRust)" in both of its shapes.

### debloat.exe and the installer (the user's own kill list, integrated)

- **"Services debloater"** (patch 2): the user's own service kill list became debloat.exe's
  `services` group and a Tinkers row. On: 22 services go disabled with their old start modes saved
  first (the 20 from the script plus Edge's two background updaters), the Edge updater processes are
  stopped and its update folder is deleted — the one deliberate non-restore: Edge recreates the
  folder itself when it needs an update, and the description says so. Off: every service returns as
  it was. The script's `msedge.exe` kill and `explorer.exe` restart were left out on purpose — only
  the five updater exes are stopped, and the toggle reports "some services need a reboot" instead of
  killing the shell under the user.
- **"Hibernate everywhere"** (patch 2): the script's sections 3-4 as one reversible row — hibernation
  and fast startup on (both old values remembered), the physical power button hibernates on AC and
  battery (the current 0-3 indexes are read, remembered and restored; an unreadable value is left
  alone), and a "Hibernate" shortcut with Ctrl+Alt+H lands on the desktop (its real path is taken
  from PowerShell, so a OneDrive-redirected desktop is recorded correctly; undo removes exactly that
  file).
- **"Remove the 'Activate Windows' watermark"** (patch 2): the script's section 5 as a reversible
  row — the desktop stops painting the text, activation notifications are muted, the two licensing
  services (`LicenseManager`, `sppsvc`) are disabled with their modes saved, and their four
  `SvcRestartTask*` tasks join the undo whitelist. No shell restart — the text disappears after the
  next sign-out. The description carries the script's own Store/Office licensing warning.
- **The undo journal grew three audited entry kinds**: `hib|off`, `pwr|<ac|dc>|<0-3>` (a planted
  line cannot set an arbitrary button action) and `shortcut|<path>` (only our own `Hibernate.lnk`
  inside a folder named `Desktop` parses at all). The state check recognizes another hand: three of
  five by-default-on kill-list services disabled, an existing `Hibernate.lnk`, or a set
  `NotificationDisabled` read as "already set, not from here" — the user ran the .bat themselves.
- **The installer carries the same option** (patch 2): a "Services debloater" row in the Cleanup
  group next to "Turn off the junk". Its installed state is the group's undo file, so toggling it
  from the Tinkers page reflects in the installer too; it copies `debloat.exe` itself when neither
  the task manager nor "Turn off the junk" put one anywhere, and the installer window grew one row
  for it (the layout assertion is compile-time).

### the installer and winrust-common (the Settings choice)

- **WinRust Settings no longer replaces the system one by default** (patch 2, F3): without an
  explicit choice, Win+I and every `ms-settings:` address open Windows' own Settings. The choice
  marker flipped meaning — `winrust-settings-own.txt` now stands for "rust-settings opens", and
  the old `winrust-settings-native.txt` is swept away wherever the choice is read, because what it
  said is the default now. The bar's gear keeps opening WinRust Settings either way, and the bar's
  "Win+I opens" row keeps working unchanged (the same choice, written the other way round).
- **The installer grew the toggle**: a check row under the mode cards on the first page — "WinRust
  Settings replaces the system one (Win+I)", off by default, committing on click like the bar's
  own row. A test pins the polarity: nothing recorded → Windows' own Settings.

### winrust-common and topbar (WinRust Settings' own shortcut)

- **Ctrl+Alt+I opens WinRust Settings** (patch 2, F4): a new shortcut action
  `shell.open_winrust_settings` with that default, dispatched straight to rust-settings whatever
  the "Win+I opens" choice says (when rust-settings is not installed, the usual fallbacks still
  end at Windows' own Settings). Win+I itself keeps following the choice — the new action only
  adds a way in, it takes nothing over. The shortcut editor lists it like any other row, and the
  shell-hotkey test pins both defaults: Win+I → Settings, Ctrl+Alt+I → WinRust Settings.

### rust-settings (the open list only takes clicks where it is drawn)

- **No more phantom picks from the unfold** (patch 2, F7): an open drop-down list (the resolution,
  the output device, the power plan…) unfolds away from its row over the page, and while the fold
  was still travelling, a click below its edge resolved to an item that was not drawn yet — on the
  page behind the list, that felt like a hit on nothing. The click window now follows the picture:
  draw and hit-test share one `pick_view`, so until the fold reaches a spot those pixels belong to
  the page (the rows beneath included), and with animation effects off the list is whole from its
  first frame, as before. The Apps page's own click paths (the rows, the search chip, the tiles,
  the two-step uninstall) were swept at the same time and were already exact; a test pins the
  drawn-only window.

### winrust-common and every window (the backdrop is a picture, not a per-frame redraw)

- **The stutter under the animations is gone** (patch 2, F8): the painted styles' backdrop — the
  Road lattice of hand-cut ivory triangles, the Ruby gloss — was redrawn from scratch on every
  repaint that was not a wheel scroll: each slider drag move, each hover, every frame of the open
  drop-down's unfold ran thousands of anti-aliased GDI+ polygons again. The backdrop is now drawn
  once into a cached picture (keyed by style, accent, size and scale; the three most recent
  surfaces stay warm, so the bar, its flyouts and the settings editor can share a process) and a
  repaint blits it. A test pins the once-then-blit behavior; nothing visible changes — the same
  picture, just not re-painted every frame.

### rust-settings and the taskbar (the taskbar's full settings, reachable from Settings)

- **"All taskbar settings…" in Personalization** (patch 2, F9): the WinRust taskbar's own settings
  window holds sections this page's cycles do not reach, and until now it opened only from the bar's
  right-click. Personalization's taskbar rows now end with an entry that opens it: when the bar is
  running, Settings wakes it over a registered message ("WinRustOpenBarSettings") and the bar shows
  the editor or brings it to the front; with no running bar, the editor opens on its own from the
  installed taskbar. The entry appears only when the taskbar is installed, and a test pins the row's
  presence against the install check.

### topbar (the tray corner menu)

- **Right-click on an empty tray slot opens the tray corner menu** (patch 2, G1): the empty slots
  of the tray strip answered nothing — the task manager and the taskbar's settings took a walk to
  the start menu or the bar's right-click. An empty slot now shows the pair Windows 11 shows on the
  taskbar corner — Task Manager and Taskbar settings — on the same painted menu layer as the bar's
  right-click menu; the tray icons' own menus and the chevron's icon manager stay as they were. A
  test pins the pair. (Tracker hygiene: H1 "wifi+sound menu hides what cannot work" is verified
  done — the quick panel's tiles are filtered by this PC's radios via `tile_caps`/`visible_order`,
  now pinned by a test — and H2 "gear opens WinRust settings" is verified done — the gear's click
  has opened WinRust Settings when installed, the bar's editor otherwise, since #852.)

### rust-settings and topbar (the desktop menu, the bin button, the honest hint)

- **"Open command prompt here" and its administrator variant on the desktop's right-click, plus a
  "NVIDIA Control Panel" row** (patch 2, G5/G7): the Right-click menu page of WinRust Settings grew
  a desktop section that writes plain shell verbs under
  `HKCU\Software\Classes\Directory\Background\shell` — both rows run cmd on the folder that was
  clicked, the administrator variant is the "runas" verb with an empty DelegateExecute (the
  documented elevation recipe) and a HasLUAShield, and the NVIDIA row appears only when
  nvcplui.exe of a stock driver install is on disk and launches it. Toggling off deletes the key
  whole, and the uninstaller removes exactly our three verb keys. Pinned by a test on the specs.
- **The bar's bin button answers its right-click** (patch 2, G6): left-click opens the Recycle
  Bin (like its icon always did) and right-click shows Open and Empty Recycle Bin. The order is
  pinned by a test.
- **The bar menu's settings row no longer advertises a dead key** (patch 2, H3): it fell back to
  the fixed "Win+I" hint even when the shortcut was switched off. Untouched shows "Win+I" (the
  combo's own text), rebound shows the new combo, switched off shows no hint — and the row still
  opens the settings. Pinned by a test on all three states.

### rust-search (the stores), and the bar settings' record

- **The painted title bars answer right-click with the system menu** (patch 2, G2/G3/G4): the mod
  store and the app store draw their own title bars and answered nothing on a right-click of them
  — the standard menu a real title bar offers was out of reach there, the one gap in "the system
  menu is reachable everywhere" (every framed window of the suite, its dialogs included, has it
  from Windows; the recorder's pill and the clipboard panel answer with menus of their own and
  keep those). A right-click on the painted caption now shows the real system menu — Restore,
  Move, Size, Minimize, Maximize and Close, Windows' own labels and enable states — and the pick
  goes to the window as WM_SYSCOMMAND, so the window's own handling does the work: minimize and
  close behave like their glyphs, and Alt+Space keeps its way in (`common/sysmenu.rs`, the pick's
  dispatch pinned by a test).
- **H5 "the bar settings' scroller and keys" is verified done, no change needed**: the editor
  scrolls with the wheel, an autoscroll anchor on the middle button, and home/end; the keys are
  Up/Down across the live rows (captions skipped, the ends held), Left/Right within a row of
  choices, Enter/Space to switch, Tab between the two sides, Esc clearing the search before it
  closes, and typed text searching — the scroll clamping and the focus-follows-keys are pinned by
  the editor's own tests (`scrolling_keeps_the_focused_row_in_view`,
  `keys_skip_captions_and_stop_at_the_ends`, `a_tall_note_pushes_the_rows_after_it_down`).

## Patch 1 — 2026-12-22 (open as PR #1515)

Focus: the rough edges of daily use — clipboard, task manager numbers, keyboard handling, context
menus, time formats, window sizes and the bar's own menu. One line per change; every change of this
patch is listed.

### topbar (the bar)

- The bar's right-click menu no longer offers **"Remove Windows junk (irreversible)"** — the junk
  remover stays where it belongs, in the installer's own settings (`plugins/purge`, untouched).
  Its `available()` row dimming and the launch helpers for it are gone with it (`launch.rs`).
- The bar's right-click menu no longer offers **"Close the bar"**. Clicking it never actually closed
  the bar (the row only closed the menu), so the whole "close the bar" machinery is removed with the
  row: the menu item, its danger styling (menu and the bar settings' editor), the handoff engine's
  real-system glue (`close_bar`, `RealCloseEnv`, `stop_with_arg`, `wait_exit`, `EXPLORER_WAIT_TICKS`),
  the `CLOSE_HOST` window message and the `CLOSING` guards. The tray host teardown the bar needs on
  exit stays (`release_host` from `WM_DESTROY`), and a saved `topbar-barmenu.txt` that still names
  `purge` or `close` skips those lines as unknown.
- The bar menu's default breaks follow the shorter catalog (two dividers instead of four), and the
  catalog is 13 items. The opacity row stays and is hidden or removed with the same ✕ chip in the
  bar settings' menu editor as every other row.
- **Clipboard panel (Win+V)**: pinned text entries now survive the bar. They are saved to
  `%APPDATA%\topbar-clipboard-pins.txt` (one entry per line, `\n` / `\r` / `\\` escaped) on every pin
  change, unpin, remove and delete, and are read back when the bar starts. Unpinned history and
  images stay in memory only, and copies a password manager marks private never reach the file (they
  never reached the history). Round-trip tests included.
- **Clipboard panel takes Windows' own history in**: the first time the panel opens, the shell's
  clipboard history (WinRT `Clipboard::GetHistoryItemsAsync`, on a worker thread) is merged into the
  panel — its recent texts appear next to WinRust's own, a copy already in the panel keeps its place
  and its pin, and the shell's history being switched off means a silent no-op. The shell's images
  are not imported: they are streams WinRust would have to decode a second time, and the panel
  already keeps its own. Copies the shell excludes (password managers) never reach the panel.
- The **bar settings window maximizes again**: it was created with `WS_MAXIMIZEBOX` stripped, so its
  title bar had no maximize button and double-clicking the title did nothing; it already re-laid
  itself out on every `WM_SIZE`, so only the style was in the way.

### wintools (Event Viewer)

- Event timestamps follow the system's short-time format: a 12-hour locale shows
  `2026-12-14 1:11:12 PM` instead of the hardcoded `13:11:12`. The date stays ISO.

### wintools (notepad)

- **The notepad's tabs come back** (patch 2): closing the window writes the tab bar to
  `%LOCALAPPDATA%\WinRust\notepad-tabs.txt` (`active=` plus one `tab=` line per tab in bar
  order), and a bare start reopens the same files in the same order with the same one active —
  the pattern the explorer's tab session already uses. A launch that names a file keeps opening
  what was asked; tabs whose file is gone are dropped at restore, network paths are kept
  without probing (a dead server must not slow the start), and untitled tabs — no file behind
  them — are not remembered. The session is recorded at `WM_DESTROY`, so every real exit (the
  File menu, the last tab's cross, `close_all`) writes the bar the way it really was, with the
  active tab tracked by its file even when the bar's spelling of the path differs.

### rtaskmgr-win32 (Task Manager)

- The **App history** page shows its time column in the user's own time format instead of the
  hardcoded 24-hour `13:11`. The stored history file keeps its sortable 24-hour format.
- **Compressed memory** is read now: the store process is looked up by its real name
  (`MemCompression`) as well as the display name, so the memory page's "In use (compressed)" line
  actually appears instead of staying at 0.
- **Slots used** now counts the SMBIOS type 17 structures (one per physical memory position, empty
  or not) instead of summing the type 16 device counts, which some boards overstate — the row
  matched the real slot count again (the type 16 sum stays as the fallback for tables without any
  type 17, as on some VMs).
- The page once called **"Speed" is "Tinkers" now** — the rows on it are not all speed hacks, and
  the old name said nothing. The page title and the memory hint that points at the page were
  renamed with it (the CPU's own "Speed" readout on the Performance page is untouched).
- The Tinkers page no longer lies after a reinstall: groups whose undo files are gone but whose
  artifacts are still on the system show **"already set, not from here"** instead of a blind Off.
  Detection reads the real state per group — the hosts block marker, the known updater services
  sitting disabled, the Defender exclusion paths in the registry (registry groups were covered by
  `tweaks::already_set` before; these three were not). The markers search has a host test.

### rust-explorer (file manager, Recycle Bin, desktop)

- **Sorting remembers each folder** (patch 1): a column click or a "Sort by" pick stores the folder's
  own column and direction in `%APPDATA%\rust-explorer\folder-sorts.txt` (newest 400 folders kept),
  and a folder opens with the sort it was left in, like Explorer's per-folder views. A folder without
  a line opens with the global default (`sort.txt`).
- **"Set as default sort"** stands in the Sort by menu: the current sort becomes what folders without
  their own remember use, and the per-folder remembers give way to it — the explorer-wide place to
  set defaults the patch list asked for.
- **Sorting by date, type or size interleaves folders and files** the way Explorer does: folders
  first is now only the name sort's rule. The "Folders first" switch takes the rule off the name
  sort as well (unchanged meaning: off = everything mixed). The folders-first tests were rewritten
  for the new rule.
- **"This PC" is back on the desktop**: the desktop keeps it next to the Recycle Bin, named by its
  shell address like the bin's row, with its own icon and localized label, and it opens This PC in
  WinRust's own window. View → "Show This PC" on the desktop switches it off, and Settings →
  Personalization has the same switch ("This PC on the desktop") — the file manager's desktop shows
  it unless the marker stands, which is the other way around from before: the shortcut is kept, not
  removed. This PC rows are not picked up by select-all, copy or drag, like the bin's.
- **The view button works on This PC**: This PC opens as a **grid now** (like Windows' This PC) and
  the toolbar View button, the View menu and Ctrl+Shift+1..6 all switch it — between the grid and
  the details table with the free/total columns. The choice is This PC's own (a marker file of its
  own; folder windows keep their one shared view), and navigation between This PC and folders moves
  the window between the two views cleanly.
- **The sidebar groups fold**: the Quick access heading folds its group (Home, pins, OneDrive, Recycle
  Bin) from its own row, and the This PC row folds its group (drives, "Map network drive", WSL, phones)
  from a chevron on its right; both remember the fold across restarts. The heading and the This PC
  chevron answer the pointer.
- **The sidebar can go away entirely**: the folder menu's new "Navigation pane" switch hides the left
  pane (the saved width comes back with it), and a second switch ("'Map network drive' row") removes
  that row from the pane without touching the rest.
- **The selection highlight spans the whole file bar**: the details row highlight used to be a card
  inset by margins on all sides, so it visibly ended short of the row's own line; it now covers the
  full row band edge to edge, and the hover hit area matches what is drawn.
- **"Show more options" is "System menu" now**, in every language.
- **The system menu no longer fails on machines with slow shell extensions**: it waited at most 4
  seconds for the shell to build it and silently cancelled the whole menu when NVIDIA Control Panel,
  Lock Hunter or an antivirus overlay took longer — exactly the machines whose entries never showed.
  It waits up to 30 seconds now, and Esc still closes the wait at once.
- **The explorer window stays alive while the system menu is up**: the wait pumps mouse-move, cursor
  and key-release messages as well, so the window keeps painting its hovers and keeps the right
  pointer instead of sitting under the menu with a stalled look and a loading cursor.

### rust-settings

- **The Apps page's search no longer takes the keyboard hostage** (patch 2): opening the page does
  not pop the search box and focus it anymore. A "Search (Ctrl+F)" chip stands in the title where the
  box used to be — clicking it (or Ctrl+F, as before) opens the box focused; until then the keyboard
  works on the list and everywhere else.
- **The About tile is a circle with its question mark again** (patch 2): the bare info mark read as
  an empty circle — the dot stroke was 0.1 grid units long. The glyph now draws a real "?" with its
  dot.
- **The Apps list hit box audit** (patch 2): the report said clicks outside the centered list still
  landed on an app. The hit test and the drawn cards share the exact same geometry (`col()` for the
  column, exact row bands, nothing mapped past the last row) in the current build — the report
  predates the upstream merge. Re-test on the new binary; if it still reproduces, the window size
  and a screenshot will pin it.

### rust-settings (Settings)

- **The arrow keys scroll now**: up and down roll the page's rows (two rows per press), the way the
  wheel does. Before, up and down switched pages.
- **Left and right switch tabs** — with or without Tab held (patch 1: they did nothing on a page).
- **A visible scrollbar** stands on the right edge of a page whose rows do not fit. Patch 1 first
  drew its own thin track and thumb with grab-to-drag and click-to-page; upstream shipped the native
  scrollbar (#1470) while this patch was in flight, so the merge withdraws patch 1's copy and keeps
  the native one — one bar per page, driven by the same `scroll` the wheel and the arrows move.
- **The tile hover is one motion now**: the press effect used to snap to 0 the frame the button came
  up — an instant jump tacked onto the end of the smooth hover — and the tile's hit area did not
  match its drawn (lifted and grown) rectangle, so the hover flickered on and off at the tile's edge.
  The press tweens back out now and the hit area follows the drawn tile.
- **The volume slider's knob stays on its track**: its centre travels a radius inside the bar, so at
  0 and 100 % it no longer hangs half off the end, and the drag mapping uses the same inset (test
  updated).
- **The right-click menu page lists what the system really has**: a handler whose COM server (DLL or
  exe under its CLSID) is not on disk any more — registration left behind by an uninstalled program —
  is left out, instead of showing "every possible thing" the registry ever saw.
- **Personalization has a "This PC on the desktop" switch**: it flips the same marker the file
  manager's View menu writes. The desktop picks it up at its next reload.

### topbar (the bar), continued

- **Airplane mode has its own tray icon now**: while airplane mode is on, the network spot in the
  bar draws the same airplane glyph the quick-settings tile uses, instead of reading the turned-off
  radio as "no network".

### common (winrust-common)

- New `times` module: `time_text` (a SYSTEMTIME in the user's short-time format, with or without
  seconds) and `stamp_display` (a stored history stamp shown in the user's time format, date left
  ISO, junk passes through unchanged). Used by the Event Viewer and the App history page.

### Merging upstream (2026-12-23)

- **Upstream main is merged into the patch**: the repo moved about 90 commits while patch 1 was
  being built (the v0.8.8 line, the explorer message refactor, the native settings scrollbar, the
  Ukrainian language, the Windows 7 style). The patch keeps its full feature set on top of it.
- Upstream's Ukrainian translations now stand on every string this patch touches, and the renamed
  strings carry their own: "Tinkers" → «Твікери», "System menu" → «Системне меню», and the memory
  hint's Ukrainian text points at the Tinkers page.
- The two duplicate features the merge would have shipped twice are resolved: the settings page's
  scrollbar stays upstream's native one (patch 1's copy withdrawn), and the bar menu keeps its
  patch-1 shape (no junk row, no close row) against upstream's additions.
- Merge fixes the build surfaced: the settings' `Op::DeskPc` arm had lost its closing braces to the
  merge (upstream's `Op::WinRustNotifyOnly` arm follows it), upstream's new Argus monitor file
  referenced the `CLOSING` static that patch 1 removed with the close-bar machinery (the guard
  loses that term), and the memory hint's Ukrainian text carried a doubled comma.

### Build and release

- Build-gate fixes: the right-click menu page's server-path parser uses `strip_prefix` now (clippy's
  `manual_strip` rule), and the clipboard-history import drops its redundant `unsafe` wrappers and
  builds pins with `then_some` (clippy's `unused_unsafe` and `unnecessary_lazy_evaluations` rules).
  No behavior change.
- Ship-step fix: the workflow's release step catches the "no release yet" 404 with try/catch now —
  pwsh turns that 404 into a terminating error, so the first ever ship failed right after a green
  build.
- The zh-TW label checker's rule that guarded the bar menu's purge row is gone with the row (patch 1
  removed it; the remover stays in the installer, which has its own QA).
- New **patch build workflow** (`.github/workflows/patch-build.yml`): every push to a `patch-*`
  branch runs the full clippy-and-tests gate, builds everything (plugins, payload, installer), and
  ships `plugin-launcher.exe` as a release named after the branch (the tag moves with the branch
  head, so the download link stays) plus a run artifact. Upstream `build.yml` keeps covering main
  and pull requests.
- **Win+I opens main settings** (verified, no change needed): the shortcut chain opens bare
  `ms-settings:`, which maps to the home grid both in WinRust's own settings and in the Windows
  fallback; a Display page can only come from the desktop menu's explicit "Display settings" row.
  The installed build the report came from predates this.
- **A phone's row names its transfer mode** (patch 2): the Type column of a device row reads
  "File transfer (full storage)" when the device hands out a WPD storage object, "Media transfer
  (media only)" when it answers with capture objects only (a camera, or a phone in photo-transfer
  mode), and the plain "Portable device" when the manager does not open or answer. The mode is
  probed once per device listing, never per painted row; charging-only devices show no row at all,
  as in Explorer.
- A regression pin for the device listing: only This PC children that are folders with no
  file-system attribute and a `\\?\` device parsing name enter the MTP code paths, so lettered
  drives, mapped shares and known folders can never be picked up as devices
  (`lettered_drives_stay_out_of_the_device_paths`).
- **Batch and PowerShell scripts run when they are opened** (patch 2): Enter or "Open" on a
  .bat/.cmd runs it with cmd from its own folder, and a .ps1 runs with PowerShell
  (`-NoProfile -ExecutionPolicy Bypass -File`, a process-local policy so the default Restricted
  setting does not quietly refuse it) — the shell's own "open" verb for .ps1 opened Notepad
  instead. A script's right-click menu carries an always-visible **Edit** row now (the registered
  edit verb, Notepad when the type has none): the shell keeps its Edit verb for these types behind
  Shift, where nobody looks for it. Everything else opens exactly as before.
- **The status line follows the folder** (patch 2): "N items · M selected" repainted only on a
  selection change, so after navigating from folder A to folder B the strip kept showing A's
  counts until the next click. The folder load invalidates the strip now (`ui::status_dirty` in
  `load_rows`), and every navigation — tabs, This PC, phones, zips, search — repaints it with the
  rows on screen.
- **Shell pastes show WinRust's own progress dialog** (patch 2): every paste that the shell's copy
  engine takes — a clash, a phone, a cross-drive move, the "Fast file transferring" switch — used
  to run under the engine's own dialog. Now the engine's `IFileOperationProgressSink` (the sink
  Recycle-Bin deletes already use) feeds the job's dialog: the same bytes-and-percent numbers the
  engine would show, per-file counts without folders, the file being worked on, and Pause, Resume
  and Cancel reaching the engine from the sink's callbacks. The shell keeps its conflict and error
  boxes and its undo; its progress dialog is silenced (`FOF_SILENT`), and when a background job
  already owns the disks, the shell keeps its own dialog as before. The portable conflict prompt
  stays on the calling thread (dialogs cannot open on the job's worker), resolved before the
  dialog opens. Pinned by `a_shell_paste_shows_in_the_job_and_the_sink_counts_it` and
  `skipped_items_are_not_counted_and_plain_pastes_prompt_nothing`.

### wiztree (WinRust Disk)

- **The treemap follows the window** (patch 2): the disk view laid itself out from the live client
  rect but nothing asked it to repaint after a size change — dragging the frame or maximizing kept
  the old layout on screen, the strips the resize exposed were never drawn at all (the window
  erases nothing itself), and a hover highlight could survive the resize on a cell it no longer
  covers. The window now re-lays the map on every size change and the hover starts clean. Pinned
  by `treemap_relays_out_into_every_window_size`.

### rust-search (the issue window)

- **"Report an issue" follows its window** (patch 2): the window was a 520×460 popup with a
  hand-drawn caption — fixed on screen no matter the display, with the two edit fields pinned at
  fixed coordinates. It has a real frame now (native title bar, resize edges, maximize), the title
  moved into that frame, and the edits grow with the window while the submit row and the browser
  note hang off the bottom edge; the window never shrinks below its original size
  (`WM_GETMINMAXINFO`). Pinned by `issue_window_relays_out_into_every_client_size`.

### Still open in this patch (deliberately)

- The This PC drives' context menu stays the two rows it has (open, properties) — the report calls
  it good for now.
- Images from the shell's clipboard history are not imported (streams we would decode twice); texts
  and pins are.
- This PC's grid view is the plain icon grid of the list (name and icon); the per-drive free-space
  text of the details table stays a details-view feature.
- A handler switched off on the right-click menu page stays hidden until menus are built again; the
  page's own "takes effect" row says so.

Cross-check status: the full gate — clippy, the explorer tests and the whole build — runs green on
GitHub's Windows runners on every push (the patch build workflow), and the built
`plugin-launcher.exe` ships as the `patch-1` release for testing. This sandbox cannot run the
`windows` crate (it needs more memory than the machine has), so the Windows build is the checker.
