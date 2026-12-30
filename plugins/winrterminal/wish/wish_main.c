/* wish_main.c — the entry point. Modes:
 *   wish                        interactive REPL (a tty) or a stdin filter (a pipe)
 *   wish -c "line"              run one line (may hold ; && || | segments)
 *   wish script.wsh args...     run a script file
 *   wish --cwd <dir> ...        start in the folder (winrterminal/explorer pass this)
 *   wish --exec <builtin> args  hidden: runs a builtin as a pipeline child (Windows has no
 *                               fork, so a piped builtin re-enters this exe)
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

/* ------------------------------------------------------------------- runner --- */

static int run_one_line(const char *line) {
    Tok *t = lex_line(line);
    if (!t) return 1;
    Seg *segs = parse_line(t);
    if (!segs) { lex_free(t); return 0; }
    int st = exec_line(segs, g_interactive);
    seg_free(segs);
    lex_free(t);
    return st;
}

static void on_sigint(int sig) {
    (void)sig;
    if (!g_busy) fputc('\n', stderr); /* a fresh line for the next prompt */
}

static void install_sigint(void) { signal(SIGINT, on_sigint); }

/* --------------------------------------------------------------------- main --- */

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

    /* -c: one line */
    if (i < WISH_ARGC && !strcmp(argv[i], "-c") && i + 1 < WISH_ARGC) {
        static char *args0[2] = { (char *)"wish", NULL };
        g_ctx.args = args0;
        g_ctx.nargs = 1;
        int st = run_one_line(argv[i + 1]);
        return st;
    }

    /* script file */
    if (i < WISH_ARGC && strcmp(argv[i], "--")) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) {
            fprintf(stderr, "wish: %s: cannot open the file\n", argv[i]);
            return 127;
        }
        static char *sargs[64];
        int na = 0;
        for (int k = i; k < WISH_ARGC && na < 63; k++) sargs[na++] = argv[k];
        sargs[na] = NULL;
        g_ctx.args = sargs;
        g_ctx.nargs = na;
        char line[16384];
        while (fgets(line, sizeof line, f)) {
            wish_strip_escapes(line);
            size_t n = strlen(line);
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            g_busy = 1;
            run_one_line(line);
            g_busy = 0;
            if (g_quit) break;
        }
        fclose(f);
        return g_ctx.last_status;
    }

    /* interactive REPL or stdin filter */
    g_interactive =
#ifdef _WIN32
        _isatty(_fileno(stdin));
#else
        isatty(0);
#endif
    static char *args0[2] = { (char *)"wish", NULL };
    g_ctx.args = args0;
    g_ctx.nargs = 1;

    char line[16384];
    for (;;) {
        if (g_interactive) print_prompt();
        if (!fgets(line, sizeof line, stdin)) {
            if (g_interactive) {
                clearerr(stdin); /* Ctrl+C aborted the read: offer a fresh prompt */
                continue;
            }
            break;
        }
        wish_strip_escapes(line);
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n) continue;
        g_busy = 1;
        run_one_line(line);
        g_busy = 0;
        if (g_quit) break;
    }
    if (g_interactive) fputs("exit\n", stderr);
    return g_ctx.last_status;
}
