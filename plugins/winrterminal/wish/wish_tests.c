/* wish_tests.c — the host replica test harness for the pure halves (lex, parse, expand, glob)
 * plus end-to-end exec checks that work on the POSIX replica build. Built and run by
 * scripts/verify_replica_r25.sh; never compiled on Windows. */
#include "wish.h"

#include <unistd.h>
#include <sys/wait.h>

static int fails = 0, checks = 0;

#define CHECK(cond) do { checks++; if (!(cond)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_STR(a, b) do { checks++; const char *_a = (a), *_b = (b); if (!_a || strcmp(_a, _b)) { fails++; printf("FAIL %s:%d expected [%s] got [%s]\n", __FILE__, __LINE__, _b, _a ? _a : "(null)"); } } while (0)

/* counts the words of a token chain */
static int tok_words(Tok *t) {
    int n = 0;
    for (; t && t->kind != TK_EOF; t = t->next) if (t->kind == TK_WORD) n++;
    return n;
}

static int tok_kind_at(Tok *t, int i) {
    for (int k = 0; t; t = t->next, k++) if (k == i) return t->kind;
    return -1;
}

/* flattens a word's parts */
static char *word_text(Word *w) {
    Buf b; buf_init(&b);
    for (Part *p = w->head; p; p = p->next) buf_puts(&b, p->text);
    return buf_take(&b);
}

static void test_lexer(void) {
    Tok *t = lex_line("echo hello world");
    CHECK(t && tok_words(t) == 3 && tok_kind_at(t, 3) == TK_EOF);
    lex_free(t);

    t = lex_line("a | b && c || d ; e &");
    CHECK(t && tok_kind_at(t, 1) == TK_PIPE && tok_kind_at(t, 3) == TK_AND && tok_kind_at(t, 5) == TK_OR
          && tok_kind_at(t, 7) == TK_SEMI && tok_kind_at(t, 9) == TK_BG);
    lex_free(t);

    t = lex_line("x > f >> g < h 2> i 2>> j &> k 2>&1");
    CHECK(t && tok_kind_at(t, 1) == TK_OUT && tok_kind_at(t, 3) == TK_APPEND && tok_kind_at(t, 5) == TK_IN
          && tok_kind_at(t, 7) == TK_OUT2 && tok_kind_at(t, 9) == TK_APPEND2 && tok_kind_at(t, 11) == TK_ALL
          && tok_kind_at(t, 13) == TK_DUP21);
    lex_free(t);

    t = lex_line("'lit $X' \"exp $X\" bare\\ esc");
    CHECK(t && tok_words(t) == 3);
    char *s = word_text(t->word);
    CHECK_STR(s, "lit $X");
    free(s);
    s = word_text(t->next->word);
    CHECK_STR(s, "exp $X");
    free(s);
    s = word_text(t->next->next->word);
    CHECK_STR(s, "bare esc");
    free(s);
    lex_free(t);

    /* a quoted empty string still yields one argument */
    t = lex_line("a \"\" b");
    CHECK(t && tok_words(t) == 3);
    s = word_text(t->next->word);
    CHECK_STR(s, "");
    free(s);
    lex_free(t);

    /* 2> only opens a word: inside a word the 2 belongs to the name, the x is its own word */
    t = lex_line("file2>x");
    CHECK(t && tok_words(t) == 2 && tok_kind_at(t, 1) == TK_OUT);
    s = word_text(t->word);
    CHECK_STR(s, "file2");
    free(s);
    s = word_text(t->next->next->word);
    CHECK_STR(s, "x");
    free(s);
    lex_free(t);

    CHECK(lex_line("unterminated 'quote") == NULL);
    CHECK(lex_line("unterminated \"quote") == NULL);
}

static Seg *parse_ok(const char *line) {
    Tok *t = lex_line(line);
    if (!t) return NULL;
    Seg *s = parse_line(t);
    /* the parser takes ownership of words; tokens themselves still need freeing */
    lex_free(t);
    return s;
}

static int seg_count(Seg *s) { int n = 0; for (; s; s = s->next) n++; return n; }
static int pipe_len(Seg *s) { int n = 0; for (Cmd *c = s->cmds; c; c = c->pipe_next) n++; return n; }
static int cmd_argc(Seg *s, int which) {
    Cmd *c = s->cmds;
    for (int i = 0; c; c = c->pipe_next, i++) if (i == which) { int n = 0; for (Word *w = c->argv; w; w = w->next) n++; return n; }
    return -1;
}

static void test_parser(void) {
    Seg *s = parse_ok("echo one two");
    CHECK(s && seg_count(s) == 1 && pipe_len(s) == 1 && cmd_argc(s, 0) == 3);
    seg_free(s);

    s = parse_ok("a | b | c");
    CHECK(s && seg_count(s) == 1 && pipe_len(s) == 3);
    seg_free(s);

    s = parse_ok("a && b || c ; d & e");
    CHECK(s && seg_count(s) == 5);
    CHECK(s->conn == C_AND && s->next->conn == C_OR && s->next->next->conn == C_SEQ);
    CHECK(s->next->next->next->bg == 1);
    seg_free(s);

    s = parse_ok("> emptyfile");
    CHECK(s && pipe_len(s) == 1 && s->cmds->argv == NULL && s->cmds->redirs != NULL);
    seg_free(s);

    s = parse_ok("cat < in > out 2>&1");
    CHECK(s && cmd_argc(s, 0) == 1 && s->cmds->redirs != NULL);
    /* three redirections in order: in, out, dup */
    int nr = 0;
    for (Redirect *r = s->cmds->redirs; r; r = r->next) nr++;
    CHECK(nr == 3);
    CHECK(s->cmds->redirs->kind == R_IN && s->cmds->redirs->next->kind == R_OUT && s->cmds->redirs->next->next->kind == R_DUP21);
    seg_free(s);

    CHECK(parse_ok("a | | b") == NULL);  /* stray pipe */
    CHECK(parse_ok("a >") == NULL);      /* redirect without a file */
}

static void test_expand(void) {
    char *s;
    Word *w = word_new();
    word_add(w, "echo", 0);
    free(expand_word(w));
    word_free(w);

    putenv("WISH_TEST_VAR=hello world");
    Tok *t = lex_line("$WISH_TEST_VAR");
    s = expand_word(t->word);
    CHECK_STR(s, "hello world");
    free(s);
    lex_free(t);

    t = lex_line("${WISH_TEST_VAR}!");
    s = expand_word(t->word);
    CHECK_STR(s, "hello world!");
    free(s);
    lex_free(t);

    t = lex_line("a$WISH_TEST_VAR b");
    s = expand_word(t->word);
    CHECK_STR(s, "ahello world");
    free(s);
    lex_free(t);

    t = lex_line("'a$WISH_TEST_VAR'");
    s = expand_word(t->word);
    CHECK_STR(s, "a$WISH_TEST_VAR"); /* single quotes stay literal */
    free(s);
    lex_free(t);

    t = lex_line("\"n$WISH_TEST_VAR\"");
    s = expand_word(t->word);
    CHECK_STR(s, "nhello world"); /* double quotes expand */
    free(s);
    lex_free(t);

    t = lex_line("\\$WISH_TEST_VAR");
    s = expand_word(t->word);
    CHECK_STR(s, "$WISH_TEST_VAR"); /* the escape keeps the dollar literal */
    free(s);
    lex_free(t);

    t = lex_line("$WISH_NO_SUCH_VAR");
    s = expand_word(t->word);
    CHECK_STR(s, ""); /* missing vars vanish, like bash */
    free(s);
    lex_free(t);

    g_ctx.last_status = 7;
    t = lex_line("$?");
    s = expand_word(t->word);
    CHECK_STR(s, "7");
    free(s);
    lex_free(t);

    static char *pargs[3] = { (char *)"script", (char *)"one", NULL };
    g_ctx.args = pargs;
    g_ctx.nargs = 2;
    t = lex_line("$0:$1:$2");
    s = expand_word(t->word);
    CHECK_STR(s, "script:one:"); /* $2 is out of range: empty */
    free(s);
    lex_free(t);
    g_ctx.args = NULL;
    g_ctx.nargs = 0;
}

static void test_glob_match(void) {
    CHECK(glob_match("*", "anything"));
    CHECK(glob_match("a*", "abc"));
    CHECK(!glob_match("a*", "bac"));
    CHECK(glob_match("a?c", "abc"));
    CHECK(!glob_match("a?c", "abbc"));
    CHECK(glob_match("[abc]*", "dolphin") == 0);
    CHECK(glob_match("[abc]*", "apple"));
    CHECK(glob_match("[!abc]*", "pear"));
    CHECK(!glob_match("[!abc]*", "apple"));
    CHECK(glob_match("[a-c]x", "bx"));
    CHECK(!glob_match("[a-c]x", "dx"));
    CHECK(glob_match("a*b*c", "aXXbYYc"));
    CHECK(glob_match("*.c", "main.c"));
    CHECK(!glob_match("*.c", "main.h"));
    CHECK(glob_match("no-wildcard", "no-wildcard"));
    CHECK(glob_match("*.*", "a.b.c"));
}

static void run_shell(const char *line, char *out, size_t outn, int *status) {
    /* runs wish -c through the built-in exec path in-process by faking stdin? Simpler and
     * closer to the real thing: a child wish runs the line, stdout goes to a pipe. */
    int fd[2];
    if (pipe(fd)) { *status = -1; return; }
    pid_t pid = fork();
    if (pid < 0) { *status = -1; return; }
    if (pid == 0) {
        close(fd[0]);
        dup2(fd[1], 1);
        close(fd[1]);
        char *argv[] = { (char *)"./wish", (char *)"-c", (char *)line, NULL };
        execv("./wish", argv);
        _exit(127);
    }
    close(fd[1]);
    int n = 0, r;
    while ((r = (int)read(fd[0], out + n, outn - 1 - (size_t)n)) > 0) n += r;
    out[n] = 0;
    close(fd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    *status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* ------------------------------------------------- round 29 pure parts --- */

/* expands the ARGUMENT words (everything after the command name) into fields */
static int fields_of(const char *text, Vec *out) {
    Tok *t = lex_line(text);
    if (!t) return -1;
    int n = 0;
    int first = 1;
    for (Tok *tk = t; tk && tk->kind != TK_EOF; tk = tk->next) {
        if (tk->kind != TK_WORD || !tk->word) continue;
        if (first) { first = 0; continue; } /* the command name is not a field */
        expand_word_fields(tk->word, out);
        n++;
    }
    lex_free(t);
    return n;
}

static void test_round29_expand(void) {
    unsetenv("R29V");

    /* field splitting of unquoted expansions */
    shell_setenv("R29V", "a b  c");
    Vec f; vec_init(&f);
    CHECK(fields_of("echo $R29V", &f) == 1);
    CHECK(f.n == 3);
    if (f.n == 3) { CHECK_STR(f.v[0], "a"); CHECK_STR(f.v[1], "b"); CHECK_STR(f.v[2], "c"); }
    vec_free(&f);

    /* quoted expansions never split */
    vec_init(&f);
    fields_of("echo \"$R29V\"", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "a b  c");
    vec_free(&f);

    /* a word glued around an expansion splits at the expansion (bash: three fields);
     * note $R29Vy would read the (unset) variable R29Vy, so the brace form isolates it */
    vec_init(&f);
    fields_of("echo x${R29V}y", &f);
    CHECK(f.n == 3);
    if (f.n == 3) { CHECK_STR(f.v[0], "xa"); CHECK_STR(f.v[1], "b"); CHECK_STR(f.v[2], "cy"); }
    vec_free(&f);

    /* an empty unquoted expansion vanishes; a quoted one stays one empty argument */
    shell_setenv("R29V", "");
    vec_init(&f);
    fields_of("echo $R29V", &f);
    CHECK(f.n == 0);
    vec_free(&f);
    vec_init(&f);
    fields_of("echo \"$R29V\"", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "");
    vec_free(&f);

    /* "$@" makes one field per argument */
    char *argv29[4];
    argv29[0] = (char *)"wish";
    argv29[1] = (char *)"x y";
    argv29[2] = (char *)"z";
    argv29[3] = NULL;
    ctx_set_args(argv29, 3);
    vec_init(&f);
    fields_of("echo \"$@\"", &f);
    CHECK(f.n == 2);
    if (f.n == 2) { CHECK_STR(f.v[0], "x y"); CHECK_STR(f.v[1], "z"); }
    vec_free(&f);
    /* $# and ${#VAR} */
    vec_init(&f);
    fields_of("echo $#", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "2");
    vec_free(&f);
    shell_setenv("R29V", "abcd");
    vec_init(&f);
    fields_of("echo ${#R29V}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "4");
    vec_free(&f);

    /* the ${} operator forms */
    shell_setenv("R29V", "a-b-c");
    vec_init(&f);
    fields_of("echo ${R29V#*-}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "b-c");
    vec_free(&f);
    vec_init(&f);
    fields_of("echo ${R29V##*-}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "c");
    vec_free(&f);
    vec_init(&f);
    fields_of("echo ${R29V%%-*}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "a"); /* %% removes the longest suffix */
    vec_free(&f);
    vec_init(&f);
    fields_of("echo ${R29V:-def}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "a-b-c");
    vec_free(&f);
    unsetenv("R29V");
    vec_init(&f);
    fields_of("echo ${R29V:-def}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "def");
    vec_free(&f);
    vec_init(&f);
    fields_of("echo ${R29V:=assigned}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "assigned");
    vec_free(&f);
    CHECK_STR(shell_getenv("R29V"), "assigned"); /* := writes it */
    vec_init(&f);
    fields_of("echo ${R29V:+alt}", &f);
    CHECK(f.n == 1);
    if (f.n == 1) CHECK_STR(f.v[0], "alt");
    vec_free(&f);

    ctx_set_args(argv29, 1); /* back to no arguments */
    unsetenv("R29V");
}

static void test_round29_arith(void) {
    long long v = 0;
    CHECK(wish_arith_ll("2+3*4", &v) == 0 && v == 14);
    CHECK(wish_arith_ll("(2+3)*4", &v) == 0 && v == 20);
    CHECK(wish_arith_ll("2**10", &v) == 0 && v == 1024);
    CHECK(wish_arith_ll("-7/2", &v) == 0 && v == -3);
    CHECK(wish_arith_ll("7%3", &v) == 0 && v == 1);
    CHECK(wish_arith_ll("1 < 2", &v) == 0 && v == 1);
    CHECK(wish_arith_ll("2 == 2 && 3 > 1", &v) == 0 && v == 1);
    CHECK(wish_arith_ll("0 || 5", &v) == 0 && v == 1);
    CHECK(wish_arith_ll("0x10", &v) == 0 && v == 16);
    CHECK(wish_arith_ll("!0", &v) == 0 && v == 1);
    CHECK(wish_arith_ll("1 << 4", &v) == 0 && v == 16);
    CHECK(wish_arith_ll("1/0", &v) != 0); /* division by zero fails */
    shell_setenv("R29N", "5");
    CHECK(wish_arith_ll("R29N*2", &v) == 0 && v == 10);
    CHECK(wish_arith_ll("R29N+=3", &v) == 0 && v == 8);
    CHECK_STR(shell_getenv("R29N"), "8");
    CHECK(wish_arith_ll("R29N=2", &v) == 0 && v == 2);
    CHECK_STR(shell_getenv("R29N"), "2");
    unsetenv("R29N");
}

static void test_round29_scanner(void) {
    size_t end = 0;
    Vec h; vec_init(&h);
    /* a compound spans lines until the closer */
    CHECK(scan_next_command("if true; then\n echo hi\nfi\n", &end, &h) == 0);
    CHECK(end == strlen("if true; then\n echo hi\nfi\n"));
    vec_free(&h);
    /* an open compound asks for more */
    vec_init(&h);
    CHECK(scan_next_command("for i in 1 2; do\n", &end, &h) == 1);
    vec_free(&h);
    /* && crosses the newline */
    vec_init(&h);
    CHECK(scan_next_command("echo a &&\n echo b\n", &end, &h) == 0);
    CHECK(end == strlen("echo a &&\n echo b\n"));
    vec_free(&h);
    /* a heredoc collects its body */
    vec_init(&h);
    int r = scan_next_command("cat <<E\nline1\nline2\nE\n", &end, &h);
    CHECK(r == 0);
    CHECK(h.n == 1);
    if (h.n == 1) CHECK_STR(h.v[0], "line1\nline2\n");
    vec_free(&h);
    /* an unterminated quote asks for more (no error) */
    vec_init(&h);
    CHECK(scan_next_command("echo 'open\n", &end, &h) == 1);
    vec_free(&h);
    /* comments and quoting do not confuse the keyword count */
    vec_init(&h);
    CHECK(scan_next_command("echo if # not a keyword\n", &end, &h) == 0);
    vec_free(&h);
    vec_init(&h);
    CHECK(scan_next_command("echo \"done in quotes\"\n", &end, &h) == 0);
    vec_free(&h);
}

/* runs [[ text ]] through the parser (the evaluator wants the whole word chain) */
static int eval_dbl(const char *text) {
    Tok *t = lex_line(text);
    if (!t) return -1;
    Seg *segs = parse_line(t);
    if (!segs || !segs->cmds) { lex_free(t); return -1; }
    int rc = dbl_bracket_eval(segs->cmds->argv);
    seg_free(segs);
    lex_free(t);
    return rc;
}

static void test_round29_dblbracket(void) {
    FILE *tf = fopen("t_r29_dbl.txt", "w");
    CHECK(tf != NULL);
    if (tf) fputs("x\n", tf);
    if (tf) fclose(tf);
    CHECK(eval_dbl("[[ -f t_r29_dbl.txt && -d . ]]") == 0);
    CHECK(eval_dbl("[[ -f no_such_file_r29 ]]") == 1);
    CHECK(eval_dbl("[[ \"abc\" == a* ]]") == 0);  /* == globs when the right side is unquoted */
    CHECK(eval_dbl("[[ \"abc\" == \"a*\" ]]") == 1); /* quoted: literal compare */
    CHECK(eval_dbl("[[ 5 -lt 10 ]]") == 0);
    CHECK(eval_dbl("[[ ! -f t_r29_dbl.txt ]]") == 1);
    CHECK(eval_dbl("[[ ( -f t_r29_dbl.txt || -f nope ) && -f t_r29_dbl.txt ]]") == 0);
    CHECK(eval_dbl("[[ -z \"\" ]]") == 0);
    CHECK(eval_dbl("[[ -f t_r29_dbl.txt ]] && -f") == 0); /* the ]] closes the expression */
    unlink("t_r29_dbl.txt");
}

static void test_round29_test(void) {
    {
        char *argv[] = { (char *)"test", (char *)"1", (char *)"-eq", (char *)"1", NULL };
        CHECK(wish_test_argv(argv) == 0);
    }
    {
        char *argv[] = { (char *)"test", (char *)"1", (char *)"-ne", (char *)"1", NULL };
        CHECK(wish_test_argv(argv) == 1);
    }
    {
        char *argv[] = { (char *)"[", (char *)"-n", (char *)"x", (char *)"]", NULL };
        CHECK(wish_test_argv(argv) == 0);
    }
    {
        char *argv[] = { (char *)"[", (char *)"-z", (char *)"x", (char *)"]", NULL };
        CHECK(wish_test_argv(argv) == 1);
    }
    {
        char *argv[] = { (char *)"[", (char *)"a", (char *)"=", (char *)"a", (char *)"]", NULL };
        CHECK(wish_test_argv(argv) == 0);
    }
    {
        char *argv[] = { (char *)"test", (char *)"-d", (char *)".", NULL };
        CHECK(wish_test_argv(argv) == 0);
    }
    {
        char *argv[] = { (char *)"[", (char *)"-f", (char *)"no_such_r29", (char *)"]", NULL };
        CHECK(wish_test_argv(argv) == 1);
    }
    {
        char *argv[] = { (char *)"test", (char *)"a", (char *)"-a", (char *)"", NULL };
        CHECK(wish_test_argv(argv) == 1); /* the empty second word is false */
    }
}


static void test_end_to_end(void) {
    char out[4096];
    int st;

    unlink("t_r25.txt");
    run_shell("echo one > t_r25.txt; echo two >> t_r25.txt", out, sizeof out, &st);
    CHECK(st == 0);
    run_shell("echo -n x >> t_r25.txt", out, sizeof out, &st);
    FILE *f = fopen("t_r25.txt", "rb");
    CHECK(f);
    char buf[256] = { 0 };
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f) fclose(f);
    CHECK_STR(buf, "one\ntwo\nx");
    (void)n;
    unlink("t_r25.txt");

    run_shell("echo hi | tr h H", out, sizeof out, &st);
    CHECK(st == 0);
    CHECK_STR(out, "Hi\n");

    run_shell("echo a; echo b", out, sizeof out, &st);
    CHECK_STR(out, "a\nb\n");

    run_shell("false && echo no || echo yes", out, sizeof out, &st);
    CHECK_STR(out, "yes\n");
    CHECK(st == 0);

    run_shell("true && echo sure", out, sizeof out, &st);
    CHECK_STR(out, "sure\n");

    run_shell("echo $?", out, sizeof out, &st);
    CHECK_STR(out, "0\n"); /* the echo above succeeded, and $? follows the last status */

    run_shell("sh -c 'exit 3'; echo $?", out, sizeof out, &st);
    CHECK_STR(out, "3\n"); /* $? propagates across the segment */

    run_shell("export WISH_E2E=v; sh -c 'echo $WISH_E2E'", out, sizeof out, &st);
    CHECK_STR(out, "v\n"); /* export reaches the children */

    run_shell("cd /; pwd", out, sizeof out, &st);
    CHECK_STR(out, "/\n");

    run_shell("nosuchcommand_xyz 2>/dev/null", out, sizeof out, &st);
    CHECK(st == 127); /* not found: bash's status */

    /* globs against a scratch folder */
    system("mkdir -p g_r25 && : > g_r25/a1 && : > g_r25/a2 && : > g_r25/b3");
    run_shell("echo g_r25/a*", out, sizeof out, &st);
    CHECK_STR(out, "g_r25/a1 g_r25/a2\n"); /* sorted */
    run_shell("echo g_r25/[ab]1", out, sizeof out, &st);
    CHECK_STR(out, "g_r25/a1\n");
    run_shell("echo g_r25/*.nomatch", out, sizeof out, &st);
    CHECK_STR(out, "g_r25/*.nomatch\n"); /* unmatched patterns stay literal */
    run_shell("'echo' 'lit*'", out, sizeof out, &st);
    CHECK_STR(out, "lit*\n"); /* quotes disable globbing */
    system("rm -rf g_r25");
}

static void test_utils(void) {
    char line[64];
    strcpy(line, "ls \033[A\033[B tail");
    wish_strip_escapes(line);
    CHECK_STR(line, "ls  tail");
    CHECK(wish_strcasecmp("Abc", "aBC") == 0);
    CHECK(wish_strcasecmp("Abc", "aBCd") != 0);
}

static void test_utf(void) {
    /* the codec must exist on the host too: a missing definition only shows up at the
     * Windows link step, which is exactly what the first CI runs found */
    wchar_t h[6] = { 'h', 'e', 'l', 'l', 'o', 0 };
    char *u8 = wish_utf8(h);
    CHECK_STR(u8, "hello");
    free(u8);

    /* UTF-8 -> UTF-16 -> UTF-8 round trips (1..4 byte chars, one of each) */
    const char *cases[] = {
        "plain",
        "caf\xc3\xa9",           /* é, 2 bytes */
        "\xe2\x82\xac",          /* euro sign, 3 bytes */
        "\xe4\xb8\xad",          /* CJK, 3 bytes */
        "\xf0\x9f\x98\x80",      /* emoji, 4 bytes -> surrogate pair */
        "a\xe4\xb8\xad\xf0\x9f\x98\x80z" /* mixed */
    };
    for (int i = 0; i < 6; i++) {
        wchar_t *w = wish_utf16(cases[i]);
        CHECK(w != NULL);
        char *back = wish_utf8(w);
        CHECK_STR(back, cases[i]);
        free(w);
        free(back);
    }

    /* the emoji really encodes as D83D DE00 */
    wchar_t *w = wish_utf16("\xf0\x9f\x98\x80");
    CHECK(w && w[0] == (wchar_t)0xD83D && w[1] == (wchar_t)0xDE00 && w[2] == 0);
    free(w);

    /* invalid UTF-8 is rejected, never mangled */
    CHECK(wish_utf16("\xc0\x80") == NULL);          /* overlong NUL */
    CHECK(wish_utf16("\xed\xa0\x80") == NULL);      /* encoded surrogate */
    CHECK(wish_utf16("\xf4\x90\x80\x80") == NULL);  /* beyond U+10FFFF */
    CHECK(wish_utf16("\xe4\xb8") == NULL);          /* truncated */
    CHECK(wish_utf16("\x80") == NULL);              /* stray continuation */
    CHECK(wish_utf16(NULL) == NULL);

    /* surrogate pair decodes back to the emoji; a lone one is refused */
    wchar_t pair[3] = { 0xD83D, 0xDE00, 0 };
    char *e = wish_utf8(pair);
    CHECK(e && strlen(e) == 4 && memcmp(e, "\xf0\x9f\x98\x80", 4) == 0);
    free(e);
    wchar_t lone[2] = { 0xD83D, 0 };
    CHECK(wish_utf8(lone) == NULL);

    /* empties stay empty but non-null */
    wchar_t empty[1] = { 0 };
    char *ee = wish_utf8(empty);
    CHECK(ee && ee[0] == 0);
    free(ee);
    wchar_t *we = wish_utf16("");
    CHECK(we && we[0] == 0);
    free(we);
}

int main(void) {
    g_ctx.pid = (unsigned long)getpid();
    test_lexer();
    test_parser();
    test_expand();
    test_glob_match();
    test_utils();
    test_utf();
    test_round29_expand();
    test_round29_arith();
    test_round29_scanner();
    test_round29_dblbracket();
    test_round29_test();
    test_end_to_end();
    printf("wish tests: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
