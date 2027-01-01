/* wu_fs.c — the filesystem half of wave 1: pwd, mkdir, rm, touch, cp, mv, ls, plus the
 * primitives every applet shares.
 *
 * Dual branch like the shell: the Windows side does its path work through wide APIs
 * (GetFileAttributesW, FindFirstFileW, CreateDirectoryW, MoveFileExW...) with UTF-8 in and out
 * via the wish codec, the POSIX side uses the ordinary calls so the host replica compiles and
 * tests the same logic. The r25 lesson is honoured: windows.h lives inside its branch. */
#include "wu.h"
#include <errno.h>
#include <ctype.h>

#ifdef _WIN32
#include <io.h>
#include <time.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <utime.h>
#endif

/* ============================================================== primitives === */

int wu_exists(const char *path) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return 0;
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st;
    return stat(path, &st) == 0;
#endif
}

int wu_is_dir(const char *path) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return 0;
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

int wu_mkdir_one(const char *path) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return -1;
    int ok = CreateDirectoryW(w, NULL) != 0;
    free(w);
    return ok ? 0 : -1;
#else
    return mkdir(path, 0777) == 0 ? 0 : -1;
#endif
}

/* map a failed Win32 call to an errno the strerror() callers can print (find -delete
 * reports the reason like GNU); POSIX wrappers inherit rmdir/unlink's errno for free */
#ifdef _WIN32
static void wu_winerrno(void) {
    DWORD e = GetLastError();
    switch (e) {
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        errno = EACCES;
        break;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        errno = ENOENT;
        break;
    case ERROR_DIR_NOT_EMPTY:
        errno = ENOTEMPTY;
        break;
    default:
        errno = EIO;
        break;
    }
}
#endif

int wu_unlink_one(const char *path) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return -1;
    int ok = DeleteFileW(w) != 0;
    if (!ok) wu_winerrno();
    free(w);
    return ok ? 0 : -1;
#else
    return unlink(path) == 0 ? 0 : -1;
#endif
}

int wu_rmdir_one(const char *path) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return -1;
    int ok = RemoveDirectoryW(w) != 0;
    if (!ok) wu_winerrno();
    free(w);
    return ok ? 0 : -1;
#else
    return rmdir(path) == 0 ? 0 : -1;
#endif
}

int wu_copy_file(const char *src, const char *dst) {
#ifdef _WIN32
    wchar_t *ws = wish_utf16(src), *wd = wish_utf16(dst);
    if (!ws || !wd) { free(ws); free(wd); return -1; }
    int ok = CopyFileW(ws, wd, FALSE) != 0;
    free(ws); free(wd);
    return ok ? 0 : -1;
#else
    FILE *in = fopen(src, "rb"), *out = NULL;
    if (!in) return -1;
    out = fopen(dst, "wb");
    if (!out) { fclose(in); return -1; }
    char buf[65536];
    size_t n;
    int rc = 0;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) { rc = -1; break; }
    if (ferror(in)) rc = -1;
    fclose(in);
    if (fclose(out) != 0) rc = -1;
    return rc;
#endif
}

int wu_move_one(const char *src, const char *dst) {
#ifdef _WIN32
    wchar_t *ws = wish_utf16(src), *wd = wish_utf16(dst);
    if (!ws || !wd) { free(ws); free(wd); return -1; }
    int ok = MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) != 0;
    free(ws); free(wd);
    return ok ? 0 : -1;
#else
    if (rename(src, dst) == 0) return 0;
    if (errno != EXDEV) return -1;
    return -2; /* cross volume: the caller falls back to copy + delete */
#endif
}

int wu_touch_file(const char *path) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return -1;
    HANDLE h = CreateFileW(w, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return -1;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    int ok = SetFileTime(h, NULL, NULL, &now) != 0;
    CloseHandle(h);
    return ok ? 0 : -1;
#else
    int fd = open(path, O_CREAT | O_WRONLY, 0666); /* utime alone will not create */
    if (fd < 0) return -1;
    close(fd);
    return utime(path, NULL) == 0 ? 0 : -1;
#endif
}

/* seconds since the epoch from a Windows FILETIME */
#ifdef _WIN32
static long long filetime_to_time(const FILETIME *ft) {
    long long t = ((long long)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    return (t - 116444736000000000LL) / 10000000LL;
}
#endif

static char *wu_strdup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) wu_die();
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

char *wu_path_join(const char *a, const char *b) {
    size_t la = strlen(a);
#ifdef _WIN32
    char sep = '\\';
#else
    char sep = '/';
#endif
    int need_sep = la && a[la - 1] != '/' && a[la - 1] != sep;
    size_t total = la + (size_t)need_sep + strlen(b) + 1;
    char *p = (char *)malloc(total);
    if (!p) wu_die();
    if (need_sep) snprintf(p, total, "%s%c%s", a, sep, b);
    else snprintf(p, total, "%s%s", a, b);
    return p;
}

/* one directory listing, name-sorted; the dot entries are always filtered (ls -a adds its
 * own "." and ".." so a listing never depends on platform quirks) */
WuEnt *wu_list_dir(const char *path, int *count) {
    *count = 0;
    int cap = 32;
    WuEnt *v = (WuEnt *)malloc((size_t)cap * sizeof(WuEnt));
    if (!v) wu_die();
    int n = 0;
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) { free(v); return NULL; }
    size_t wl = wcslen(w);
    wchar_t *pat = (wchar_t *)malloc((wl + 3) * sizeof(wchar_t));
    if (!pat) wu_die();
    wcscpy(pat, w);
    wcscat(pat, L"\\*");
    free(w);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    free(pat);
    if (h == INVALID_HANDLE_VALUE) { free(v); return NULL; }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        char *name = wish_utf8(fd.cFileName);
        if (!name) continue;
        if (n == cap) { cap *= 2; WuEnt *nv = (WuEnt *)realloc(v, (size_t)cap * sizeof(WuEnt)); if (!nv) wu_die(); v = nv; }
        v[n].name = name;
        v[n].size = ((long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        v[n].mtime = filetime_to_time(&fd.ftLastWriteTime);
        v[n].isdir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        v[n].readonly = (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
        n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(path);
    if (!d) { free(v); return NULL; }
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char *full = wu_path_join(path, e->d_name);
        struct stat st;
        if (stat(full, &st)) { free(full); continue; }
        if (n == cap) { cap *= 2; WuEnt *nv = (WuEnt *)realloc(v, (size_t)cap * sizeof(WuEnt)); if (!nv) wu_die(); v = nv; }
        v[n].name = wu_strdup_n(e->d_name, strlen(e->d_name));
        v[n].size = (long long)st.st_size;
        v[n].mtime = (long long)st.st_mtime;
        v[n].isdir = S_ISDIR(st.st_mode);
        v[n].readonly = access(full, W_OK) != 0;
        free(full);
        n++;
    }
    closedir(d);
#endif
    /* name sort, byte order */
    for (int i = 1; i < n; i++) {
        WuEnt t = v[i];
        int j = i - 1;
        while (j >= 0 && strcmp(v[j].name, t.name) > 0) { v[j + 1] = v[j]; j--; }
        v[j + 1] = t;
    }
    *count = n;
    return v;
}

void wu_free_ents(WuEnt *e, int count) {
    for (int i = 0; i < count; i++) free(e[i].name);
    free(e);
}

void wu_mode_str(int isdir, int readonly, char out[11]) {
    out[0] = isdir ? 'd' : '-';
    for (int t = 0; t < 3; t++) {
        out[1 + t * 3] = 'r';
        out[2 + t * 3] = (isdir || !readonly) ? 'w' : '-';
        out[3 + t * 3] = isdir ? 'x' : '-';
    }
    out[10] = 0; /* the type plus three triads fill 0..9, the NUL lands at 10 */
}

/* ============================================================== the applets === */

int wu_pwd(int argc, char **argv) {
    (void)argc; (void)argv;
#ifdef _WIN32
    wchar_t buf[4096];
    DWORD n = GetCurrentDirectoryW(4096, buf);
    if (!n || n >= 4096) { fputs("pwd: cannot read the current directory\n", stderr); return 1; }
    char *u = wish_utf8(buf);
    if (!u) return 1;
    puts(u);
    free(u);
    return 0;
#else
    char buf[4096];
    if (!getcwd(buf, sizeof buf)) { fputs("pwd: cannot read the current directory\n", stderr); return 1; }
    puts(buf);
    return 0;
#endif
}

/* is this operand a filesystem root? preserve-root: rm never removes "/", "\", "C:", "C:\" */
int wu_root_like(const char *p) {
    if (!*p) return 1;
    int seps = 0;
    for (const char *q = p; *q; q++) if (*q == '/' || *q == '\\') seps++;
    if (strspn(p, "/\\") == strlen(p) && seps == (int)strlen(p)) return 1; /* all separators */
    const char *e = p + strlen(p);
    while (e > p && (e[-1] == '/' || e[-1] == '\\')) e--; /* strip trailing separators */
    size_t n = (size_t)(e - p);
    if (n == 2 && isalpha((unsigned char)p[0]) && p[1] == ':') return 1; /* drive with no path */
    return 0;
}

/* the honest dot guard: operand's final component is "." or ".." */
int wu_final_dot(const char *p) {
    const char *last = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') last = q + 1;
    return strcmp(last, ".") == 0 || strcmp(last, "..") == 0;
}

static int rm_tree(const char *path) {
    if (wu_final_dot(path) || wu_root_like(path)) {
        fprintf(stderr, "rm: refusing to remove '%s' (it is ., .. or a root)\n", path);
        return 1;
    }
    int count = 0, rc = 0;
    WuEnt *e = wu_list_dir(path, &count);
    if (e) {
        for (int i = 0; i < count; i++) {
            char *full = wu_path_join(path, e[i].name);
            if (e[i].isdir) rc |= rm_tree(full);
            else if (wu_unlink_one(full)) fprintf(stderr, "rm: %s: cannot remove\n", full), rc = 1;
            free(full);
        }
        wu_free_ents(e, count);
    }
    if (wu_rmdir_one(path)) { fprintf(stderr, "rm: %s: cannot remove\n", path); rc = 1; }
    return rc;
}

int wu_rm(int argc, char **argv) {
    int rec = 0, force = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'r' || *p == 'R') rec = 1;
            else if (*p == 'f') force = 1;
            else { fprintf(stderr, "rm: unknown flag -%c\n", *p); return 2; }
        }
    }
    if (i >= argc) { fputs("rm: no operands\n", stderr); return 2; }
    int rc = 0;
    for (int k = i; k < argc; k++) {
        const char *p = argv[k];
        if (wu_final_dot(p) && rec) {
            fprintf(stderr, "rm: refusing to remove '%s' (it is . or ..)\n", p);
            rc = 1;
            continue;
        }
        if (!wu_exists(p)) {
            if (!force) fprintf(stderr, "rm: %s: no such file\n", p), rc = 1;
            continue;
        }
        if (wu_is_dir(p)) {
            if (!rec) { fprintf(stderr, "rm: %s: is a directory (use -r)\n", p); rc = 1; continue; }
            rc |= rm_tree(p);
        } else if (wu_root_like(p) && strlen(p) <= 3) {
            fprintf(stderr, "rm: refusing to remove '%s' (preserve-root)\n", p);
            rc = 1;
        } else if (wu_unlink_one(p)) {
            fprintf(stderr, "rm: %s: cannot remove\n", p);
            rc = 1;
        }
    }
    return rc;
}

/* mkdir with parents: creates every prefix that does not exist yet; returns 0/1.
 * verbose prints GNU's "created directory" line for each dir it really creates. */
static int mkdir_parents(const char *path, int verbose) {
    char *tmp = wu_strdup_n(path, strlen(path));
    size_t n = strlen(tmp);
    while (n > 1 && (tmp[n - 1] == '/' || tmp[n - 1] == '\\')) tmp[--n] = 0; /* trailing seps */
    for (size_t k = 1; k < n; k++) {
#ifdef _WIN32
        if (tmp[k] != '/' && tmp[k] != '\\') continue;
        if (tmp[k - 1] == ':') continue; /* C:\ is not a directory to create */
#else
        if (tmp[k] != '/') continue;
#endif
        char sep = tmp[k];
        tmp[k] = 0;
        int created = 0;
        if (!wu_exists(tmp)) {
            if (wu_mkdir_one(tmp)) {
                fprintf(stderr, "mkdir: %s: cannot create\n", tmp);
                free(tmp);
                return 1;
            }
            created = 1;
        }
        if (verbose && created) fprintf(stderr, "mkdir: created directory '%s'\n", tmp);
        tmp[k] = sep;
    }
    int created = 0;
    if (!wu_exists(tmp)) {
        if (wu_mkdir_one(tmp)) {
            fprintf(stderr, "mkdir: %s: cannot create\n", tmp);
            free(tmp);
            return 1;
        }
        created = 1;
    }
    if (verbose && created) fprintf(stderr, "mkdir: created directory '%s'\n", tmp);
    free(tmp);
    return 0;
}

int wu_mkdir(int argc, char **argv) {
    int parents = 0, verbose = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'p') parents = 1;
            else if (*p == 'v') verbose = 1;
            else { fprintf(stderr, "mkdir: unknown flag -%c\n", *p); return 2; }
        }
    }
    if (i >= argc) { fputs("mkdir: no operands\n", stderr); return 2; }
    int rc = 0;
    for (int k = i; k < argc; k++) {
        if (wu_exists(argv[k])) {
            if (!parents) { fprintf(stderr, "mkdir: %s: exists\n", argv[k]); rc = 1; }
            continue;
        }
        if (parents) rc |= mkdir_parents(argv[k], verbose);
        else if (wu_mkdir_one(argv[k])) { fprintf(stderr, "mkdir: %s: cannot create\n", argv[k]); rc = 1; }
        else if (verbose) fprintf(stderr, "mkdir: created directory '%s'\n", argv[k]);
    }
    return rc;
}

int wu_touch(int argc, char **argv) {
    int nocreate = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'c') nocreate = 1;
            else { fprintf(stderr, "touch: unknown flag -%c\n", *p); return 2; }
        }
    }
    if (i >= argc) { fputs("touch: no operands\n", stderr); return 2; }
    int rc = 0;
    for (int k = i; k < argc; k++) {
        if (wu_touch_file(argv[k])) {
            if (!nocreate || wu_exists(argv[k])) {
                fprintf(stderr, "touch: %s: cannot touch\n", argv[k]);
                rc = 1;
            }
        }
    }
    return rc;
}

/* ------------------------------------------------------------- cp / mv trees --- */

/* recursive copy of a directory; dst must not exist (the caller checked) */
static int copy_tree(const char *src, const char *dst) {
    if (wu_mkdir_one(dst)) { fprintf(stderr, "cp: %s: cannot create\n", dst); return 1; }
    int count = 0, rc = 0;
    WuEnt *e = wu_list_dir(src, &count);
    if (!e) { fprintf(stderr, "cp: %s: cannot read\n", src); return 1; }
    for (int i = 0; i < count; i++) {
        char *s2 = wu_path_join(src, e[i].name);
        char *d2 = wu_path_join(dst, e[i].name);
        if (e[i].isdir) rc |= copy_tree(s2, d2);
        else if (wu_copy_file(s2, d2)) { fprintf(stderr, "cp: %s: cannot copy\n", s2); rc = 1; }
        free(s2); free(d2);
    }
    wu_free_ents(e, count);
    return rc;
}

static int rm_tree_quiet(const char *path) { /* for mv's cross-volume fallback */
    int count = 0, rc = 0;
    WuEnt *e = wu_list_dir(path, &count);
    if (e) {
        for (int i = 0; i < count; i++) {
            char *full = wu_path_join(path, e[i].name);
            if (e[i].isdir) rc |= rm_tree_quiet(full);
            else if (wu_unlink_one(full)) rc = 1;
            free(full);
        }
        wu_free_ents(e, count);
    }
    if (wu_rmdir_one(path)) rc = 1;
    return rc;
}

/* copies a dir (recursively) to a path that does not exist yet */
static int copy_dir_into(const char *src, const char *dst) {
    if (wu_exists(dst)) { fprintf(stderr, "cp: %s: exists\n", dst); return 1; }
    return copy_tree(src, dst);
}

/* moves one operand into dst (dst normalized by the caller); 0 ok, 1 error */
static int move_operand(const char *src, const char *dst) {
    int r = wu_move_one(src, dst);
    if (r == 0) return 0;
    if (wu_is_dir(src)) { /* cross-volume directory: copy then delete */
        if (copy_dir_into(src, dst)) return 1;
        rm_tree_quiet(src);
        return 0;
    }
    /* cross-volume file: copy + unlink */
    if (wu_copy_file(src, dst)) { fprintf(stderr, "mv: %s: cannot move\n", src); return 1; }
    if (wu_unlink_one(src)) { fprintf(stderr, "mv: %s: copied but not removed\n", src); return 1; }
    return 0;
}

/* shared operand loop for cp and mv: sources... dst */
static int copymove(int argc, char **argv, const char *prog, int recursive) {
    if (argc < 3) { fprintf(stderr, "%s: need a destination\n", prog); return 2; }
    const char *dst = argv[argc - 1];
    int dst_is_dir = wu_is_dir(dst);
    if (argc > 3 && !dst_is_dir) { fprintf(stderr, "%s: %s: not a directory\n", prog, dst); return 1; }
    int is_cp = strcmp(prog, "cp") == 0;
    int rc = 0;
    for (int k = 1; k < argc - 1; k++) {
        const char *src = argv[k];
        if (!wu_exists(src)) { fprintf(stderr, "%s: %s: no such file\n", prog, src); rc = 1; continue; }
        char *target;
        if (dst_is_dir) {
            const char *base = src;
            for (const char *q = src; *q; q++) if (*q == '/' || *q == '\\') base = q + 1;
            target = wu_path_join(dst, base);
        } else {
            target = wu_strdup_n(dst, strlen(dst));
        }
        if (wu_is_dir(src)) {
            if (!recursive) {
                fprintf(stderr, "%s: %s: is a directory (use -r)\n", prog, src);
                rc = 1;
            } else if (is_cp) {
                if (copy_dir_into(src, target)) rc = 1;
            } else if (move_operand(src, target)) {
                rc = 1;
            }
        } else if (is_cp) {
            if (wu_copy_file(src, target)) { fprintf(stderr, "cp: %s: cannot copy\n", src); rc = 1; }
        } else if (move_operand(src, target)) {
            rc = 1;
        }
        free(target);
    }
    return rc;
}

int wu_cp(int argc, char **argv) {
    int rec = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'r' || *p == 'R') rec = 1;
            else { fprintf(stderr, "cp: unknown flag -%c\n", *p); return 2; }
        }
    }
    return copymove(argc - i + 1, argv + i - 1, "cp", rec);
}

int wu_mv(int argc, char **argv) {
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'f' || *p == 'i') continue; /* overwrite is the only mode; no prompts */
            else { fprintf(stderr, "mv: unknown flag -%c\n", *p); return 2; }
        }
    }
    return copymove(argc - i + 1, argv + i - 1, "mv", 1);
}

/* --------------------------------------------------------------------------- ls --- */

#ifdef _WIN32
static int tty_width(void) {
    HANDLE h = (HANDLE)_get_osfhandle(_fileno(stdout));
    CONSOLE_SCREEN_BUFFER_INFO cs;
    if (GetConsoleScreenBufferInfo(h, &cs)) return cs.srWindow.Right - cs.srWindow.Left + 1;
    return 80;
}
#else
static int tty_width(void) { return 80; } /* the replica has no tty sizing; 80 is fine */
#endif

static void ls_date(long long t, char *out, size_t n) {
    time_t tt = (time_t)t;
    struct tm *tm = localtime(&tt);
    if (tm) strftime(out, n, "%Y-%m-%d %H:%M", tm);
    else snprintf(out, n, "?");
}

static void ls_long(const WuEnt *e) {
    char mode[11], date[32];
    wu_mode_str(e->isdir, e->readonly, mode);
    ls_date(e->mtime, date, sizeof date);
    printf("%s %10lld %s %s\n", mode, e->size, date, e->name);
}

typedef struct LsOpt {
    int all, longf, one, columns, rec;
} LsOpt;

/* prints one directory block (optionally the dot rows, the entries, then -R recursion into
 * the subdirectories in listing order, each with its own header); returns 0 or 1 */
static int ls_dir(const char *path, const LsOpt *o, int *blocks, int header) {
    int count = 0;
    WuEnt *e = wu_list_dir(path, &count);
    if (!e) { fprintf(stderr, "ls: %s: cannot read\n", path); return 1; }
    if ((*blocks)++) printf("\n");
    if (header) printf("%s:\n", path);
    if (o->all) {
        /* . and .. lead the listing, with their own metadata when long-form */
        WuEnt dots[2];
        if (o->longf) {
            char *d1 = wu_path_join(path, ".");
            char *d2 = wu_path_join(path, "..");
            if (wu_stat_ent(d1, ".", &dots[0])) { free(d1); }
            else ls_long(&dots[0]);
            if (wu_stat_ent(d2, "..", &dots[1])) { free(d2); }
            else ls_long(&dots[1]);
            free(d1); free(d2);
        } else {
            printf(".\n..\n");
        }
    }
    if (o->longf) {
        for (int j = 0; j < count; j++) ls_long(&e[j]);
    } else if (o->columns) {
        int width = tty_width(), maxlen = 1;
        for (int j = 0; j < count; j++) {
            int l = (int)strlen(e[j].name);
            if (l > maxlen) maxlen = l;
        }
        int col = maxlen + 2;
        if (col > width) col = width;
        int per = width / col; if (per < 1) per = 1;
        for (int j = 0; j < count; j++) {
            if (j && j % per == 0) printf("\n");
            if (j % per == per - 1 || j == count - 1) printf("%s\n", e[j].name);
            else printf("%-*s", col, e[j].name);
        }
    } else {
        for (int j = 0; j < count; j++) printf("%s\n", e[j].name);
    }
    int rc = 0;
    if (o->rec) {
        for (int j = 0; j < count; j++) {
            if (!e[j].isdir) continue;
            char *full = wu_path_join(path, e[j].name);
            rc |= ls_dir(full, o, blocks, 1);
            free(full);
        }
    }
    wu_free_ents(e, count);
    return rc;
}

/* stats one path into a WuEnt; dispname is what ls prints (a "." or ".." row keeps the
 * short name). Returns 0 or -1. Public since round 27: find and du use it too. */
int wu_stat_ent(const char *path, const char *dispname, WuEnt *e) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    WIN32_FIND_DATAW fd;
    HANDLE h = w ? FindFirstFileW(w, &fd) : INVALID_HANDLE_VALUE;
    free(w);
    if (h == INVALID_HANDLE_VALUE) return -1;
    FindClose(h);
    e->size = ((long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    e->mtime = filetime_to_time(&fd.ftLastWriteTime);
    e->isdir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    e->readonly = (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
#else
    struct stat st;
    if (stat(path, &st)) return -1;
    e->size = (long long)st.st_size;
    e->mtime = (long long)st.st_mtime;
    e->isdir = S_ISDIR(st.st_mode);
    e->readonly = access(path, W_OK) != 0;
#endif
    e->name = (char *)dispname; /* borrowed: the caller owns the storage */
    return 0;
}

int wu_ls(int argc, char **argv) {
    LsOpt o = {0, 0, 0, 0, 0};
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'a') o.all = 1;
            else if (*p == 'l') o.longf = 1;
            else if (*p == '1') o.one = 1;
            else if (*p == 'R') o.rec = 1;
            else { fprintf(stderr, "ls: unknown flag -%c\n", *p); return 2; }
        }
    }
    /* the operands: "." when none were given */
    char *dotbuf[2] = { (char *)".", NULL };
    char **ops = argv + i;
    int nops = argc - i;
    if (nops == 0) { ops = dotbuf; nops = 1; }
    int tty = 0;
#ifdef _WIN32
    tty = _isatty(_fileno(stdout));
#else
    tty = isatty(1);
#endif
    o.columns = tty && !o.longf && !o.one ? 1 : 0;

    int rc = 0, blocks = 0;
    for (int k = 0; k < nops; k++) {
        const char *path = ops[k];
        if (!wu_exists(path)) { fprintf(stderr, "ls: %s: no such file\n", path); rc = 1; continue; }
        if (!wu_is_dir(path)) {
            WuEnt e;
            if (o.longf) {
                if (wu_stat_ent(path, path, &e)) { fprintf(stderr, "ls: %s: cannot read\n", path); rc = 1; continue; }
                if (blocks++) printf("\n");
                ls_long(&e);
            } else {
                if (blocks++) printf("\n");
                printf("%s\n", path);
            }
            continue;
        }
        rc |= ls_dir(path, &o, &blocks, nops > 1 || o.rec);
    }
    return rc;
}
