/* wish_exec.c — the executor and the builtins.
 *
 * Windows path: every external command runs through CreateProcessW with explicit inherited
 * stdio handles (STARTF_USESTDHANDLES); pipelines are chains of anonymous pipes; a builtin that
 * sits in a pipeline or carries a redirection runs in a child copy of wish itself
 * (`wish.exe --exec <name> <args...>` with the handles already wired), because Windows has no
 * fork. A plain builtin (no pipes, no redirections) runs in-process.
 *
 * POSIX path (the host replica build): fork/exec/pipe, builtins inside pipelines via fork.
 * No platform code leaks into lex/parse/expand/glob. */
#include "wish.h"
#include "../wutils/wu_applets.h" /* the wave-1 applet table, shared with wutils.exe */

#include <errno.h>
#include <ctype.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <process.h>
#include <io.h>      /* _dup/_dup2/_open_osfhandle: the in-process capture redirects fd 1 */
#include <fcntl.h>   /* _O_WRONLY for _open_osfhandle */
#include <stdint.h>  /* intptr_t for _open_osfhandle */
#else
#include <unistd.h>
#include <strings.h>
#endif

int g_quit = 0;
int g_interactive = 0;
int g_busy = 0; /* a child/pipeline is running: the Ctrl+C handler stays quiet then */

#ifdef _WIN32
#define WISH_PATH_SEP ';'
#define WISH_DIR_SEP  '\\'
#else
#define WISH_PATH_SEP ':'
#define WISH_DIR_SEP  '/'
#endif

/* ------------------------------------------------------------------ builtins --- */

enum {
    B_NONE = 0, B_CD, B_PWD, B_ECHO, B_EXIT, B_EXPORT, B_UNSET, B_ENV, B_SET,
    B_WHICH, B_TYPE, B_CLEAR, B_HELP,
    B_TEST, B_PRINTF, B_READ, B_EVAL, B_SOURCE, B_LOCAL, B_DECLARE, B_SHIFT, B_BREAK, B_CONTINUE, B_RETURN
};

static int builtin_id(const char *name) {
    if (!name) return B_NONE;
    if (!strcmp(name, "cd")) return B_CD;
    if (!strcmp(name, "pwd")) return B_PWD;
    if (!strcmp(name, "echo")) return B_ECHO;
    if (!strcmp(name, "exit")) return B_EXIT;
    if (!strcmp(name, "export")) return B_EXPORT;
    if (!strcmp(name, "unset")) return B_UNSET;
    if (!strcmp(name, "env")) return B_ENV;
    if (!strcmp(name, "set")) return B_SET;
    if (!strcmp(name, "which")) return B_WHICH;
    if (!strcmp(name, "type")) return B_TYPE;
    if (!strcmp(name, "clear")) return B_CLEAR;
    if (!strcmp(name, "help")) return B_HELP;
    if (!strcmp(name, "test") || !strcmp(name, "[")) return B_TEST;
    if (!strcmp(name, "printf")) return B_PRINTF;
    if (!strcmp(name, "read")) return B_READ;
    if (!strcmp(name, "eval")) return B_EVAL;
    if (!strcmp(name, "source") || !strcmp(name, ".")) return B_SOURCE;
    if (!strcmp(name, "local")) return B_LOCAL;
    if (!strcmp(name, "declare") || !strcmp(name, "typeset")) return B_DECLARE;
    if (!strcmp(name, "shift")) return B_SHIFT;
    if (!strcmp(name, "break")) return B_BREAK;
    if (!strcmp(name, "continue")) return B_CONTINUE;
    if (!strcmp(name, "return")) return B_RETURN;
    return B_NONE;
}

/* is the first word a shell function? */
static int first_word_is_function(Cmd *c) {
    if (!c->argv || !c->argv->head) return 0;
    return func_body(c->argv->head->text) != NULL;
}

static int first_word_is_builtin(Cmd *c) {
    if (!c->argv || !c->argv->head) return 0;
    return builtin_id(c->argv->head->text) != B_NONE;
}

static int bi_cd(char **argv) {
    const char *target = argv[1];
    char cwd[4096];
    char *old = NULL;
#ifdef _WIN32
    if (_getcwd(cwd, sizeof cwd)) old = wish_strdup(cwd);
#else
    if (getcwd(cwd, sizeof cwd)) old = wish_strdup(cwd);
#endif
    if (!target) {
        target = getenv("HOME");
        if (!target) { fputs("wish: cd: HOME is not set\n", stderr); free(old); return 1; }
    }
    if (!strcmp(target, "-")) {
        target = getenv("OLDPWD");
        if (!target) { fputs("wish: cd: OLDPWD is not set\n", stderr); free(old); return 1; }
        puts(target);
    }
#ifdef _WIN32
    wchar_t *w = wish_utf16(target);
    int rc = w ? _wchdir(w) : -1;
    free(w);
#else
    int rc = chdir(target);
#endif
    if (rc) {
        fprintf(stderr, "wish: cd: %s: %s\n", target, strerror(errno));
        free(old);
        return 1;
    }
    if (old) {
#ifdef _WIN32
        _putenv_s("OLDPWD", old);
#else
        char *e = (char *)malloc(strlen("OLDPWD=") + strlen(old) + 1);
        if (e) { sprintf(e, "OLDPWD=%s", old); putenv(e); } /* the string belongs to the environment */
#endif
        free(old);
    }
    return 0;
}

static int bi_pwd(void) {
    char cwd[4096];
#ifdef _WIN32
    if (!_getcwd(cwd, sizeof cwd)) { fputs("wish: pwd: cannot get the folder\n", stderr); return 1; }
#else
    if (!getcwd(cwd, sizeof cwd)) { fputs("wish: pwd: cannot get the folder\n", stderr); return 1; }
#endif
    puts(cwd);
    return 0;
}

/* processes backslash escapes for echo -e; returns 1 when \\c stopped the output */
static int echo_escapes(const char *s, int *nl_out) {
    for (const char *p = s; *p; p++) {
        if (*p != '\\') { putchar(*p); continue; }
        p++;
        switch (*p) {
            case 'a': putchar('\a'); break;
            case 'b': putchar('\b'); break;
            case 'e': putchar('\033'); break;
            case 'f': putchar('\f'); break;
            case 'n': putchar('\n'); break;
            case 'r': putchar('\r'); break;
            case 't': putchar('\t'); break;
            case 'v': putchar('\v'); break;
            case '\\': putchar('\\'); break;
            case '0': {
                int v = 0, k = 0;
                while (k < 3 && p[1] >= '0' && p[1] <= '7') { v = v * 8 + (p[1] - '0'); p++; k++; }
                putchar((char)v);
                break;
            }
            case 'x': {
                int v = 0, k = 0;
                while (k < 2 && isxdigit((unsigned char)p[1])) {
                    int d = isdigit((unsigned char)p[1]) ? p[1] - '0' : (tolower((unsigned char)p[1]) - 'a' + 10);
                    v = v * 16 + d; p++; k++;
                }
                putchar((char)v);
                break;
            }
            case 'c': *nl_out = 0; return 1; /* stop, no newline */
            case 0: putchar('\\'); p--; break;
            default: putchar('\\'); putchar(*p); break;
        }
    }
    return 0;
}

static int bi_echo(char **argv) {
    int nl = 1, esc = 0, i = 1;
    while (argv[i] && argv[i][0] == '-' && argv[i][1]) {
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f == 'n') nl = 0;
            else if (*f == 'e') esc = 1;
            else if (*f == 'E') esc = 0;
        }
        i++;
    }
    for (; argv[i]; i++) {
        if (esc) {
            if (echo_escapes(argv[i], &nl)) return 0;
        } else {
            fputs(argv[i], stdout);
        }
        if (argv[i + 1]) putchar(' ');
    }
    if (nl) putchar('\n');
    return 0;
}

static int bi_exit(char **argv) {
    g_quit = 1;
    return argv[1] ? atoi(argv[1]) : g_ctx.last_status;
}

static int bi_export(char **argv) {
    for (int i = 1; argv[i]; i++) {
        const char *a = argv[i];
        const char *eq = strchr(a, '=');
        if (!eq) continue; /* an already-set name: nothing to do */
        char name[128];
        size_t n = (size_t)(eq - a);
        if (n >= sizeof name) continue;
        memcpy(name, a, n); name[n] = 0;
        shell_setenv(name, eq + 1);
    }
    return 0;
}

static void print_env(void); /* forward: defined below */

static int bi_unset(char **argv) {
    for (int i = 1; argv[i]; i++) {
        /* readonly names refuse unset like any other write (bash: "cannot unset") */
        char robase[128];
        wish_attr_base(argv[i], robase, sizeof robase);
        if (wish_attr_is_ro(robase)) {
            fprintf(stderr, "wish: unset: %s: cannot unset: readonly variable\n", robase);
            return 1;
        }
        /* array forms: NAME drops the whole array, NAME[N] clears one element (a
         * negative N counts from the span, bash probed) */
        const char *lb = strchr(argv[i], '[');
        if (lb && lb != argv[i] && lb[strlen(lb) - 1] == ']' && lb[1]) {
            char base[128];
            size_t nl = (size_t)(lb - argv[i]);
            if (nl < sizeof base) {
                memcpy(base, argv[i], nl); base[nl] = 0;
                char *end = NULL;
                long idx = strtol(lb + 1, &end, 10);
                if (wish_is_name(base) && end && *end == ']' && !end[1]) {
                    if (idx < 0) idx = wish_array_resolve(base, idx);
                    if (idx >= 0) {
                        wish_array_clear_elem(base, idx);
                        continue;
                    }
                    fprintf(stderr, "wish: %s[%s]: bad array subscript\n", base, lb + 1);
                    return 1;
                }
            }
        }
        frame_unset(argv[i]); /* a local of an enclosing function goes first */
        if (wish_array_exists(argv[i])) {
            wish_array_unset(argv[i]);
            wish_attr_drop(argv[i]);
            continue;
        }
        wish_attr_drop(argv[i]);
#ifdef _WIN32
        _putenv_s(argv[i], "");
        SetEnvironmentVariableA(argv[i], NULL); /* really remove it */
#else
        unsetenv(argv[i]);
#endif
    }
    return 0;
}

/* set: with -e/+e (and -o errexit) toggles errexit; with -- or plain words it replaces the
 * positional parameters; with no arguments it prints the environment. */
static int bi_set(char **argv) {
    int i = 1;
    int saw_option = 0;
    for (; argv[i]; i++) {
        const char *a = argv[i];
        if (a[0] != '-' && a[0] != '+') break;
        if (!strcmp(a, "--")) { i++; break; }
        saw_option = 1;
        int enable = (a[0] == '-');
        const char *opt = a + 1;
        if (!strcmp(opt, "o") && argv[i + 1]) { /* -o errexit */
            i++;
            if (!strcmp(argv[i], "errexit")) g_errexit = enable;
            else { fprintf(stderr, "wish: set: -o %s: unsupported option\n", argv[i]); return 1; }
            continue;
        }
        for (const char *f = opt; *f; f++) {
            if (*f == 'e') g_errexit = enable;
            else { fprintf(stderr, "wish: set: %c%c: unsupported option (only -e/-o errexit)\n", a[0], *f); return 1; }
        }
    }
    if (!saw_option && !argv[i] && i == 1) { print_env(); return 0; }
    if (argv[i]) {
        /* replace the positional parameters, keeping $0 */
        char **save = (char **)calloc((size_t)g_ctx.nargs + 1, sizeof(char *));
        if (!save) { fputs("wish: out of memory\n", stderr); exit(2); }
        for (int k = 0; k < g_ctx.nargs; k++) save[k] = wish_strdup(g_ctx.args[k]);
        int nsave = g_ctx.nargs;
        Vec nv; vec_init(&nv);
        vec_push(&nv, wish_strdup(nsave > 0 ? save[0] : "wish"));
        for (int k = i; argv[k]; k++) vec_push(&nv, wish_strdup(argv[k]));
        vec_push(&nv, NULL);
        ctx_set_args(nv.v, (int)nv.n - 1); /* ctx_set_args copies: the vec owns its strings */
        vec_free(&nv);
        for (int k = 0; k < nsave; k++) free(save[k]);
        free(save);
    }
    return 0;
}

extern char **environ;

static void print_env(void) {
    for (char **e = environ; *e; e++) puts(*e);
}

static int bi_which(char **argv, int as_type) {
    if (!argv[1]) return 0;
    int rc = 0;
    for (int i = 1; argv[i]; i++) {
        const char *name = argv[i];
        if (as_type && builtin_id(name)) { printf("%s is a wish builtin\n", name); continue; }
        if (as_type && func_body(name)) { printf("%s is a function\n", name); continue; }
        char *p = which_search(name);
        if (p) { puts(p); free(p); }
        else { printf("%s: not found\n", name); rc = 1; }
    }
    return rc;
}

static int bi_help(void) {
    fputs(
        "wish - the Windows shell (a bash-flavoured POSIX-style shell; not GNU bash)\n"
        "\n"
        "usage:    wish                   interactive shell (reads ~/.wishrc)\n"
        "          wish script.sh [args]  run a script file\n"
        "          wish -c 'commands'     run one command line\n"
        "          wish --cwd DIR ...     start in the folder\n"
        "          wish --version         print the version\n"
        "\n"
        "syntax:   cmd args...            run a program\n"
        "          cmd1 | cmd2            pipe stdout into the next stdin\n"
        "          cmd > f   >> f   < f   redirect stdout (overwrite/append), stdin\n"
        "          cmd 2> f  &> f  2>&1   redirect stderr / both; 2>> appends\n"
        "          cmd << EOF ... EOF     heredoc on stdin ('EOF' = literal, <<- strips tabs)\n"
        "          cmd1 && cmd2           run the second only when the first succeeded\n"
        "          cmd1 || cmd2           run the second only when the first failed\n"
        "          cmd ; cmd2   cmd &     sequence; & runs without waiting\n"
        "          ! cmd                  negate the exit status\n"
        "          NAME=value cmd         run with NAME set for that command only\n"
        "          NAME=value             set NAME (all wish variables are exported)\n"
        "          $VAR ${VAR} $? $$ $! $# $0..$N   variables; ${VAR:-def} ${VAR:+alt}\n"
        "          ${VAR:=def} ${VAR:?msg} ${#VAR} ${VAR#pat} ${VAR##pat} ${VAR%pat} ${VAR%%pat}\n"
        "          $((expr))  ((expr))   arithmetic: + - * / % ** ( ) < <= > >= == != && || ! & | ^ << >>\n"
        "          arr=(a b c)            create/replace an array; arr+=(x y) appends\n"
        "          arr[0]=v  arr[-1]=v    set one element (0-based, or from the end; holes read empty)\n"
        "          \"${arr[@]}\"           the elements, one argument each; ${#arr[@]} is the count\n"
        "          \"${arr[@]:2:3}\"       a slice: from index 2, 3 elements (negative = from the end)\n"
        "          ${s:2:3}  ${s: -2}     substring of a scalar (the same offset rules)\n"
        "          declare -a arr         mark an array (typeset too); -i integer, -r readonly,\n"
        "                                 -x export, -p prints the current form\n"
        "          'lit'  \"exp $VAR\"      quotes; globs: * ? [abc] [!abc] [a-z]\n"
        "          ~ ~/path               the home folder (unquoted words)\n"
        "\n"
        "control:  if CMD; then ... [; elif CMD; then ...] [; else ...]; fi\n"
        "          for VAR [in words...]; do ...; done      (no in: iterates \"$@\")\n"
        "          while CMD; do ...; done    until CMD; do ...; done\n"
        "          case WORD in pat|pat) ... ;; *) ... ;; esac\n"
        "          name() { ...; }        define a function; call: name args...\n"
        "          ( list )               run in a subshell (variables stay local)\n"
        "          [[ expr ]]             test without word splitting; == matches globs\n"
        "\n"
        "builtins: cd pwd echo exit export unset env set which type clear help\n"
        "          test [ printf read eval source . local declare typeset shift break continue return\n"
        "\n"
        "options:  echo -n -e -E; set -e (errexit; unwinds scripts, returns to the prompt\n"
        "          interactively); set -- words sets \"$@\"\n"
        "\n"
        "honest notes: all variables are exported (no shell-only variables; local gives\n"
        "          function-scoped shadows); IFS is fixed to space/tab/newline; arrays are\n"
        "          0-based, digits-only subscripts, dense with unset holes (unset arr[i]\n"
        "          empties the slot); declare/typeset speak -a -i -r -x -p (local arrays\n"
        "          stay global inside functions, honest); slices: ${arr[@]:o:l} and the\n"
        "          r34 ${@:o:l} positional slices (offset 0 is $0), negative offsets count\n"
        "          from the span, negative lengths and ${x?msg} ABORT the command with\n"
        "          rc 1 like bash (a script also ends); no trap, getopts, aliases, job\n"
        "          tables, ${v/p/r}, [[ =~ ]], process substitution or history; functions\n"
        "          cannot run inside pipelines or with redirections on Windows (no fork\n"
        "          there); no line editing beyond the console's own backspace.\n",
        stdout);
    return 0;
}

/* Dispatches a builtin with argv already expanded. Returns its status. */
int run_builtin_argv(char **argv) {
    switch (builtin_id(argv[0])) {
        case B_CD: return bi_cd(argv);
        case B_PWD: return bi_pwd();
        case B_ECHO: return bi_echo(argv);
        case B_EXPORT: return bi_export(argv);
        case B_UNSET: return bi_unset(argv);
        case B_ENV: print_env(); return 0;
        case B_SET: return bi_set(argv);
        case B_WHICH: return bi_which(argv, 0);
        case B_TYPE: return bi_which(argv, 1);
        case B_CLEAR: fputs("\033[2J\033[H", stdout); fflush(stdout); return 0;
        case B_HELP: return bi_help();
        case B_EXIT: return bi_exit(argv);
        case B_TEST: return wish_test_argv(argv);
        case B_PRINTF: return wish_printf_argv(argv);
        case B_READ: return wish_read_argv(argv);
        case B_EVAL: return bi_eval(argv);
        case B_SOURCE: return bi_source(argv);
        case B_LOCAL: return bi_local(argv);
        case B_DECLARE: return bi_declare(argv);
        case B_SHIFT: return bi_shift(argv);
        case B_BREAK: return bi_break(argv, 0);
        case B_CONTINUE: return bi_break(argv, 1);
        case B_RETURN: return bi_return(argv);
        default: return 127;
    }
}

/* --------------------------------------------------------- argv expansion --- */

/* Expands every word into argv entries with bash field semantics: unquoted expansions split on
 * IFS, unquoted fields glob, unmatched patterns stay literal. Returns NULL when a hard
 * expansion error fired (the ${x?msg} abort, bad slices — the message is already on stderr):
 * r34's callers skip the command with rc 1, bash's abort semantics. */
static char **expand_argv(Word *words) {
    wish_expand_failed = 0; /* a fresh command, a fresh expansion */
    Vec a; vec_init(&a);
    for (Word *w = words; w; w = w->next) {
        Vec fields; vec_init(&fields);
        expand_word_fields(w, &fields);
        if (wish_expand_failed) {
            vec_free(&fields); /* vec_free frees the strings too */
            vec_free(&a);
            return NULL;
        }
        for (size_t i = 0; i < fields.n; i++) {
            if (!w->quoted) {
                char **g = glob_expand(fields.v[i]);
                if (g) {
                    for (int k = 0; g[k]; k++) vec_push(&a, g[k]);
                    free(g);
                    free(fields.v[i]);
                    fields.v[i] = NULL;
                    continue;
                }
            }
            vec_push(&a, fields.v[i]); /* ownership moves to a */
            fields.v[i] = NULL;
        }
        vec_free(&fields); /* only the NULLed container remains */
    }
    vec_push(&a, NULL);
    return a.v; /* NULL-terminated; free with free_argv */
}

static void free_argv(char **argv);

int run_builtin(Cmd *c) {
    /* expands the argv of a parsed command (with globs) and runs it in-process (no redirections
     * here: the caller handles those by re-entering wish --exec or forking). A hard expansion
     * error (r34) skips the command with rc 1; the message is already on stderr. */
    char **argv = expand_argv(c->argv);
    if (!argv) return 1;
    int st = run_builtin_argv(argv);
    free_argv(argv);
    return st;
}

/* ------------------------------------------------------ assignment prefixes --- */

/* the name part of an assignment word (everything before the first '='); ok when it is
 * a plain name, a plain name with a trailing '+' (bash's compound +=), or NAME[N] with
 * a digits-only subscript (bash's array element assignment) */
static int assign_name_ok(const char *s, size_t n) {
    char name[160];
    if (n == 0 || n >= sizeof name) return 0;
    memcpy(name, s, n); name[n] = 0;
    if (wish_is_name(name)) return 1;
    if (name[n - 1] == '+' && n >= 2) { name[n - 1] = 0; return wish_is_name(name); } /* += */
    return strchr(name, '[') != NULL; /* NAME[N]: shell_setenv validates the form itself */
}

/* splits the leading NAME=VALUE words off a command (bash's env-prefix rule); the rest of the
 * word list is returned (NULL when the command is only assignments). The full expanded
 * NAME=VALUE strings land in *assigns. */
static Word *split_assigns(Word *words, Vec *assigns) {
    Word *w = words;
    while (w) {
        /* the NAME must come from bare text: a word that starts inside quotes (a literal or
         * double-quoted first part) is never an assignment, but V="a b" is one */
        if (w->head && w->head->flags != 0) break;
        char *s = expand_word(w);
        if (wish_expand_failed) { free(s); break; } /* r34: the abort reaches the argv pass */
        const char *eq = strchr(s, '=');
        int ok = 0;
        if (eq && eq != s) ok = assign_name_ok(s, (size_t)(eq - s));
        if (!ok) { free(s); break; }
        vec_push(assigns, s); /* keep the whole NAME=VALUE string */
        w = w->next;
    }
    return w;
}

/* applies one NAME=VALUE string to the shell: plain names set, a trailing '+' in the name
 * appends (x+=v, and for an existing array appends to its element 0 like bash), a NAME[N]
 * name writes that element. All of it routes through shell_setenv's array hooks. */
/* applies one NAME=VALUE string; returns 1 when the write was refused (readonly) */
static int apply_one_assign(char *a) {
    char *eq = strchr(a, '=');
    if (!eq) return 0;
    size_t nl = (size_t)(eq - a);
    int append = nl > 0 && a[nl - 1] == '+';
    if (append) nl--;
    char name[160];
    if (nl == 0 || nl >= sizeof name) return 0;
    memcpy(name, a, nl); name[nl] = 0;
    if (append) {
        Buf b; buf_init(&b);
        const char *old = shell_getenv(name);
        if (old) buf_puts(&b, old);
        buf_puts(&b, eq + 1);
        char *nv = buf_take(&b);
        int r = shell_setenv(name, nv);
        free(nv);
        return r;
    }
    return shell_setenv(name, eq + 1);
}

typedef struct AssignSave { char *name; char *old; int had; } AssignSave;

/* applies assignment strings to the environment, remembering the old values */
static int apply_assigns(Vec *assigns, AssignSave *saves, int max) {
    int n = 0;
    for (size_t i = 0; i < assigns->n && n < max; i++) {
        char *a = assigns->v[i];
        char *eq = strchr(a, '=');
        if (!eq) continue;
        size_t nl = (size_t)(eq - a);
        int append = nl > 0 && a[nl - 1] == '+';
        if (append) nl--;
        char name[160];
        if (nl == 0 || nl >= sizeof name) continue;
        memcpy(name, a, nl); name[nl] = 0;
        const char *old = shell_getenv(name); /* arrays answer through the hook too */
        saves[n].name = wish_strdup(name);
        saves[n].had = old != NULL;
        saves[n].old = old ? wish_strdup(old) : NULL;
        apply_one_assign(a);
        n++;
    }
    return n;
}

static void restore_assigns(AssignSave *saves, int n) {
    for (int i = 0; i < n; i++) {
        if (saves[i].had) {
            shell_setenv(saves[i].name, saves[i].old);
        } else if (strchr(saves[i].name, '[')) {
            /* the element did not exist before: clear it back out */
            char base[160];
            const char *lb = strchr(saves[i].name, '[');
            size_t nl = (size_t)(lb - saves[i].name);
            if (nl < sizeof base) {
                memcpy(base, saves[i].name, nl); base[nl] = 0;
                long idx = strtol(lb + 1, NULL, 10);
                wish_array_clear_elem(base, idx);
            }
        } else if (wish_array_exists(saves[i].name)) {
            wish_array_unset(saves[i].name); /* the array was created by the prefix */
        } else {
#ifdef _WIN32
            SetEnvironmentVariableA(saves[i].name, NULL);
#else
            unsetenv(saves[i].name);
#endif
        }
        free(saves[i].name);
        free(saves[i].old);
    }
}

/* ------------------------------------------------------------ arrays --- */

/* the sentinel assign string marking a failed array compound assignment (a syntax error
 * bash would reject before running anything); the pure-assignment branches turn it into
 * status 2 */
#define WISH_ARRAY_ERR "\001wish: array-assignment-error\001"

static Word *clone_word(Word *w) {
    Word *cw = word_new();
    cw->quoted = w->quoted;
    for (Part *p = w->head; p; p = p->next) word_add(cw, p->text, p->flags);
    return cw;
}

/* drops a word's last part; 0 when the word still has parts, 1 when it went empty */
static int word_drop_tail(Word *w) {
    Part *tp = w->tail;
    if (!tp) return 1;
    if (w->head == tp) { w->head = w->tail = NULL; }
    else {
        Part *prev = w->head;
        while (prev && prev->next != tp) prev = prev->next;
        if (prev) { prev->next = NULL; w->tail = prev; }
    }
    free(tp->text);
    free(tp);
    return w->head == NULL;
}

/* The array compound assignments: arr=(a b c), arr+=(a b). The list runs from the '(' to
 * the bare ')' that closes it — bash's rule — with every element word expanded and field
 * split (unquoted expansions split, quoted stay whole). Returns 1 when the command WAS an
 * array assignment (applied here, or the error sentinel pushed to *err), 0 when it was
 * not one and the normal assignment/command paths should take it. */
static int try_array_assign(Word *words, Vec *err) {
    if (!words || !words->head) return 0;
    Part *p1 = words->head;
    if (p1->flags != 0) return 0; /* the NAME= must come from bare text */
    const char *s = p1->text;
    size_t i = 0;
    if (!(isalpha((unsigned char)s[i]) || s[i] == '_')) return 0;
    while (isalnum((unsigned char)s[i]) || s[i] == '_') i++;
    size_t name_end = i;
    int append = 0;
    if (s[i] == '+' && s[i + 1] == '=') { append = 1; i += 2; }
    else if (s[i] == '=') i++;
    else return 0;
    if (s[i] != '(') return 0;
    i++; /* past ( */
    char name[128];
    if (name_end == 0 || name_end >= sizeof name) {
        fputs("wish: bad array name\n", stderr);
        if (err) vec_push(err, wish_strdup(WISH_ARRAY_ERR));
        return 1;
    }
    memcpy(name, s, name_end); name[name_end] = 0;

    /* the element word list: word 1 loses the NAME=( prefix, the last word loses the
     * closing ')' from its final bare part */
    Vec ws; vec_init(&ws); /* Word* clones, all freed here */
    Word *w1 = word_new();
    w1->quoted = words->quoted;
    int first = 1;
    for (Part *p = words->head; p; p = p->next) {
        if (first) { first = 0; if (s[i]) word_add(w1, s + i, p->flags); continue; }
        word_add(w1, p->text, p->flags);
    }
    if (w1->head) vec_push(&ws, (char *)w1);
    else word_free(w1);
    for (Word *w = words->next; w; w = w->next) vec_push(&ws, (char *)clone_word(w));

    int failed = 0;
    if (ws.n == 0) {
        /* nothing between ( and ): only legal when the closer already came in word 1,
         * i.e. the list was empty to begin with (arr=()) */
        if (!words->next) { /* arr=(): zero elements */ }
        else failed = 1;
    } else {
        Word *lastw = (Word *)ws.v[ws.n - 1];
        Part *tp = lastw->tail;
        size_t tl = tp && tp->text[0] ? strlen(tp->text) : 0;
        if (!tp || tp->flags != 0 || tl == 0 || tp->text[tl - 1] != ')') {
            fputs("wish: expected ) to close the array assignment\n", stderr);
            failed = 1;
        } else {
            tp->text[tl - 1] = 0;
            if (!tp->text[0]) word_drop_tail(lastw); /* the closer was its own word: it goes away */
        }
    }

    if (!failed) {
        Vec elems; vec_init(&elems);
        for (size_t k = 0; k < ws.n; k++) {
            Word *cw = (Word *)ws.v[k];
            if (cw->head) expand_word_fields(cw, &elems);
        }
        if (append) wish_array_append(name, elems.v, (int)elems.n);
        else wish_array_replace(name, elems.v, (int)elems.n);
        vec_free(&elems); /* the array holds its own copies */
    } else if (err) {
        vec_push(err, wish_strdup(WISH_ARRAY_ERR));
    }
    for (size_t k = 0; k < ws.n; k++) word_free((Word *)ws.v[k]);
    free(ws.v); /* the container only: the words were freed above */
    return 1;
}

static void free_argv(char **argv) {
    for (char **p = argv; *p; p++) free(*p);
    free(argv);
}

/* ------------------------------------------------------------------ which --- */

char *which_search(const char *name) {
    if (strchr(name, '/') || strchr(name, '\\')) {
#ifdef _WIN32
        wchar_t *w = wish_utf16(name);
        if (w) {
            DWORD a = GetFileAttributesW(w);
            free(w);
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) return wish_strdup(name);
        }
        return NULL;
#else
        if (access(name, X_OK) == 0) return wish_strdup(name);
        return NULL;
#endif
    }
    const char *path = getenv("PATH");
    if (!path || !*path) return NULL;
    const char *exts[] = { "", ".exe", ".bat", ".cmd", ".com" };
    int next = 1;
#ifdef _WIN32
    next = 5;
#endif
    for (const char *dir = path; dir; ) {
        const char *sep = strchr(dir, WISH_PATH_SEP);
        size_t n = sep ? (size_t)(sep - dir) : strlen(dir);
        if (n) {
            for (int e = 0; e < next; e++) {
                size_t total = n + 1 + strlen(name) + strlen(exts[e]) + 1;
                char *full = (char *)malloc(total);
                if (!full) { fputs("wish: out of memory\n", stderr); exit(2); }
                snprintf(full, total, "%.*s%c%s%s", (int)n, dir, WISH_DIR_SEP, name, exts[e]);
                int ok = 0;
#ifdef _WIN32
                wchar_t *w = wish_utf16(full);
                if (w) {
                    DWORD a = GetFileAttributesW(w);
                    ok = a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
                    free(w);
                }
#else
                ok = access(full, X_OK) == 0;
#endif
                if (ok) return full;
                free(full);
            }
        }
        if (!sep) break;
        dir = sep + 1;
    }
    return NULL;
}

/* ============================================================== Windows executor === */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static void quote_arg(Buf *b, const char *a) {
    if (!strpbrk(a, " \t\"")) { buf_puts(b, a); return; }
    buf_putc(b, '"');
    size_t bs = 0;
    for (const char *p = a; ; p++) {
        int end = (*p == 0), q = (*p == '"');
        if (*p == '\\') { bs++; continue; }
        for (size_t i = 0; i < bs * ((end || q) ? 2 : 1); i++) buf_putc(b, '\\');
        bs = 0;
        if (end) break;
        if (q) buf_putc(b, '\\');
        buf_putc(b, *p);
    }
    buf_putc(b, '"');
}

static char *self_exe_path(void) {
    wchar_t w[MAX_PATH + 2];
    DWORD n = GetModuleFileNameW(NULL, w, MAX_PATH + 1);
    if (!n || n >= MAX_PATH + 1) return NULL;
    return wish_utf8(w);
}

/* The multi-call wutils.exe ships beside wish.exe after the install; the full path when the
 * file is really there, NULL otherwise (a portable wish copy without wutils keeps working, it
 * just reports not-found for the applet names). */
static char *wutils_path(void) {
    char *self = self_exe_path();
    if (!self) return NULL;
    const char *base = self;
    for (const char *p = self; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    size_t dir = (size_t)(base - self);
    char *p = (char *)malloc(dir + strlen("wutils.exe") + 1);
    if (!p) { free(self); return NULL; }
    memcpy(p, self, dir);
    strcpy(p + dir, "wutils.exe");
    free(self);
    wchar_t *w = wish_utf16(p);
    if (!w) { free(p); return NULL; }
    DWORD a = GetFileAttributesW(w);
    free(w);
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) { free(p); return NULL; }
    return p;
}

static HANDLE open_redirect_file(const char *file, int kind) {
    wchar_t *w = wish_utf16(file);
    if (!w) return INVALID_HANDLE_VALUE;
    DWORD access = GENERIC_READ, create = OPEN_EXISTING;
    if (kind == R_OUT || kind == R_OUT2) { access = GENERIC_WRITE; create = CREATE_ALWAYS; }
    else if (kind == R_APPEND || kind == R_APPEND2) { access = GENERIC_WRITE; create = OPEN_ALWAYS; }
    HANDLE h = CreateFileW(w, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, create, 0, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) fprintf(stderr, "wish: %s: cannot open the file\n", file);
    else if (kind == R_APPEND || kind == R_APPEND2) SetFilePointer(h, 0, NULL, FILE_END);
    return h;
}

/* One child spawn with the stdio handles already inheritable. Returns the process handle
 * (the caller waits on it and closes it) or NULL; the pid goes to *pid_out. */
static HANDLE spawn_one(const char *cmdline, HANDLE in, HANDLE out, HANDLE err, DWORD *pid_out) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    ZeroMemory(&pi, sizeof pi);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in;
    si.hStdOutput = out;
    si.hStdError = err;
    wchar_t *w = wish_utf16(cmdline);
    if (!w) return NULL;
    BOOL ok = CreateProcessW(NULL, w, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(w);
    if (!ok) return NULL;
    CloseHandle(pi.hThread);
    *pid_out = pi.dwProcessId;
    return pi.hProcess;
}

static int wait_handle(HANDLE h) {
    DWORD code = 1;
    WaitForSingleObject(h, INFINITE);
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    return (int)code;
}

/* A builtin in a pipeline or with redirections: re-enter this exe with --exec. */
static int spawn_builtin(char **argv, HANDLE in, HANDLE out, HANDLE err) {
    char *self = self_exe_path();
    if (!self) return 1;
    Buf cl; buf_init(&cl);
    quote_arg(&cl, self);
    buf_puts(&cl, " --exec");
    for (int i = 0; argv[i]; i++) { buf_putc(&cl, ' '); quote_arg(&cl, argv[i]); }
    char *line = buf_take(&cl);
    DWORD pid = 0;
    HANDLE h = spawn_one(line, in, out, err, &pid);
    free(line);
    free(self);
    if (!h) return 1;
    return wait_handle(h);
}

/* The default stdout handle can be redirected for in-process command substitution: while
 * wish_capture runs, children are spawned with the pipe instead of the console. */
static HANDLE g_def_out = NULL;

/* --------------------------------------------------------- heredoc stdin --- */

/* writes a heredoc body to a temp file that deletes itself; returns a stdin handle or
 * INVALID_HANDLE_VALUE; hd_dash strips leading tabs, hd_expand expands $variables */
static HANDLE heredoc_stdin(Redirect *r) {
    char *body = r->hd_body ? wish_strdup(r->hd_body) : wish_strdup("");
    if (r->hd_expand) {
        char *ex = expand_raw_value(body);
        free(body);
        body = ex ? ex : wish_strdup("");
    }
    if (r->hd_dash) { /* <<- strips leading tabs from every body line */
        char *rd = body, *wr = body;
        int at_line_start = 1;
        while (*rd) {
            if (at_line_start && *rd == '\t') { rd++; continue; }
            at_line_start = (*rd == '\n');
            *wr++ = *rd++;
        }
        *wr = 0;
    }
    wchar_t tempdir[MAX_PATH + 2];
    DWORD tn = GetTempPathW(MAX_PATH + 1, tempdir);
    HANDLE h = INVALID_HANDLE_VALUE;
    if (tn) {
        static unsigned long seq = 0;
        wchar_t path[MAX_PATH + 64];
        for (int attempt = 0; attempt < 64 && h == INVALID_HANDLE_VALUE; attempt++) {
            swprintf(path, MAX_PATH + 63, L"%swishhd-%lu-%lu.tmp", tempdir, (unsigned long)_getpid(), ++seq);
            h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
            if (h == INVALID_HANDLE_VALUE) continue;
            /* the shell is UTF-8 in and out: the body goes down as raw UTF-8 bytes */
            DWORD written = 0;
            size_t blen = strlen(body);
            if (!WriteFile(h, body, (DWORD)blen, &written, NULL) || written != blen) {
                CloseHandle(h);
                h = INVALID_HANDLE_VALUE;
                continue;
            }
            CloseHandle(h);
            h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        }
    }
    if (h == INVALID_HANDLE_VALUE) fputs("wish: cannot create the heredoc temp file\n", stderr);
    free(body);
    return h;
}

/* ------------------------------------------------- environment snapshots --- */

/* records the current environment so an in-process subshell can undo its assignments */
static void env_snapshot(Vec *names, Vec *vals) {
    vec_init(names);
    vec_init(vals);
    wchar_t *block = GetEnvironmentStringsW();
    if (!block) return;
    wchar_t *p = block;
    while (*p) {
        wchar_t *eq = wcschr(p, L'=');
        if (eq && eq != p) {
            size_t nl = (size_t)(eq - p);
            wchar_t *name = (wchar_t *)malloc((nl + 1) * sizeof(wchar_t));
            if (name) {
                wcsncpy(name, p, nl);
                name[nl] = 0;
                char *u8n = wish_utf8(name);
                char *u8v = wish_utf8(eq + 1);
                if (u8n && u8v) { vec_push(names, u8n); vec_push(vals, u8v); }
                else { free(u8n); free(u8v); }
                free(name);
            }
        }
        p += wcslen(p) + 1;
    }
    FreeEnvironmentStringsW(block);
}

/* restores the snapshotted environment: removes what appeared, rewinds what changed */
static void env_restore(const Vec *names, const Vec *vals) {
    Vec curn; vec_init(&curn);
    wchar_t *block = GetEnvironmentStringsW();
    if (block) {
        wchar_t *p = block;
        while (*p) {
            wchar_t *eq = wcschr(p, L'=');
            if (eq && eq != p) {
                size_t nl = (size_t)(eq - p);
                wchar_t *name = (wchar_t *)malloc((nl + 1) * sizeof(wchar_t));
                if (name) {
                    wcsncpy(name, p, nl);
                    name[nl] = 0;
                    char *u8n = wish_utf8(name);
                    if (u8n) vec_push(&curn, u8n);
                    free(name);
                }
            }
            p += wcslen(p) + 1;
        }
        FreeEnvironmentStringsW(block);
    }
    for (size_t i = 0; i < curn.n; i++) {
        int known = 0;
        for (size_t k = 0; k < names->n; k++)
            if (!strcmp(curn.v[i], names->v[k])) { known = 1; break; }
        if (!known) SetEnvironmentVariableA(curn.v[i], NULL);
    }
    for (size_t k = 0; k < names->n; k++) SetEnvironmentVariableA(names->v[k], vals->v[k]);
    vec_free(&curn);
}

/* shell flags that a subshell must not leak back */
typedef struct FlagSave { int quit, fatal, errexit, cond, brk, cont, ret, retst, status; } FlagSave;

static void flags_save(FlagSave *f) {
    f->quit = g_quit; f->fatal = g_fatal; f->errexit = g_errexit; f->cond = g_cond_depth;
    f->brk = g_break_depth; f->cont = g_continue_depth; f->ret = g_return_flag;
    f->retst = g_return_status; f->status = g_ctx.last_status;
    g_quit = 0; g_fatal = 0; g_break_depth = 0; g_continue_depth = 0; g_return_flag = 0;
}

static void flags_restore(const FlagSave *f) {
    g_errexit = f->errexit;
    g_cond_depth = f->cond;
    g_return_status = f->retst;
    g_ctx.last_status = f->status;
    /* quit/fatal/break/continue/return stay consumed: a subshell exit does not kill the parent */
}

/* ================================================ the pipeline executor === */

/* Expands the argvs of the whole pipeline up front (the child handles need them); the
 * assignment-prefix strings of each command land in assigns[i] as NAME=VALUE strings.
 * An array compound assignment (arr=(a b)) applies right here and marks pure_assign[i]=1
 * (a failed one pushes the sentinel string, which the executor turns into status 2). */
static char ***expand_all(Cmd *cmds, int n, Vec *assigns, int *pure_assign) {
    char ***argvs = (char ***)calloc((size_t)n, sizeof(char **));
    if (!argvs) { fputs("wish: out of memory\n", stderr); exit(2); }
    wish_expand_failed = 0; /* a fresh pipeline, a fresh expansion (the flag may be stale
                             * from the previous command's abort) */
    int i = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next, i++) {
        vec_init(&assigns[i]);
        pure_assign[i] = 0;
        if (wish_expand_failed) { /* stop expanding: later segments must not run or widen */
            argvs[i] = NULL;
            continue;
        }
        if (!c->dbl && try_array_assign(c->argv, &assigns[i])) {
            pure_assign[i] = 1;
            argvs[i] = expand_argv(NULL);
            continue;
        }
        Word *rest = c->dbl ? c->argv : split_assigns(c->argv, &assigns[i]);
        if (!c->dbl && !rest) { /* the command was only assignments */
            pure_assign[i] = 1;
            argvs[i] = expand_argv(NULL);
        } else {
            argvs[i] = expand_argv(rest);
        }
    }
    return argvs;
}

static void free_all(char ***argvs, int n) {
    for (int k = 0; k < n; k++) if (argvs[k]) { free_argv(argvs[k]); argvs[k] = NULL; }
    free(argvs);
}

static void free_assigns(Vec *assigns, int n) {
    for (int k = 0; k < n; k++) vec_free(&assigns[k]);
}

static int exec_pipeline_win(Cmd *cmds, int bg) {
    int n = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next) n++;
    Vec *assigns = (Vec *)calloc((size_t)n, sizeof(Vec));
    int *pure = (int *)calloc((size_t)n, sizeof(int));
    if (!assigns || !pure) { fputs("wish: out of memory\n", stderr); exit(2); }
    char ***argvs = expand_all(cmds, n, assigns, pure);

    HANDLE prev_read = INVALID_HANDLE_VALUE;
    HANDLE tail_handle = NULL;
    DWORD tail_pid = 0;
    int status = 0;

    int i = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next, i++) {
        if (!argvs[i]) { status = 1; break; } /* a hard expansion error aborted the pipeline */
        int last = (i == n - 1);
        HANDLE next_read = INVALID_HANDLE_VALUE, next_write = INVALID_HANDLE_VALUE;
        if (!last) {
            SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
            if (!CreatePipe(&next_read, &next_write, &sa, 0)) {
                fputs("wish: pipe failed\n", stderr);
                status = 1;
                break;
            }
            SetHandleInformation(next_write, HANDLE_FLAG_INHERIT, 0); /* the parent's end stays private */
        }

        /* redirections; explicit files win over the pipe, like bash */
        HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        HANDLE out = g_def_out ? g_def_out : GetStdHandle(STD_OUTPUT_HANDLE);
        HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        int in_open = 0, out_open = 0, err_open = 0, dup21 = 0, redir_fail = 0;
        for (Redirect *r = c->redirs; r; r = r->next) {
            if (r->kind == R_IN) { in = open_redirect_file(r->file, R_IN); in_open = 1; }
            else if (r->kind == R_HEREDOC) { in = heredoc_stdin(r); in_open = 1; }
            else if (r->kind == R_OUT || r->kind == R_APPEND || r->kind == R_ALL) { out = open_redirect_file(r->file, r->kind); out_open = 1; }
            else if (r->kind == R_OUT2 || r->kind == R_APPEND2) { err = open_redirect_file(r->file, r->kind); err_open = 1; }
            else if (r->kind == R_DUP21) dup21 = 1;
            if (in == INVALID_HANDLE_VALUE || out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE) { redir_fail = 1; break; }
        }
        if (dup21 && !err_open) err = out;
        if (redir_fail) {
            status = 1;
            if (next_read != INVALID_HANDLE_VALUE) CloseHandle(next_read);
            if (next_write != INVALID_HANDLE_VALUE) CloseHandle(next_write);
            if (prev_read != INVALID_HANDLE_VALUE) CloseHandle(prev_read);
            break;
        }
        if (!in_open && prev_read != INVALID_HANDLE_VALUE) in = prev_read;
        if (!last && !out_open) out = next_write;

        SetHandleInformation(in, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        SetHandleInformation(out, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        SetHandleInformation(err, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);

        /* pure assignment segment: the variables stay (bash's NAME=value line) */
        if (pure[i] && n == 1 && !c->redirs) {
            int errst = 0;
            for (size_t k = 0; k < assigns[i].n; k++) {
                char *a = assigns[i].v[k];
                if (!strcmp(a, WISH_ARRAY_ERR)) { errst = 2; continue; }
                if (apply_one_assign(a)) errst = 1; /* a refused readonly write, bash's rc */
            }
            free_assigns(assigns, n);
            free_all(argvs, n);
            free(pure);
            return errst;
        }

        /* a [[ ]] runs in-process: it prints nothing, so the pipe wiring is untouched */
        if (c->dbl) {
            status = dbl_bracket_eval(c->argv);
            if (wish_expand_failed) status = 1; /* a hard expansion error aborts it (r34) */
        }
        /* a plain single-command function call runs in-process (Windows has no fork) */
        else if (first_word_is_function(c) && n == 1 && !c->redirs) {
            AssignSave sv[32];
            int na = apply_assigns(&assigns[i], sv, 32);
            status = run_function(argvs[i][0], argvs[i]);
            restore_assigns(sv, na);
        } else if (first_word_is_function(c)) {
            /* no fork on Windows: a function cannot own a pipeline stage or redirections */
            fprintf(stderr, "wish: %s: functions cannot run in pipelines or with redirections on Windows\n", argvs[i][0]);
            status = 127;
        } else if (first_word_is_builtin(c) && n == 1 && !c->redirs) {
            AssignSave sv[32];
            int na = apply_assigns(&assigns[i], sv, 32);
            status = run_builtin_argv(argvs[i]); /* pre-expanded: r34 killed the second pass */
            restore_assigns(sv, na);
            fflush(stdout);
            fflush(stderr);
        } else if (first_word_is_builtin(c)) {
            AssignSave sv[32];
            int na = apply_assigns(&assigns[i], sv, 32);
            status = spawn_builtin(argvs[i], in, out, err);
            restore_assigns(sv, na);
        } else if (!argvs[i][0]) {
            /* an assignment-only segment cannot run as a pipeline stage (bash calls the
             * shape a syntax error); nothing to spawn */
            status = 2;
        } else {
            AssignSave sv[32];
            int na = apply_assigns(&assigns[i], sv, 32);
            char *line;
            {
                Buf cl;
                buf_init(&cl);
                for (int a = 0; argvs[i][a]; a++) { if (a) buf_putc(&cl, ' '); quote_arg(&cl, argvs[i][a]); }
                line = buf_take(&cl);
            }
            DWORD pid = 0;
            HANDLE h = spawn_one(line, in, out, err, &pid);
            if (!h && argvs[i][0] && wu_applet_id_of_arg0(argvs[i][0]) >= 0) {
                /* the wave-1 tools: an applet name CreateProcess could not resolve rides the
                 * wutils.exe beside us before the "command not found" line */
                DWORD e = GetLastError();
                if (e == 2 || e == 3 /* FILE_NOT_FOUND / PATH_NOT_FOUND */) {
                    char *wu = wutils_path();
                    if (wu) {
                        Buf cl;
                        buf_init(&cl);
                        quote_arg(&cl, wu);
                        for (int a = 0; argvs[i][a]; a++) { buf_putc(&cl, ' '); quote_arg(&cl, argvs[i][a]); }
                        char *line2 = buf_take(&cl);
                        h = spawn_one(line2, in, out, err, &pid);
                        free(line2);
                        free(wu);
                    }
                }
            }
            free(line);
            restore_assigns(sv, na);
            if (!h) {
                DWORD e = GetLastError();
                fprintf(stderr, "wish: %s: %s\n", argvs[i][0],
                        (e == 2 || e == 3) ? "command not found" : "cannot start");
                status = 127;
            } else if (bg && last) {
                printf("[%lu] %lu\n", (unsigned long)pid, (unsigned long)pid);
                g_ctx.last_bg = (unsigned long)pid;
                CloseHandle(h);
                status = 0;
            } else if (last) {
                tail_handle = h;
                tail_pid = pid;
            } else {
                wait_handle(h); /* intermediate stages settle before the tail */
            }
        }

        if (in_open && in != INVALID_HANDLE_VALUE) CloseHandle(in);
        if (out_open && out != INVALID_HANDLE_VALUE) CloseHandle(out);
        if (err_open && err != INVALID_HANDLE_VALUE && err != out) CloseHandle(err);
        if (prev_read != INVALID_HANDLE_VALUE) CloseHandle(prev_read);
        prev_read = next_read;
        /* the parent's copy of the write end must die with the stage that wrote into
         * it — the next stage's EOF depends on it (the ci smoke-test hang) */
        if (next_write != INVALID_HANDLE_VALUE) CloseHandle(next_write);
    }

    if (tail_handle) status = wait_handle(tail_handle);
    (void)tail_pid;
    if (prev_read != INVALID_HANDLE_VALUE) CloseHandle(prev_read);
    free_all(argvs, n);
    free_assigns(assigns, n);
    free(assigns);
    free(pure);
    return status;
}

int exec_line(Seg *segs, int interactive) {
    (void)interactive;
    int status = 0, prev_conn = C_SEQ;
    for (Seg *s = segs; s; s = s->next) {
        if (prev_conn == C_AND && status != 0) { prev_conn = s->conn; continue; }
        if (prev_conn == C_OR && status == 0) { prev_conn = s->conn; continue; }
        status = exec_pipeline_win(s->cmds, s->bg);
        if (s->negate) status = status ? 0 : 1;
        g_ctx.last_status = status;
        prev_conn = s->conn;
        if (wish_expand_failed) { /* r34: a hard expansion error aborts the whole LIST
                                   * (bash probed: one line stops, the next line runs) */
            status = 1;
            g_ctx.last_status = 1;
            break;
        }
        if (g_errexit && status != 0 && !g_cond_depth && s->conn != C_AND && s->conn != C_OR) g_fatal = 1;
        if (g_quit || g_fatal) break;
    }
    return status;
}

/* ------------------------------------------------------- capture / subshell --- */

/* runs cmd as a subshell and captures its stdout (trailing newlines stripped). On Windows the
 * run is in-process: the environment and shell flags are snapshotted and restored, the default
 * stdout handle moves to a pipe for spawned children, and fd 1 moves too so in-process
 * builtins write into the pipe as well. */
char *wish_capture(const char *cmd) {
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rh = NULL, wh = NULL;
    if (!CreatePipe(&rh, &wh, &sa, 0)) return wish_strdup("");
    SetHandleInformation(rh, HANDLE_FLAG_INHERIT, 0);

    Vec names, vals;
    env_snapshot(&names, &vals);
    wish_array_snapshot(); /* arrays are process state: the subshell's copies do not leak */
    FlagSave fs;
    flags_save(&fs);

    fflush(stdout);
    fflush(stderr);
    int saved1 = _dup(1);
    int pipefd = _open_osfhandle((intptr_t)wh, _O_WRONLY);
    if (pipefd >= 0 && saved1 >= 0) _dup2(pipefd, 1);
    g_def_out = wh;

    int st = run_text(cmd);
    (void)st;

    fflush(stdout);
    fflush(stderr);
    if (saved1 >= 0) { _dup2(saved1, 1); _close(saved1); }
    if (pipefd >= 0) _close(pipefd); /* closes the write end (the underlying handle) */
    else CloseHandle(wh);
    g_def_out = NULL;

    flags_restore(&fs);
    wish_array_rollback();
    env_restore(&names, &vals);
    vec_free(&names);
    vec_free(&vals);

    Buf out; buf_init(&out);
    DWORD rn = 0;
    char buf[4096];
    while (ReadFile(rh, buf, sizeof buf, &rn, NULL) && rn) buf_putn(&out, buf, rn);
    CloseHandle(rh);
    while (out.len && out.s[out.len - 1] == '\n') out.len--; /* bash strips trailing newlines */
    if (out.s) out.s[out.len] = 0;
    return buf_take(&out);
}

/* runs cmd as a subshell: fresh variables, same stdio, status returned */
int run_isolated(const char *cmd) {
    Vec names, vals;
    env_snapshot(&names, &vals);
    wish_array_snapshot();
    FlagSave fs;
    flags_save(&fs);
    int st = run_text(cmd);
    flags_restore(&fs);
    wish_array_rollback();
    env_restore(&names, &vals);
    vec_free(&names);
    vec_free(&vals);
    return st;
}

#else /* ================================================ POSIX (replica) === */

#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>

static int open_redirect_file(const char *file, int kind) {
    int flags = 0;
    if (kind == R_IN) flags = O_RDONLY;
    else if (kind == R_OUT || kind == R_OUT2) flags = O_WRONLY | O_CREAT | O_TRUNC;
    else flags = O_WRONLY | O_CREAT | O_APPEND;
    int fd = open(file, flags, 0666);
    if (fd < 0) fprintf(stderr, "wish: %s: cannot open the file\n", file);
    return fd;
}

static int fd_for_kind(int kind) {
    if (kind == R_IN) return 0;
    if (kind == R_OUT2 || kind == R_APPEND2 || kind == R_DUP21) return 2;
    return 1;
}

/* feeds a heredoc body into fd 0 through a self-deleting temp file */
static int heredoc_stdin_fd(Redirect *r) {
    char *body = r->hd_body ? wish_strdup(r->hd_body) : wish_strdup("");
    if (r->hd_expand) {
        char *ex = expand_raw_value(body);
        free(body);
        body = ex ? ex : wish_strdup("");
    }
    if (r->hd_dash) {
        char *rd = body, *wr = body;
        int at_line_start = 1;
        while (*rd) {
            if (at_line_start && *rd == '\t') { rd++; continue; }
            at_line_start = (*rd == '\n');
            *wr++ = *rd++;
        }
        *wr = 0;
    }
    char name[] = "/tmp/wishhd-XXXXXX";
    int fd = mkstemp(name);
    if (fd >= 0) {
        unlink(name); /* the name goes away, the open fd stays */
        size_t blen = strlen(body);
        if (write(fd, body, blen) != (ssize_t)blen) { close(fd); fd = -1; }
        else { lseek(fd, 0, SEEK_SET); }
    }
    if (fd < 0) fputs("wish: cannot create the heredoc temp file\n", stderr);
    free(body);
    return fd;
}

/* applies the redirections to fds 0/1/2, saving the originals; returns 0 on success */
static int apply_redirects(Cmd *c, int saved[3]) {
    saved[0] = saved[1] = saved[2] = -1;
    for (Redirect *r = c->redirs; r; r = r->next) {
        if (r->kind == R_DUP21) { if (dup2(1, 2) < 0) return 1; continue; }
        int fd;
        if (r->kind == R_HEREDOC) {
            fd = heredoc_stdin_fd(r);
            if (fd < 0) return 1;
            int dst = 0;
            if (saved[dst] < 0) saved[dst] = dup(dst);
            if (dup2(fd, dst) < 0) { close(fd); return 1; }
            close(fd);
            continue;
        }
        fd = open_redirect_file(r->file, r->kind);
        if (fd < 0) return 1;
        int dst = fd_for_kind(r->kind);
        if (saved[dst] < 0) saved[dst] = dup(dst);
        if (dup2(fd, dst) < 0) { if (fd > 2) close(fd); return 1; }
        if (fd > 2) close(fd);
    }
    return 0;
}

static void restore_redirects(int saved[3]) {
    for (int i = 0; i < 3; i++) {
        if (saved[i] >= 0) { dup2(saved[i], i); close(saved[i]); saved[i] = -1; }
    }
}

static int run_in_process(Cmd *c, char **argv) { /* argv comes pre-expanded (r34: no re-expansion) */
    int saved[3];
    if (apply_redirects(c, saved)) { restore_redirects(saved); return 1; }
    int st = run_builtin_argv(argv);
    fflush(stdout);
    fflush(stderr);
    restore_redirects(saved);
    return st;
}

static int wait_child(pid_t pid) {
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return 1;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 1);
}

/* Where a cd-independent wutils retry can find the multi-call exe, POSIX side: the exe's own
 * folder first (procfs is exact even after a PATH exec), then argv[0]'s folder, then the
 * legacy cwd copy. NULL when none of the three exists — the honest not-found follows. */
static char *posix_wutils_beside(const char *argv0) {
    char self[4096];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n > 0) {
        self[n] = 0;
        char *cut = strrchr(self, '/');
        if (cut) {
            size_t dirlen = (size_t)(cut - self) + 1;
            char *p = (char *)malloc(dirlen + sizeof "wutils");
            if (p) {
                memcpy(p, self, dirlen);
                strcpy(p + dirlen, "wutils");
                if (access(p, X_OK) == 0) return p;
                free(p);
            }
        }
    }
    if (argv0 && strchr(argv0, '/')) {
        const char *cut = strrchr(argv0, '/');
        size_t dirlen = (size_t)(cut - argv0) + 1;
        char *p = (char *)malloc(dirlen + sizeof "wutils");
        if (p) {
            memcpy(p, argv0, dirlen);
            strcpy(p + dirlen, "wutils");
            if (access(p, X_OK) == 0) return p;
            free(p);
        }
    }
    if (access("wutils", X_OK) == 0) {
        char *p = (char *)malloc(sizeof "wutils");
        if (p) strcpy(p, "wutils");
        return p;
    }
    return NULL;
}

static int exec_pipeline_posix(Cmd *cmds, int bg) {
    int n = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next) n++;

    Vec *assigns = (Vec *)calloc((size_t)n, sizeof(Vec));
    int *pure = (int *)calloc((size_t)n, sizeof(int));
    if (!assigns || !pure) { fputs("wish: out of memory\n", stderr); exit(2); }
    char ***argvs = (char ***)calloc((size_t)n, sizeof(char **));
    if (!argvs) { fputs("wish: out of memory\n", stderr); exit(2); }
    wish_expand_failed = 0; /* a fresh pipeline, a fresh expansion */
    {
        int i = 0;
        for (Cmd *c = cmds; c; c = c->pipe_next, i++) {
            vec_init(&assigns[i]);
            pure[i] = 0;
            if (wish_expand_failed) { /* stop expanding: later segments must not run */
                argvs[i] = NULL;
                continue;
            }
            if (!c->dbl && try_array_assign(c->argv, &assigns[i])) {
                pure[i] = 1; /* applied at expand time, or the error sentinel marks it */
                argvs[i] = expand_argv(NULL);
                continue;
            }
            Word *rest = c->dbl ? c->argv : split_assigns(c->argv, &assigns[i]);
            if (!c->dbl && !rest) { pure[i] = 1; argvs[i] = expand_argv(NULL); }
            else argvs[i] = expand_argv(rest);
        }
    }

    int prev_read = -1, status = 0;
    int i = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next, i++) {
        if (!argvs[i]) { status = 1; break; } /* a hard expansion error aborted the pipeline */
        int last = (i == n - 1);
        int pfd[2] = { -1, -1 };
        if (!last && pipe(pfd) < 0) { fputs("wish: pipe failed\n", stderr); status = 1; break; }

        /* pure assignment segment: the variables stay */
        if (pure[i] && n == 1 && !c->redirs) {
            int errst = 0;
            for (size_t k = 0; k < assigns[i].n; k++) {
                char *a = assigns[i].v[k];
                if (!strcmp(a, WISH_ARRAY_ERR)) { errst = 2; continue; }
                if (apply_one_assign(a)) errst = 1; /* a refused readonly write, bash's rc */
            }
            if (prev_read >= 0) close(prev_read);
            if (!last) close(pfd[1]);
            status = errst;
            break;
        }

        /* a [[ ]] runs in-process: it prints nothing, so the pipe wiring is untouched */
        if (c->dbl) {
            status = dbl_bracket_eval(c->argv);
            if (wish_expand_failed) status = 1; /* a hard expansion error aborts it (r34) */
            if (prev_read >= 0) close(prev_read);
            if (!last) close(pfd[1]);
            prev_read = pfd[0];
            continue;
        }

        /* a single plain function call runs in-process, with its redirections */
        if (first_word_is_function(c) && n == 1 && !c->redirs) {
            AssignSave sv[32];
            int na = apply_assigns(&assigns[i], sv, 32);
            status = run_function(argvs[i][0], argvs[i]);
            restore_assigns(sv, na);
            free_argv(argvs[i]);
            argvs[i] = NULL;
            if (prev_read >= 0) close(prev_read);
            continue;
        }

        if (first_word_is_builtin(c) && n == 1) {
            AssignSave sv[32];
            int na = apply_assigns(&assigns[i], sv, 32);
            status = run_in_process(c, argvs[i]);
            restore_assigns(sv, na);
            free_argv(argvs[i]);
            argvs[i] = NULL;
            if (prev_read >= 0) close(prev_read);
            continue;
        }

        AssignSave sv[32];
        int na = apply_assigns(&assigns[i], sv, 32);
        pid_t pid = fork();
        if (pid < 0) { fputs("wish: fork failed\n", stderr); status = 1; restore_assigns(sv, na); if (pfd[0] >= 0) { close(pfd[0]); close(pfd[1]); } break; }
        if (pid == 0) {
            /* child: wire the pipes and the redirections, then exec or run the builtin */
            if (prev_read >= 0) { dup2(prev_read, 0); close(prev_read); }
            if (!last) { close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]); }
            int saved[3];
            if (apply_redirects(c, saved)) _exit(1);
            if (!argvs[i][0]) _exit(127);
            if (builtin_id(argvs[i][0])) _exit(run_builtin_argv(argvs[i]));
            if (func_body(argvs[i][0])) {
                int st = run_function(argvs[i][0], argvs[i]);
                _exit(st > 255 ? 255 : st < 0 ? 0 : st);
            }
            execvp(argvs[i][0], argvs[i]);
            if (errno == ENOENT && wu_applet_id_of_arg0(argvs[i][0]) >= 0) {
                /* the wave-1 tools ship as wutils beside wish; the retry looks beside the
                 * exe (and then the cwd copy), so `cd` does not strand the fallback */
                char *wu = posix_wutils_beside(argvs[i][0]);
                if (wu) {
                    int k = 0;
                    while (argvs[i][k]) k++;
                    char **nv = (char **)malloc((size_t)(k + 2) * sizeof(char *));
                    if (nv) {
                        nv[0] = wu;
                        for (int a = 0; a < k; a++) nv[a + 1] = argvs[i][a];
                        nv[k + 1] = NULL;
                        execv(wu, nv);
                        free(nv);
                    }
                    free(wu);
                }
            }
            fprintf(stderr, "wish: %s: %s\n", argvs[i][0], errno == ENOENT ? "command not found" : "cannot start");
            _exit(errno == ENOENT ? 127 : 126);
        }
        restore_assigns(sv, na);
        free_argv(argvs[i]);
        argvs[i] = NULL;
        if (prev_read >= 0) close(prev_read);
        if (!last) close(pfd[1]);
        prev_read = pfd[0];
        if (bg && last) { printf("[%d] %d\n", (int)pid, (int)pid); g_ctx.last_bg = (unsigned long)pid; status = 0; }
        else if (last) status = wait_child(pid);
    }
    if (prev_read >= 0) close(prev_read);
    for (int k = 0; k < n; k++) if (argvs[k]) free_argv(argvs[k]);
    free(argvs);
    for (int k = 0; k < n; k++) vec_free(&assigns[k]);
    free(assigns);
    free(pure);
    return status;
}

int exec_line(Seg *segs, int interactive) {
    (void)interactive;
    int status = 0, prev_conn = C_SEQ;
    for (Seg *s = segs; s; s = s->next) {
        if (prev_conn == C_AND && status != 0) { prev_conn = s->conn; continue; }
        if (prev_conn == C_OR && status == 0) { prev_conn = s->conn; continue; }
        status = exec_pipeline_posix(s->cmds, s->bg);
        if (s->negate) status = status ? 0 : 1;
        g_ctx.last_status = status;
        prev_conn = s->conn;
        if (wish_expand_failed) { /* r34: a hard expansion error aborts the whole LIST
                                   * (bash probed: one line stops, the next line runs) */
            status = 1;
            g_ctx.last_status = 1;
            break;
        }
        if (g_errexit && status != 0 && !g_cond_depth && s->conn != C_AND && s->conn != C_OR) g_fatal = 1;
        if (g_quit || g_fatal) break;
    }
    return status;
}

/* ------------------------------------------------------- capture / subshell --- */

/* runs cmd as a subshell and captures its stdout (trailing newlines stripped): a fork keeps
 * the environment and the shell state untouched, exactly like bash's $( ) */
char *wish_capture(const char *cmd) {
    int pfd[2];
    if (pipe(pfd) < 0) return wish_strdup("");
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return wish_strdup(""); }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], 1);
        close(pfd[1]);
        int st = run_text(cmd);
        _exit(st > 255 ? 255 : st < 0 ? 0 : st);
    }
    close(pfd[1]);
    Buf out; buf_init(&out);
    char buf[4096];
    ssize_t r;
    while ((r = read(pfd[0], buf, sizeof buf)) > 0) buf_putn(&out, buf, (size_t)r);
    close(pfd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    (void)st;
    while (out.len && out.s[out.len - 1] == '\n') out.len--; /* bash strips trailing newlines */
    if (out.s) out.s[out.len] = 0;
    return buf_take(&out);
}

/* runs cmd as a subshell: fresh variables, same stdio, status returned */
int run_isolated(const char *cmd) {
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        int st = run_text(cmd);
        _exit(st > 255 ? 255 : st < 0 ? 0 : st);
    }
    return wait_child(pid);
}

#endif
