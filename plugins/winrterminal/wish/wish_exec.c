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

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <process.h>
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
    B_WHICH, B_TYPE, B_CLEAR, B_HELP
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
    return B_NONE;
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

static int bi_echo(char **argv) {
    int nl = 1, i = 1;
    while (argv[i] && !strcmp(argv[i], "-n")) { nl = 0; i++; }
    for (; argv[i]; i++) {
        fputs(argv[i], stdout);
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
        if (!eq) continue; /* an already-set name: nothing to do in v1 */
#ifdef _WIN32
        _putenv_s(argv[i], eq + 1);
#else
        size_t n = (size_t)(eq - a);
        char *e = (char *)malloc(n + strlen(eq) + 1);
        if (!e) { fputs("wish: out of memory\n", stderr); exit(2); }
        memcpy(e, a, n);
        strcpy(e + n, eq);
        putenv(e); /* the string belongs to the environment now */
#endif
    }
    return 0;
}

static int bi_unset(char **argv) {
    for (int i = 1; argv[i]; i++) {
#ifdef _WIN32
        _putenv_s(argv[i], "");
        SetEnvironmentVariableA(argv[i], NULL); /* really remove it */
#else
        unsetenv(argv[i]);
#endif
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
        char *p = which_search(name);
        if (p) { puts(p); free(p); }
        else { printf("%s: not found\n", name); rc = 1; }
    }
    return rc;
}

static int bi_help(void) {
    fputs(
        "wish - the Windows shell (a new shell inspired by bash, not GNU bash)\n"
        "\n"
        "syntax:   cmd args...            run a program\n"
        "          cmd1 | cmd2            pipe stdout into the next stdin\n"
        "          cmd > f   >> f         redirect stdout (overwrite / append)\n"
        "          cmd 2> f  &> f         redirect stderr / both\n"
        "          cmd 2>&1               stderr follows stdout\n"
        "          cmd < f                feed the file into stdin\n"
        "          cmd1 && cmd2           run the second only when the first succeeded\n"
        "          cmd1 || cmd2           run the second only when the first failed\n"
        "          cmd ; cmd2   cmd &     sequence; & runs without waiting\n"
        "          $VAR ${VAR} $? $$      variables, last status, pid\n"
        "          'lit'  \"exp $VAR\"      quotes; globs: * ? [abc] [!abc] [a-z]\n"
        "\n"
        "builtins: cd pwd echo exit export unset env set which type clear help\n"
        "\n"
        "v1 notes: $VAR does not split into words on spaces; no job table; scripts via\n"
        "          -c and a file argument only; history is memory-only for now.\n",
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
        case B_ENV: case B_SET: print_env(); return 0;
        case B_WHICH: return bi_which(argv, 0);
        case B_TYPE: return bi_which(argv, 1);
        case B_CLEAR: fputs("\033[2J\033[H", stdout); fflush(stdout); return 0;
        case B_HELP: return bi_help();
        case B_EXIT: return bi_exit(argv);
        default: return 127;
    }
}

/* --------------------------------------------------------- argv expansion --- */

/* Expands every word into argv entries; unquoted words glob, unmatched patterns stay literal. */
static char **expand_argv(Word *words);
static void free_argv(char **argv);

int run_builtin(Cmd *c) {
    /* expands the argv of a parsed command (with globs) and runs it in-process (no redirections
     * here: the caller handles those by re-entering wish --exec or forking) */
    char **argv = expand_argv(c->argv);
    int st = run_builtin_argv(argv);
    free_argv(argv);
    return st;
}

/* --------------------------------------------------------- argv expansion --- */

/* Expands every word into argv entries; unquoted words glob, unmatched patterns stay literal. */
static char **expand_argv(Word *words) {
    Vec a; vec_init(&a);
    for (Word *w = words; w; w = w->next) {
        char *s = expand_word(w);
        if (!w->quoted) {
            char **g = glob_expand(s);
            if (g) {
                free(s);
                for (int i = 0; g[i]; i++) vec_push(&a, g[i]);
                free(g);
                continue;
            }
        }
        vec_push(&a, s);
    }
    vec_push(&a, NULL);
    return a.v; /* NULL-terminated; free with free_argv */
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

/* Expands the argvs of the whole pipeline up front (the child handles need them). */
static char ***expand_all(Cmd *cmds, int n) {
    char ***argvs = (char ***)calloc((size_t)n, sizeof(char **));
    if (!argvs) { fputs("wish: out of memory\n", stderr); exit(2); }
    int i = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next, i++) argvs[i] = expand_argv(c->argv);
    return argvs;
}

static void free_all(char ***argvs, int n) {
    for (int k = 0; k < n; k++) if (argvs[k]) { free_argv(argvs[k]); argvs[k] = NULL; }
    free(argvs);
}

static int exec_pipeline_win(Cmd *cmds, int bg) {
    int n = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next) n++;
    char ***argvs = expand_all(cmds, n);

    HANDLE prev_read = INVALID_HANDLE_VALUE;
    HANDLE tail_handle = NULL;
    DWORD tail_pid = 0;
    int status = 0;

    int i = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next, i++) {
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
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        int in_open = 0, out_open = 0, err_open = 0, dup21 = 0, redir_fail = 0;
        for (Redirect *r = c->redirs; r; r = r->next) {
            if (r->kind == R_IN) { in = open_redirect_file(r->file, R_IN); in_open = 1; }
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

        if (first_word_is_builtin(c) && n == 1 && !c->redirs) {
            status = run_builtin(c);
            fflush(stdout);
            fflush(stderr);
        } else if (first_word_is_builtin(c)) {
            status = spawn_builtin(argvs[i], in, out, err);
        } else {
            char *line;
            {
                Buf cl;
                buf_init(&cl);
                for (int a = 0; argvs[i][a]; a++) { if (a) buf_putc(&cl, ' '); quote_arg(&cl, argvs[i][a]); }
                line = buf_take(&cl);
            }
            DWORD pid = 0;
            HANDLE h = spawn_one(line, in, out, err, &pid);
            if (!h && wu_applet_id_of_arg0(argvs[i][0]) >= 0) {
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
            if (!h) {
                DWORD e = GetLastError();
                fprintf(stderr, "wish: %s: %s\n", argvs[i][0],
                        (e == 2 || e == 3) ? "command not found" : "cannot start");
                status = 127;
            } else if (bg && last) {
                printf("[%lu] %lu\n", (unsigned long)pid, (unsigned long)pid);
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
        if (last && next_write != INVALID_HANDLE_VALUE) CloseHandle(next_write);
    }

    if (tail_handle) status = wait_handle(tail_handle);
    (void)tail_pid;
    if (prev_read != INVALID_HANDLE_VALUE) CloseHandle(prev_read);
    free_all(argvs, n);
    return status;
}

int exec_line(Seg *segs, int interactive) {
    (void)interactive;
    int status = 0, prev_conn = C_SEQ;
    for (Seg *s = segs; s; s = s->next) {
        if (prev_conn == C_AND && status != 0) { prev_conn = s->conn; continue; }
        if (prev_conn == C_OR && status == 0) { prev_conn = s->conn; continue; }
        status = exec_pipeline_win(s->cmds, s->bg);
        g_ctx.last_status = status;
        prev_conn = s->conn;
        if (g_quit) break;
    }
    return status;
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

/* applies the redirections to fds 0/1/2, saving the originals; returns 0 on success */
static int apply_redirects(Cmd *c, int saved[3]) {
    saved[0] = saved[1] = saved[2] = -1;
    for (Redirect *r = c->redirs; r; r = r->next) {
        if (r->kind == R_DUP21) { if (dup2(1, 2) < 0) return 1; continue; }
        int fd = open_redirect_file(r->file, r->kind);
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

static int run_in_process(Cmd *c) {
    int saved[3];
    if (apply_redirects(c, saved)) { restore_redirects(saved); return 1; }
    int st = run_builtin(c);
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

    char ***argvs = (char ***)calloc((size_t)n, sizeof(char **));
    if (!argvs) { fputs("wish: out of memory\n", stderr); exit(2); }
    int i = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next, i++) argvs[i] = expand_argv(c->argv);

    int prev_read = -1, status = 0;
    i = 0;
    for (Cmd *c = cmds; c; c = c->pipe_next, i++) {
        int last = (i == n - 1);
        int pfd[2] = { -1, -1 };
        if (!last && pipe(pfd) < 0) { fputs("wish: pipe failed\n", stderr); status = 1; break; }

        if (first_word_is_builtin(c) && n == 1) {
            status = run_in_process(c);
            free_argv(argvs[i]);
            argvs[i] = NULL;
            if (prev_read >= 0) close(prev_read);
            continue;
        }

        pid_t pid = fork();
        if (pid < 0) { fputs("wish: fork failed\n", stderr); status = 1; if (pfd[0] >= 0) { close(pfd[0]); close(pfd[1]); } break; }
        if (pid == 0) {
            /* child: wire the pipes and the redirections, then exec or run the builtin */
            if (prev_read >= 0) { dup2(prev_read, 0); close(prev_read); }
            if (!last) { close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]); }
            int saved[3];
            if (apply_redirects(c, saved)) _exit(1);
            if (!argvs[i][0]) _exit(127);
            if (builtin_id(argvs[i][0])) _exit(run_builtin_argv(argvs[i]));
            execvp(argvs[i][0], argvs[i]);
            if (errno == ENOENT && wu_applet_id_of_arg0(argvs[i][0]) >= 0) {
                /* the wave-1 tools ship as wutils beside wish; the retry looks beside the
                 * exe (and then the cwd copy), so `cd` does not strand the fallback */
                char *wu = posix_wutils_beside(argvs[i][0]);
                if (wu) {
                    int n = 0;
                    while (argvs[i][n]) n++;
                    char **nv = (char **)malloc((size_t)(n + 2) * sizeof(char *));
                    if (nv) {
                        nv[0] = wu;
                        for (int a = 0; a < n; a++) nv[a + 1] = argvs[i][a];
                        nv[n + 1] = NULL;
                        execv(wu, nv);
                        free(nv);
                    }
                    free(wu);
                }
            }
            fprintf(stderr, "wish: %s: %s\n", argvs[i][0], errno == ENOENT ? "command not found" : "cannot start");
            _exit(errno == ENOENT ? 127 : 126);
        }
        free_argv(argvs[i]);
        argvs[i] = NULL;
        if (prev_read >= 0) close(prev_read);
        if (!last) close(pfd[1]);
        prev_read = pfd[0];
        if (bg && last) { printf("[%d] %d\n", (int)pid, (int)pid); status = 0; }
        else if (last) status = wait_child(pid);
    }
    if (prev_read >= 0) close(prev_read);
    for (int k = 0; k < n; k++) if (argvs[k]) free_argv(argvs[k]);
    free(argvs);
    return status;
}

int exec_line(Seg *segs, int interactive) {
    (void)interactive;
    int status = 0, prev_conn = C_SEQ;
    for (Seg *s = segs; s; s = s->next) {
        if (prev_conn == C_AND && status != 0) { prev_conn = s->conn; continue; }
        if (prev_conn == C_OR && status == 0) { prev_conn = s->conn; continue; }
        status = exec_pipeline_posix(s->cmds, s->bg);
        g_ctx.last_status = status;
        prev_conn = s->conn;
        if (g_quit) break;
    }
    return status;
}

#endif
