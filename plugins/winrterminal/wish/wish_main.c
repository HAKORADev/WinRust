/* wish_main.c — the entry point. Modes:
 *   wish                        interactive REPL (a tty) or a stdin filter (a pipe)
 *   wish -c "line" [name args]  run one line (may hold ; && || | segments and compounds);
 *                               the optional name and args become $0..$N, like bash
 *   wish script.sh args...      run a script file ($0..$N from the arguments)
 *   wish --cwd <dir> ...        start in the folder (winrterminal/explorer pass this)
 *   wish --version | --help     the version line / the usage text
 *   wish --exec <builtin> args  hidden: runs a builtin as a pipeline child (Windows has no
 *                               fork, so a piped builtin re-enters this exe)
 * An interactive shell sources ~/.wishrc before the first prompt, like bash's ~/.bashrc.
 * Everything the user sees is UTF-8. */
#include "wish.h"

#include <signal.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <direct.h>
#include <process.h>
#include <io.h> /* _isatty, _fileno */
#pragma comment(lib, "shell32.lib")
#else
#include <unistd.h>
#endif

#define WISH_VERSION "wish 2.0 (WinRust patch-2) — a bash-flavoured POSIX-style shell for Windows; not GNU bash"

extern int run_builtin_argv(char **argv);

/* ------------------------------------------------------------------ prompt --- */

static const char *env_first(const char *a, const char *b) {
    const char *v = getenv(a);
    if (v && *v) return v;
    return getenv(b);
}

static void prompt_expand(Buf *b, const char *ps1) {
    for (const char *p = ps1; *p; p++) {
        if (*p != '\\') { buf_putc(b, *p); continue; }
        p++;
        switch (*p) {
            case 'u': buf_puts(b, env_first("USERNAME", "USER") ? env_first("USERNAME", "USER") : "user"); break;
            case 'h': buf_puts(b, env_first("COMPUTERNAME", "HOSTNAME") ? env_first("COMPUTERNAME", "HOSTNAME") : "windows"); break;
            case 'w': {
                char cwd[4096];
#ifdef _WIN32
                if (_getcwd(cwd, sizeof cwd)) {
#else
                if (getcwd(cwd, sizeof cwd)) {
#endif
                    const char *home = env_first("USERPROFILE", "HOME");
                    size_t hl = home ? strlen(home) : 0;
                    if (hl && !strncmp(cwd, home, hl)) buf_puts(b, "~"), buf_puts(b, cwd + hl);
                    else buf_puts(b, cwd);
                }
                break;
            }
            case '$': buf_putc(b, '$'); break;
            case 0: buf_putc(b, '\\'); p--; break;
            default: buf_putc(b, '\\'); buf_putc(b, *p); break;
        }
    }
}

static void print_prompt(void) {
    const char *ps1 = getenv("PS1");
    Buf b; buf_init(&b);
    prompt_expand(&b, (ps1 && *ps1) ? ps1 : "\\u@\\h:\\w$ ");
    fputs(b.s ? b.s : "$ ", stderr);
    fflush(stderr);
    buf_free(&b);
}

static void print_ps2(void) {
    const char *ps2 = getenv("PS2");
    fputs((ps2 && *ps2) ? ps2 : "> ", stderr);
    fflush(stderr);
}

/* ------------------------------------------------------------------- rc file --- */

/* sources ~/.wishrc (USERPROFILE on Windows) for an interactive shell; a missing file is
 * silent, a broken one reports but cannot stop the shell */
static void run_wishrc(void) {
    const char *home = env_first("USERPROFILE", "HOME");
    if (!home || !*home) return;
    Buf path; buf_init(&path);
    buf_puts(&path, home);
    if (home[strlen(home) - 1] != '/' && home[strlen(home) - 1] != '\\') buf_putc(&path, '/');
    buf_puts(&path, ".wishrc");
    FILE *f = fopen(path.s, "rb");
    buf_free(&path);
    if (!f) return;
    Buf text; buf_init(&text);
    char chunk[8192];
    size_t r;
    while ((r = fread(chunk, 1, sizeof chunk, f)) > 0) buf_putn(&text, chunk, r);
    fclose(f);
    char *body = buf_take(&text);
    run_text(body);
    free(body);
    g_fatal = 0; /* an rc problem never poisons the session */
}

/* --------------------------------------------------------------------- main --- */

static void on_sigint(int sig) {
    (void)sig;
    if (!g_busy) fputc('\n', stderr); /* a fresh line for the next prompt */
}

static void install_sigint(void) { signal(SIGINT, on_sigint); }

static int wish_isatty_stdin(void) {
#ifdef _WIN32
    return _isatty(_fileno(stdin));
#else
    return isatty(0);
#endif
}

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
    /* the real wide command line: CRT main() argv loses Unicode on Windows */
    int wn = 0;
    wchar_t **wv = CommandLineToArgvW(GetCommandLineW(), &wn);
    char **uargv = NULL;
    int uargc = argc;
    if (wv && wn > 0) {
        uargv = (char **)calloc((size_t)wn + 1, sizeof(char *));
        if (uargv) {
            for (int i = 0; i < wn; i++) {
                uargv[i] = wish_utf8(wv[i]);
                if (!uargv[i]) uargv[i] = wish_strdup("");
            }
            uargc = wn;
            argv = uargv;
        }
    }
    if (wv) LocalFree(wv);
#define WISH_ARGC uargc
    g_ctx.pid = (unsigned long)_getpid();
#else
#define WISH_ARGC argc
    g_ctx.pid = (unsigned long)getpid();
#endif

    setvbuf(stdout, NULL, _IONBF, 0);
    install_sigint();
    g_interactive = 0;

    const char *cwdarg = NULL;
    int i = 1;
    for (; i < WISH_ARGC; i++) {
        if (!strcmp(argv[i], "--cwd") && i + 1 < WISH_ARGC) { cwdarg = argv[i + 1]; i++; continue; }
        break;
    }
    if (cwdarg) {
#ifdef _WIN32
        wchar_t *w = wish_utf16(cwdarg);
        if (w) { _wchdir(w); free(w); }
#else
        chdir(cwdarg);
#endif
    }

    /* --exec: builtin runner for pipeline children */
    if (i < WISH_ARGC && !strcmp(argv[i], "--exec")) {
        char **bargv = &argv[i + 1];
        if (!bargv[0]) return 127;
        int st = run_builtin_argv(bargv);
        fflush(stdout);
        fflush(stderr);
        return st;
    }

    /* --version and --help */
    if (i < WISH_ARGC && !strcmp(argv[i], "--version")) {
        puts(WISH_VERSION);
        return 0;
    }
    if (i < WISH_ARGC && !strcmp(argv[i], "--help")) {
        char *help_argv[2];
        help_argv[0] = (char *)"help";
        help_argv[1] = NULL;
        int st = run_builtin_argv(help_argv);
        fflush(stdout);
        return st;
    }

    /* -c: one line; the optional name and args that follow become $0..$N (bash's rule) */
    if (i < WISH_ARGC && !strcmp(argv[i], "-c")) {
        if (i + 1 >= WISH_ARGC) {
            fputs("wish: -c: option requires an argument\n", stderr);
            return 2;
        }
        char **cargs = (i + 2 <= WISH_ARGC) ? &argv[i + 2] : NULL;
        int nc = 0;
        while (cargs && cargs[nc]) nc++;
        if (nc > 0) {
            ctx_set_args(cargs, nc); /* $0 = the name, $1.. = the rest */
        } else {
            static char *args0[2] = { (char *)"wish", NULL };
            g_ctx.args = args0;
            g_ctx.nargs = 1;
        }
        int st = run_text(argv[i + 1]);
        if (wish_take_script_exit()) { /* ${x?msg} ends a -c run too, like bash -c
                                        * (bash's own -c rc for this is its odd 127; the
                                        * honest wish rc is 1, pinned in the battery) */
            g_ctx.last_status = 1;
            return 1;
        }
        return st;
    }

    /* an unknown option: bash prints usage and exits 2 */
    if (i < WISH_ARGC && argv[i][0] == '-' && argv[i][1] && strcmp(argv[i], "--")) {
        fprintf(stderr, "wish: %s: unknown option\n", argv[i]);
        fputs("usage: wish [-c line] [script.sh args...] [--cwd DIR]\n", stderr);
        return 2;
    }

    /* script file: the whole file goes through the compound layer, so multi-line
     * if/for/while/case/functions and heredocs work exactly as they do on the prompt */
    if (i < WISH_ARGC && strcmp(argv[i], "--")) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) {
            fprintf(stderr, "wish: %s: cannot open the file\n", argv[i]);
            return 127;
        }
        Buf text; buf_init(&text);
        char chunk[16384];
        size_t r;
        while ((r = fread(chunk, 1, sizeof chunk, f)) > 0) buf_putn(&text, chunk, r);
        fclose(f);
        char **sargs = &argv[i];
        int na = 0;
        while (sargs[na]) na++;
        ctx_set_args(sargs, na); /* $0 = the script, $1.. = the arguments */
        char *body = buf_take(&text);
        g_busy = 1;
        int st = run_text(body);
        g_busy = 0;
        free(body);
        if (wish_take_script_exit()) { /* ${x?msg} ends a script with rc 1, like bash */
            g_ctx.last_status = 1;
            return 1;
        }
        return st;
    }

    /* interactive REPL or stdin filter */
    g_interactive = wish_isatty_stdin();
    static char *args0[2] = { (char *)"wish", NULL };
    g_ctx.args = args0;
    g_ctx.nargs = 1;
    if (g_interactive) run_wishrc();

    Buf pending; buf_init(&pending);
    char line[16384];
    for (;;) {
        if (g_interactive) {
            if (pending.len) print_ps2();
            else print_prompt();
        }
        if (!fgets(line, sizeof line, stdin)) {
            if (g_interactive) {
                clearerr(stdin); /* Ctrl+C aborted the read: offer a fresh prompt */
                buf_free(&pending);
                buf_init(&pending);
                continue;
            }
            break;
        }
        wish_strip_escapes(line);
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (pending.len) buf_putc(&pending, '\n');
        buf_puts(&pending, line);
        /* keep reading while the command is still open (if/for/heredoc/quotes/continuation) */
        size_t end = 0;
        Vec dummy; vec_init(&dummy);
        int r = scan_next_command(pending.s, &end, &dummy);
        vec_free(&dummy);
        if (r == 1) continue; /* more input needed: PS2 follows */
        if (r < 0) {
            buf_free(&pending);
            buf_init(&pending);
            continue;
        }
        char *cmdtext = buf_take(&pending);
        buf_init(&pending);
        g_busy = 1;
        run_text(cmdtext);
        g_busy = 0;
        free(cmdtext);
        if (wish_take_script_exit()) { /* a stdin filter (a piped script) ends on ?, like bash */
            if (!g_interactive) { g_ctx.last_status = 1; break; }
        }
        if (g_quit) break;
    }
    if (g_interactive) fputs("exit\n", stderr);
    return g_ctx.last_status;
}
