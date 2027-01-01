/* wu_wave2.c — the wave-2 half of wutils (round 27): sort uniq sed find ln rmdir dirname
 * basename tee sleep true false yes date df du, plus the -name glob find needs.
 *
 * Same story as waves past: the Windows side does its path work through wide APIs with UTF-8
 * in and out via the shell's codec (wu.h includes windows.h inside its branch — the r25
 * lesson), the POSIX branch mirrors everything so the host replica builds and tests the same
 * logic. Honest scope everywhere: sed speaks s/d/p/q with \1..\9 replacement refs (r34;
 * pattern-side \1 backrefs are NOT in the engine) with -i
 * (in-place through a same-directory temp file + rename, -i.suffix keeps a backup; GNU's
 * exit codes: no input files 4, an unreadable operand 2), find ANDs its predicates (no -o,
 * no parentheses), df/du report byte sizes, date's +FORMAT knows a small specifier set,
 * ln -s falls back to a directory junction on stock Windows when the symlink privilege is
 * missing (the target must be an existing directory then). */
#include "wu.h"
#include <ctype.h>
#include <errno.h>
#include <time.h>

#ifdef _WIN32
#include <io.h>
#include <process.h> /* _getpid for the sed -i temp names */
#include <winioctl.h> /* FSCTL_SET_REPARSE_POINT for the ln -s junction fallback */
#else
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#endif

/* ----------------------------------------------------------- small helpers --- */

static char *w2_strdup(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) wu_die();
    memcpy(p, s, n + 1);
    return p;
}

static char *w2_strdup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) wu_die();
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static int w2_is_sep(char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static int w2_foldcmp(const char *a, const char *b) {
    while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

/* "12.3M"-style human size; the shared df/du formatter */
static void w2_human(long long b, char *out, size_t n) {
    if (b < 0) { snprintf(out, n, "?"); return; }
    double v = (double)b;
    const char *units[] = { "K", "M", "G", "T" };
    int ui = 0;
    while (v >= 1024.0 && ui < 4) { v /= 1024.0; ui++; }
    if (ui == 0) snprintf(out, n, "%lld", b);
    else snprintf(out, n, "%.1f%s", v, units[ui - 1]);
}

typedef struct StrBuf { char *s; size_t n, cap; } StrBuf;
static void sb_putn(StrBuf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 64;
        while (b->n + n + 1 > nc) nc *= 2;
        char *p = (char *)realloc(b->s, nc);
        if (!p) wu_die();
        b->s = p;
        b->cap = nc;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}

static FILE *w2_open_write(const char *path, int append) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return NULL;
    FILE *f = _wfopen(w, append ? L"ab" : L"wb");
    free(w);
    return f;
#else
    return fopen(path, append ? "ab" : "wb");
#endif
}

/* --------------------------------------------------------- the -name glob --- */

/* one * ? [class] \esc against s; 1 match, 0 not, -1 malformed. The class grammar is the
 * grep subset's: ranges, !/^ negation, a leading ] is a literal member. */
static int fnm_run(const char *pat, const char *s, int depth) {
    if (depth > 128) return 0; /* pathological input ends, like the regex backtracker */
    while (*pat) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (!*pat) return 1;
            for (const char *t = s; ; t++) {
                if (fnm_run(pat, t, depth + 1) == 1) return 1;
                if (!*t) break;
            }
            return 0;
        }
        if (!*s) return 0;
        if (*pat == '?') { pat++; s++; continue; }
        if (*pat == '[') {
            const char *p = pat + 1;
            int neg = 0, hit = 0, first = 1, closed = 0;
            if (*p == '!' || *p == '^') { neg = 1; p++; }
            for (; *p; first = 0) {
                if (*p == ']' && !first) { closed = 1; p++; break; }
                int lo;
                if (*p == '\\' && p[1]) { p++; lo = (unsigned char)*p++; }
                else lo = (unsigned char)*p++;
                if (*p == '-' && p[1] && p[1] != ']') {
                    p++;
                    int hi;
                    if (*p == '\\' && p[1]) { p++; hi = (unsigned char)*p++; }
                    else hi = (unsigned char)*p++;
                    if (lo <= (unsigned char)*s && (unsigned char)*s <= hi) hit = 1;
                } else if (lo == (unsigned char)*s) hit = 1;
            }
            if (!closed) return -1;
            if (neg ? hit : !hit) return 0;
            pat = p;
            s++;
            continue;
        }
        if (*pat == '\\' && pat[1]) {
            if (*s != pat[1]) return 0;
            pat += 2;
            s++;
            continue;
        }
        if (*pat != *s) return 0;
        pat++;
        s++;
    }
    return *s == 0;
}

int wu_fnmatch(const char *pat, const char *s) {
    if (!pat || !s) return -1;
    return fnm_run(pat, s, 0);
}

/* ------------------------------------------------- shared line collection --- */

typedef struct LineBuf { char **v; int n, cap; } LineBuf;

static void lb_init(LineBuf *b) { b->v = NULL; b->n = b->cap = 0; }

static void lb_push(LineBuf *b, char *line) {
    if (b->n == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 32;
        char **nv = (char **)realloc(b->v, (size_t)b->cap * sizeof(char *));
        if (!nv) wu_die();
        b->v = nv;
    }
    b->v[b->n++] = line;
}

static void lb_free(LineBuf *b) {
    for (int i = 0; i < b->n; i++) free(b->v[i]);
    free(b->v);
}

/* reads every stream (argv[1..] are the files, argv[0] the applet name) into lines without
 * their '\n'; no operands means stdin, like GNU. final_nl (may be NULL) reports whether the
 * last line read ended with a newline — sed needs it to keep a missing trailing newline
 * through -i and through its stdout, like GNU. */
static int read_streams(int argc, char **argv, const char *prog, LineBuf *b, int *final_nl) {
    int rc = 0;
    if (final_nl) *final_nl = 1;
    if (argc < 2) {
        char *raw = NULL;
        size_t cap = 0;
        while (wu_read_line(stdin, &raw, &cap)) {
            size_t n = strlen(raw);
            if (n && raw[n - 1] == '\n') raw[n - 1] = 0;
            else if (final_nl) *final_nl = 0;
            lb_push(b, raw);
            raw = NULL;
            cap = 0;
        }
        free(raw);
        return 0;
    }
    for (int k = 1; k < argc; k++) {
        FILE *f = wu_open_read(argv[k]);
        if (!f) { wu_print_open_error(prog, argv[k]); rc = 1; continue; }
        char *raw = NULL;
        size_t cap = 0;
        while (wu_read_line(f, &raw, &cap)) {
            size_t n = strlen(raw);
            if (n && raw[n - 1] == '\n') raw[n - 1] = 0;
            else if (final_nl) *final_nl = 0;
            lb_push(b, raw);
            raw = NULL;
            cap = 0;
        }
        free(raw);
        wu_close_read(f);
    }
    return rc;
}

/* ------------------------------------------------------- basename dirname --- */

int wu_basename(int argc, char **argv) {
    if (argc < 2 || argc > 3) { fputs("basename: usage: basename NAME [SUFFIX]\n", stderr); return 2; }
    char *p = w2_strdup(argv[1]);
    size_t n = strlen(p);
    while (n > 1 && w2_is_sep(p[n - 1])) p[--n] = 0; /* trailing separators */
    char *b = p;
    for (size_t k = 0; k < n; k++)
        if (w2_is_sep(p[k])) b = p + k + 1;
    if (!*b) b = p; /* an all-separator operand ("/") keeps its root name, like GNU */
    if (argc == 3) {
        /* the suffix is dropped only when something remains, like GNU */
        size_t bl = strlen(b), sl = strlen(argv[2]);
        if (sl > 0 && sl < bl && strcmp(b + bl - sl, argv[2]) == 0) b[bl - sl] = 0;
    }
    puts(b);
    free(p);
    return 0;
}

int wu_dirname(int argc, char **argv) {
    if (argc != 2) { fputs("dirname: usage: dirname NAME\n", stderr); return 2; }
    char *p = w2_strdup(argv[1]);
    size_t n = strlen(p);
    while (n > 1 && w2_is_sep(p[n - 1])) p[--n] = 0;
    size_t cut = 0;
    int found = 0;
    for (size_t k = 0; k < n; k++)
        if (w2_is_sep(p[k])) { cut = k; found = 1; }
    if (!found) { puts("."); free(p); return 0; } /* a bare name lives in "." */
    char rootc = p[cut];
    p[cut] = 0;
    n = cut;
    while (n > 1 && w2_is_sep(p[n - 1])) p[--n] = 0;
    if (n == 0) { p[0] = rootc; p[1] = 0; } /* "/usr" -> "/": the root is the parent */
    puts(p);
    free(p);
    return 0;
}

/* ------------------------------------------------------- true false yes --- */

int wu_true(int argc, char **argv) { (void)argc; (void)argv; return 0; }

int wu_false(int argc, char **argv) { (void)argc; (void)argv; return 1; }

int wu_yes(int argc, char **argv) {
    char *word = (char *)"y";
    int own = 0; /* the joined copy is ours to free; the "y" literal is not */
    if (argc > 1) {
        size_t need = 0;
        for (int k = 1; k < argc; k++) need += strlen(argv[k]) + 1;
        char *j = (char *)malloc(need);
        if (!j) wu_die();
        size_t off = 0;
        for (int k = 1; k < argc; k++) {
            if (off) j[off++] = ' ';
            size_t l = strlen(argv[k]);
            memcpy(j + off, argv[k], l);
            off += l;
        }
        j[off] = 0;
        word = j;
        own = 1;
    }
    /* stop honestly when the reader leaves (the write fails), never spin forever */
    for (;;) {
        if (fputs(word, stdout) == EOF || fputc('\n', stdout) == EOF) break;
        if (fflush(stdout) != 0) break;
    }
    if (own) free(word);
    return 0;
}

/* ------------------------------------------------------------------ sleep --- */

int wu_sleep(int argc, char **argv) {
    if (argc < 2) { fputs("sleep: needs a number of seconds\n", stderr); return 2; }
    double total = 0;
    for (int k = 1; k < argc; k++) {
        char *end = NULL;
        double v = strtod(argv[k], &end);
        if (end == argv[k] || *end || v < 0) {
            fprintf(stderr, "sleep: %s: not a number of seconds\n", argv[k]);
            return 1;
        }
        total += v;
    }
    if (total <= 0) return 0;
#ifdef _WIN32
    DWORD ms = (DWORD)(total * 1000.0 + 0.5);
    if (ms < 1) ms = 1;
    Sleep(ms);
#else
    time_t secs = (time_t)total;
    long nsn = (long)((total - (double)secs) * 1e9 + 0.5);
    if (nsn >= 1000000000L) { nsn -= 1000000000L; secs += 1; }
    struct timespec req, rem;
    req.tv_sec = secs;
    req.tv_nsec = nsn;
    while (nanosleep(&req, &rem) != 0 && errno == EINTR) req = rem;
#endif
    return 0;
}

/* -------------------------------------------------------------------- tee --- */

int wu_tee(int argc, char **argv) {
    int append = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'a') append = 1;
            else { fprintf(stderr, "tee: unknown flag -%c\n", *p); return 2; }
        }
    }
    int nfiles = argc - i;
    FILE **out = nfiles ? (FILE **)calloc((size_t)nfiles, sizeof(FILE *)) : NULL;
    if (nfiles && !out) wu_die();
    int rc = 0;
    for (int k = 0; k < nfiles; k++) {
        out[k] = w2_open_write(argv[i + k], append);
        if (!out[k]) { fprintf(stderr, "tee: %s: cannot open\n", argv[i + k]); rc = 1; }
    }
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, stdin)) > 0) {
        fwrite(buf, 1, n, stdout);
        for (int k = 0; k < nfiles; k++) {
            if (out[k] && fwrite(buf, 1, n, out[k]) != n) {
                fprintf(stderr, "tee: %s: write error\n", argv[i + k]);
                fclose(out[k]);
                out[k] = NULL;
                rc = 1;
            }
        }
    }
    for (int k = 0; k < nfiles; k++)
        if (out[k] && fclose(out[k]) != 0) { fprintf(stderr, "tee: %s: write error\n", argv[i + k]); rc = 1; }
    free(out);
    return rc;
}

/* ------------------------------------------------------------------- date --- */
/* Honest +FORMAT subset: %Y %m %d %H %M %S %T %F and %% (unknown specifiers pass
 * through literally, like strftime does). -u reads UTC. %T and %F are glibc extensions
 * the Windows CRT lacks, so they are expanded here and the usage's promise holds
 * everywhere. */

/* expands %T -> %H:%M:%S and %F -> %Y-%m-%d, leaving %% and everything else alone */
static void date_expand(const char *f, char *out, size_t n) {
    size_t o = 0;
    for (const char *p = f; *p && o + 12 < n;) {
        if (p[0] == '%' && p[1] == '%') { out[o++] = '%'; out[o++] = '%'; p += 2; }
        else if (p[0] == '%' && p[1] == 'T') { memcpy(out + o, "%H:%M:%S", 8); o += 8; p += 2; }
        else if (p[0] == '%' && p[1] == 'F') { memcpy(out + o, "%Y-%m-%d", 8); o += 8; p += 2; }
        else out[o++] = *p++;
    }
    out[o] = 0;
}

int wu_date(int argc, char **argv) {
    int utc = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'u') utc = 1;
            else { fprintf(stderr, "date: unknown flag -%c\n", *p); return 2; }
        }
    }
    time_t now = time(NULL);
    struct tm *tm = utc ? gmtime(&now) : localtime(&now);
    if (!tm) { fputs("date: cannot read the clock\n", stderr); return 1; }
    char fmt[1024], buf[256];
    if (i < argc) {
        const char *f = argv[i];
        if (*f != '+') {
            fprintf(stderr, "date: %s: bad operand (a +FORMAT or -u are the options)\n", f);
            return 1;
        }
        date_expand(f + 1, fmt, sizeof fmt);
    } else {
        strftime(fmt, sizeof fmt, "%a %b %d %H:%M:%S %Z %Y", tm); /* C89 specifiers only */
        puts(fmt);
        return 0;
    }
    strftime(buf, sizeof buf, fmt, tm);
    puts(buf);
    return 0;
}

/* -------------------------------------------------------------------- df --- */

static int df_query(const char *name, const char *path, int human) {
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return -1;
    ULARGE_INTEGER availq, totalq, freeq;
    int ok = GetDiskFreeSpaceExW(w, &availq, &totalq, &freeq) != 0;
    free(w);
    if (!ok) return -1;
    long long total = (long long)totalq.QuadPart;
    long long avail = (long long)availq.QuadPart;
#else
    struct statvfs st;
    if (statvfs(path, &st)) return -1;
    long long total = (long long)st.f_blocks * (long long)st.f_frsize;
    long long avail = (long long)st.f_bavail * (long long)st.f_frsize;
#endif
    long long used = total - avail;
    long long denom = used + avail;
    int pct = denom > 0 ? (int)(used * 100 / denom) : 0;
    char ts[24], us[24], as[24];
    if (human) {
        w2_human(total, ts, sizeof ts);
        w2_human(used, us, sizeof us);
        w2_human(avail, as, sizeof as);
    } else {
        snprintf(ts, sizeof ts, "%lld", total);
        snprintf(us, sizeof us, "%lld", used);
        snprintf(as, sizeof as, "%lld", avail);
    }
    printf("%-12s %12s %12s %12s %4d%% %s\n", name, ts, us, as, pct, path);
    return 0;
}

int wu_df(int argc, char **argv) {
    int human = 0, i = 1, rc = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'h') human = 1;
            else { fprintf(stderr, "df: unknown flag -%c\n", *p); return 2; }
        }
    }
    printf("%-12s %12s %12s %12s %5s %s\n", "filesystem", "total", "used", "avail", "use%", "on");
    if (i < argc) {
        for (int k = i; k < argc; k++)
            if (df_query(argv[k], argv[k], human)) {
                fprintf(stderr, "df: %s: cannot read the filesystem\n", argv[k]);
                rc = 1;
            }
        return rc;
    }
#ifdef _WIN32
    DWORD mask = GetLogicalDrives(); /* no operands: every drive, like GNU's mount table */
    for (int letter = 0; letter < 26; letter++) {
        if (!(mask & (1u << letter))) continue;
        char root[4] = { (char)('A' + letter), ':', '\\', 0 };
        if (df_query(root, root, human)) continue; /* an empty drive is skipped quietly */
    }
#else
    if (df_query(".", ".", human)) { fputs("df: cannot read the filesystem\n", stderr); rc = 1; }
#endif
    return rc;
}

/* -------------------------------------------------------------------- du --- */

static void du_print(const char *path, long long bytes, int human) {
    char hs[24];
    if (human) w2_human(bytes, hs, sizeof hs);
    else snprintf(hs, sizeof hs, "%lld", bytes);
    printf("%s\t%s\n", hs, path);
}

/* byte totals of a directory tree (files only, honest: not allocated blocks); the subdir
 * lines print on the way out, children first, then the directory itself */
static long long du_walk(const char *path, int summarize, int human, int *rc) {
    WuEnt root;
    if (wu_stat_ent(path, path, &root)) {
        fprintf(stderr, "du: %s: cannot read\n", path);
        *rc = 1;
        return 0;
    }
    if (!root.isdir) {
        if (!summarize) du_print(path, root.size, human);
        return root.size;
    }
    long long total = 0;
    int count = 0;
    WuEnt *e = wu_list_dir(path, &count);
    if (!e) {
        fprintf(stderr, "du: %s: cannot read\n", path);
        *rc = 1;
        return 0;
    }
    for (int k = 0; k < count; k++) {
        char *full = wu_path_join(path, e[k].name);
        if (e[k].isdir) total += du_walk(full, summarize, human, rc);
        else total += e[k].size;
        free(full);
    }
    wu_free_ents(e, count);
    if (!summarize) du_print(path, total, human);
    return total;
}

int wu_du(int argc, char **argv) {
    int summarize = 0, human = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 's') summarize = 1;
            else if (*p == 'h') human = 1;
            else { fprintf(stderr, "du: unknown flag -%c\n", *p); return 2; }
        }
    }
    char *dotbuf[2] = { (char *)".", NULL };
    char **ops = argv + i;
    int nops = argc - i;
    if (nops == 0) { ops = dotbuf; nops = 1; }
    int rc = 0;
    for (int k = 0; k < nops; k++) {
        long long t = du_walk(ops[k], summarize, human, &rc);
        if (summarize) du_print(ops[k], t, human);
    }
    return rc;
}

/* --------------------------------------------------------------------- ln --- */

#ifdef _WIN32
/* ln -s' fallback for stock Windows: a real symlink needs a privilege there, a directory
 * junction needs none, and readlink (wave 4) decodes both — so when CreateSymbolicLinkW
 * fails and the target is an existing directory, ln -s makes a junction instead. The
 * buffer follows the documented REPARSE_DATA_BUFFER mount-point layout byte for byte
 * ( SubstituteName = "\\??\\" + absolute target, its length INCLUDES the terminating
 * NUL; PrintName = the bare target, same NUL rule ), written as raw bytes like wave 4's
 * decoder so the struct packing cannot bite. Returns 1 when the junction exists. */
static int w2_junction_fallback(const char *target, const char *linkname) {
    if (!wu_is_dir(target)) return 0;
    if (wu_mkdir_one(linkname)) return 0;
    wchar_t wcwd[1024];
    DWORD ncwd = GetCurrentDirectoryW(1024, wcwd);
    char *cwd8 = ncwd && ncwd < 1024 ? wish_utf8(wcwd) : NULL;
    char abs[2048];
    wchar_t *wabs = NULL, *wlink = NULL;
    unsigned char *buf = NULL;
    HANDLE h = INVALID_HANDLE_VALUE;
    int ok = 0;
    if (cwd8 && wu_path_normalize(target, cwd8, 1, abs, sizeof abs) == 0) wabs = wish_utf16(abs);
    if (wabs) wlink = wish_utf16(linkname);
    if (wlink) {
        h = CreateFileW(wlink, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            /* SubstituteName: "\\??\" + target + NUL; PrintName: target + NUL. The length
             * fields count BYTES including the NULs — the mount-point quirk that mklink
             * and every junction reader rely on. */
            size_t wl = wcslen(wabs);
            unsigned subst_b = (unsigned)((wl + 4 + 1) * 2); /* \??\ + target + NUL */
            unsigned print_b = (unsigned)((wl + 1) * 2);
            buf = (unsigned char *)calloc(1, 16 * 1024);
            if (buf) {
                ULONG tag = IO_REPARSE_TAG_MOUNT_POINT;
                USHORT datalen = (USHORT)(8 + subst_b + print_b); /* 4 USHORT fields + strings */
                USHORT off = 0;
                memcpy(buf, &tag, 4);
                memcpy(buf + 4, &datalen, 2);            /* ReparseDataLength */
                /* Reserved (buf+6) stays zero */
                memcpy(buf + 8, &off, 2);                /* SubstituteNameOffset = 0 */
                memcpy(buf + 10, &subst_b, 2);           /* SubstituteNameLength */
                memcpy(buf + 12, &subst_b, 2);           /* PrintNameOffset follows it */
                memcpy(buf + 14, &print_b, 2);           /* PrintNameLength */
                WCHAR sub[2200];
                _snwprintf(sub, 2200, L"\\??\\%ls", wabs);
                memcpy(buf + 16, sub, subst_b);
                memcpy(buf + 16 + subst_b, wabs, print_b); /* print name is the bare target + NUL */
                DWORD got = 0;
                ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf, 8 + datalen,
                                     NULL, 0, &got, NULL) != 0;
            }
            CloseHandle(h);
        }
    }
    free(cwd8);
    free(wabs);
    free(wlink);
    free(buf);
    if (!ok) wu_rmdir_one(linkname); /* drop the empty dir so the caller reports honestly */
    return ok ? 1 : 0;
}
#endif

int wu_ln(int argc, char **argv) {
    int sym = 0, force = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 's') sym = 1;
            else if (*p == 'f') force = 1;
            else { fprintf(stderr, "ln: unknown flag -%c\n", *p); return 2; }
        }
    }
    if (i >= argc || argc - i > 2) { fputs("ln: usage: ln [-sf] target [linkname]\n", stderr); return 2; }
    const char *target = argv[i];
    char *linkname;
    if (argc - i == 2) {
        linkname = w2_strdup(argv[i + 1]);
    } else {
        const char *b = target; /* no linkname: the target's basename in the current dir */
        for (const char *q = target; *q; q++)
            if (w2_is_sep(*q)) b = q + 1;
        linkname = w2_strdup(b);
    }
    if (!*linkname) { fputs("ln: empty link name\n", stderr); free(linkname); return 1; }
    if (force && wu_exists(linkname)) wu_unlink_one(linkname);
    if (wu_exists(linkname)) { fprintf(stderr, "ln: %s: exists\n", linkname); free(linkname); return 1; }
    int ok;
#ifdef _WIN32
    wchar_t *wt = wish_utf16(target), *wl = wish_utf16(linkname);
    if (!wt || !wl) { free(wt); free(wl); free(linkname); return 1; }
    if (sym) {
        /* CreateSymbolicLinkW(link, target, flags): the unprivileged-create flag only
         * exists on newer Windows, so try it and retry without; when both fail and the
         * target is a directory, a junction stands in for the symlink (stock Windows
         * needs no privilege for one) */
        ok = CreateSymbolicLinkW(wl, wt, 0x2) != 0 || CreateSymbolicLinkW(wl, wt, 0) != 0;
        if (!ok) ok = w2_junction_fallback(target, linkname);
    } else {
        ok = CreateHardLinkW(wl, wt, NULL) != 0;
    }
    free(wt);
    free(wl);
#else
    ok = sym ? symlink(target, linkname) == 0 : link(target, linkname) == 0;
#endif
    if (!ok) {
        fprintf(stderr, "ln: %s: cannot create the link%s\n", linkname,
                sym ? " (symlinks need privileges on Windows; a junction works only for directories)" : "");
        free(linkname);
        return 1;
    }
    free(linkname);
    return 0;
}

/* ------------------------------------------------------------------ rmdir --- */

int wu_rmdir(int argc, char **argv) {
    int parents = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'p') parents = 1;
            else { fprintf(stderr, "rmdir: unknown flag -%c\n", *p); return 2; }
        }
    }
    if (i >= argc) { fputs("rmdir: no operands\n", stderr); return 2; }
    int rc = 0;
    for (int k = i; k < argc; k++) {
        char *p = w2_strdup(argv[k]);
        size_t n = strlen(p);
        while (n > 1 && w2_is_sep(p[n - 1])) p[--n] = 0;
        if (wu_rmdir_one(p)) {
            fprintf(stderr, "rmdir: %s: %s\n", p, wu_is_dir(p) ? "directory not empty" : "cannot remove");
            rc = 1;
        } else if (parents) {
            /* strip one component at a time and rmdir each ancestor, stopping quietly at
             * the first failure, like GNU */
            for (;;) {
                size_t cut = 0;
                int found = 0;
                for (size_t q = strlen(p); q > 0; q--)
                    if (w2_is_sep(p[q - 1])) { cut = q - 1; found = 1; break; }
                if (!found || cut == 0) break;
                p[cut] = 0;
                n = cut;
                while (n > 1 && w2_is_sep(p[n - 1])) p[--n] = 0;
                if (n == 0) break;
                if (wu_rmdir_one(p)) break;
            }
        }
        free(p);
    }
    return rc;
}

/* --------------------------------------------------------- wave-3 helpers --- */

/* sort -h's human numbers: optional sign, decimal number, one size letter K M G T P E
 * (any case, 1024-based like GNU); trailing garbage is unparseable */
int wu_parse_hnum(const char *s, double *out) {
    char *end = NULL;
    double v = strtod(s, &end);
    if (end == s) return 0;
    int mult = 0;
    if (*end) {
        static const char su[] = "KMGTPE";
        const char *q = strchr(su, toupper((unsigned char)*end));
        if (!q || end[1]) return 0;
        mult = (int)(q - su) + 1;
        end++;
    }
    if (*end) return 0;
    for (; mult > 0; mult--) v *= 1024.0;
    *out = v;
    return 1;
}

/* uniq's -f/-s skip: N blank-separated fields (leading blanks first), then N more chars */
const char *wu_uniq_skip(const char *s, long fields, long chars) {
    while (fields-- > 0) {
        while (*s == ' ' || *s == '\t') s++;
        while (*s && *s != ' ' && *s != '\t') s++;
    }
    while (chars-- > 0 && *s) s++;
    return s;
}

/* ------------------------------------------------------------------- sort --- */

static int g_sort_r, g_sort_n, g_sort_f, g_sort_h, g_sort_k, g_sort_t;
static char g_sort_tc; /* the -t separator when g_sort_t */

/* -k N sorts from field N (1-based) to the end of the line. With -t C the fields split on
 * single occurrences of C (probed on GNU 9.7: -k2 starts after the FIRST separator and
 * runs to the end of the line — "a:b:c" -k2 is "b:c"; a leading separator starts field 2
 * but leaves -k1 sorting as the whole line, GNU's whole-line key optimisation; a line with
 * fewer fields sorts with an empty key). Without -t fields are blank-separated like GNU's
 * default. Exported pure for the unit harness; sort_key feeds it the parsed globals. */
const char *wu_sort_key_ex(const char *s, long k, int has_sep, char sep) {
    if (k < 2) return s;
    const char *p = s;
    if (has_sep) {
        int field = 1;
        while (field < k && *p) {
            if (*p == sep) field++;
            p++;
        }
        return p;
    }
    int field = 1;
    while (*p == ' ' || *p == '\t') p++;
    while (field < k && *p) {
        while (*p && *p != ' ' && *p != '\t') p++;
        while (*p == ' ' || *p == '\t') p++;
        field++;
    }
    return p;
}

static const char *sort_key(const char *s) {
    return wu_sort_key_ex(s, g_sort_k, g_sort_t, g_sort_tc);
}

static int sort_cmp(const void *pa, const void *pb) {
    const char *a = *(const char *const *)pa, *b = *(const char *const *)pb;
    const char *ka = sort_key(a), *kb = sort_key(b);
    int c;
    if (g_sort_n) {
        double na = strtod(ka, NULL), nb = strtod(kb, NULL);
        c = na < nb ? -1 : na > nb ? 1 : 0;
    } else if (g_sort_h) {
        double ha, hb;
        int oka = wu_parse_hnum(ka, &ha), okb = wu_parse_hnum(kb, &hb);
        if (oka && okb) c = ha < hb ? -1 : ha > hb ? 1 : 0;
        else c = strcmp(a, b); /* GNU's last-resort compare for unparseable keys */
    } else {
        c = g_sort_f ? w2_foldcmp(ka, kb) : strcmp(ka, kb);
    }
    if (c == 0) c = strcmp(a, b); /* a deterministic total order behind equal keys */
    return g_sort_r ? -c : c;
}

static int sort_key_equal(const char *a, const char *b) { /* for -u, never reversed */
    const char *ka = sort_key(a), *kb = sort_key(b);
    if (g_sort_n) return strtod(ka, NULL) == strtod(kb, NULL);
    if (g_sort_h) {
        double ha, hb;
        if (wu_parse_hnum(ka, &ha) && wu_parse_hnum(kb, &hb)) return ha == hb;
        return strcmp(a, b) == 0;
    }
    return (g_sort_f ? w2_foldcmp(ka, kb) : strcmp(ka, kb)) == 0;
}

int wu_sort(int argc, char **argv) {
    g_sort_r = g_sort_n = g_sort_f = g_sort_h = g_sort_t = 0;
    g_sort_k = 1;
    int uniq = 0;
    int *ops = (int *)malloc((size_t)(argc > 1 ? argc : 2) * sizeof(int));
    if (!ops) wu_die();
    int nops = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) { i++; break; } /* GNU: everything after is an operand */
        if (a[0] != '-' || !a[1]) { ops[nops++] = i; continue; }
        if (strcmp(a, "-k") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0] || argv[i + 1][0] == '-') {
                fputs("sort: -k needs a field number\n", stderr);
                free(ops);
                return 2;
            }
            g_sort_k = atoi(argv[++i]);
            if (g_sort_k < 1) { fputs("sort: -k needs a field number of 1 or more\n", stderr); free(ops); return 2; }
            continue;
        }
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'r') g_sort_r = 1;
            else if (*p == 'n') g_sort_n = 1;
            else if (*p == 'u') uniq = 1; /* the dedup happens after the sort */
            else if (*p == 'f') g_sort_f = 1;
            else if (*p == 'h') g_sort_h = 1;
            else if (*p == 'k') { /* the -kN inline form rides the same flag loop */
                g_sort_k = atoi(p + 1);
                if (g_sort_k < 1) { fputs("sort: -k needs a field number of 1 or more\n", stderr); free(ops); return 2; }
                break; /* the rest of this argument is the field number */
            }
            else if (*p == 't') { /* -t C: the rest of this argument is the separator, or the next one */
                const char *v = p + 1;
                if (!*v) {
                    if (i + 1 >= argc) { fputs("sort: empty tab\n", stderr); free(ops); return 2; }
                    v = argv[++i];
                }
                if (!*v) { fputs("sort: empty tab\n", stderr); free(ops); return 2; }
                if (v[1]) { fprintf(stderr, "sort: multi-character tab '%s'\n", v); free(ops); return 2; }
                g_sort_t = 1;
                g_sort_tc = v[0];
                break;
            }
            else { fprintf(stderr, "sort: unknown flag -%c\n", *p); free(ops); return 2; }
        }
    }
    for (; i < argc; i++) ops[nops++] = i; /* after "--": everything is an operand */
    if (g_sort_n && g_sort_h) {
        fputs("sort: -h and -n cannot be combined\n", stderr);
        free(ops);
        return 2;
    }
    LineBuf b;
    lb_init(&b);
    char **fargv = (char **)malloc((size_t)(nops + 1) * sizeof(char *));
    if (!fargv) wu_die();
    fargv[0] = (char *)"sort";
    for (int j = 0; j < nops; j++) fargv[j + 1] = argv[ops[j]];
    free(ops);
    int rc = read_streams(nops + 1, fargv, "sort", &b, NULL);
    free(fargv);
    if (rc) { /* GNU sort aborts on the first unreadable input: no output, exit 2 */
        lb_free(&b);
        return 2;
    }
    if (b.n > 1) qsort(b.v, (size_t)b.n, sizeof(char *), sort_cmp);
    for (int k = 0; k < b.n; k++) {
        if (uniq && k > 0 && sort_key_equal(b.v[k - 1], b.v[k])) continue;
        puts(b.v[k]);
    }
    lb_free(&b);
    return rc;
}

/* ------------------------------------------------------------------- uniq --- */

/* the uniq key comparison with -f/-s/-w applied: skip fields and chars first, then compare
 * at most w characters (w == 0 means the whole rest). GNU's -w window: "ab" and "abc" with
 * -w2 are equal, because only the first two characters are compared. */
static int uniq_equal(const char *a, const char *b, long sf, long sc, long w, int icase) {
    a = wu_uniq_skip(a, sf, sc);
    b = wu_uniq_skip(b, sf, sc);
    if (w > 0) {
        for (long k = 0; k < w; k++) {
            unsigned char ca = (unsigned char)a[k], cb = (unsigned char)b[k];
            if (!ca && !cb) return 1;
            if (icase ? tolower(ca) != tolower(cb) : ca != cb) return 0;
            if (!ca) return 1; /* both ended inside the window */
        }
        return 1;
    }
    return icase ? w2_foldcmp(a, b) == 0 : strcmp(a, b) == 0;
}

int wu_uniq(int argc, char **argv) {
    int count = 0, duponly = 0, uniqonly = 0, icase = 0, i = 1;
    long skipf = 0, skipc = 0, cmpw = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'c') count = 1;
            else if (*p == 'd') duponly = 1;
            else if (*p == 'u') uniqonly = 1;
            else if (*p == 'i') icase = 1;
            else if (*p == 'f' || *p == 's' || *p == 'w') { /* the value rides inline or next */
                char k = *p;
                const char *v = p + 1;
                if (!*v) {
                    if (i + 1 >= argc) { fprintf(stderr, "uniq: -%c needs a number\n", k); return 2; }
                    v = argv[++i];
                }
                char *end = NULL;
                long n = strtol(v, &end, 10);
                if (end == v || *end || n < 0) { fprintf(stderr, "uniq: -%c needs a number\n", k); return 2; }
                if (k == 'f') skipf = n;
                else if (k == 's') skipc = n;
                else cmpw = n;
                break; /* the rest of this argument was the value */
            }
            else { fprintf(stderr, "uniq: unknown flag -%c\n", *p); return 2; }
        }
    }
    LineBuf b;
    lb_init(&b);
    int rc = read_streams(argc - i + 1, argv + i - 1, "uniq", &b, NULL);
    int k = 0;
    while (k < b.n) {
        int j = k + 1;
        while (j < b.n && uniq_equal(b.v[k], b.v[j], skipf, skipc, cmpw, icase)) j++;
        long run = j - k;
        if ((duponly && run < 2) || (uniqonly && run > 1)) { k = j; continue; }
        if (count) printf("%7ld %s\n", run, b.v[k]);
        else puts(b.v[k]);
        k = j;
    }
    lb_free(&b);
    return rc;
}

/* -------------------------------------------------------------------- sed --- */
/* Commands: s/RE/repl/[g][i] (any delimiter; & is the whole match; \n \t \\ \& escapes),
 * d (delete), p (print), q (quit). Addresses: none, N, $, /RE/, and ranges N,M, /re/,N,
 * /re/,$ and /re/,/re2/ — one address per command plus one optional second endpoint,
 * ANDed in script order like GNU's simple cases; a trailing ! negates the address (the
 * range still tracks open/close, only the answer flips). The pattern subset is grep's BRE
 * half since round 34 WITH \( ) capture groups; replacement \1..\9 (and \0 = the whole
 * match) resolve from the recovered capture spans; pattern-side backrefs (\1 INSIDE the
 * regex) stay out of the engine, printed in wutils' usage.
 * -i[SUFFIX] rewrites each operand in place through a temp file in the same directory and
 * a rename (probed on GNU sed: line numbers restart per file, the last -i wins, a missing
 * operand is exit 2, no operands at all is exit 4 with "no input files", "-" is not stdin
 * under -i, a missing trailing newline survives, permissions are kept). -c is not GNU's:
 * wutils never had one, so none is invented. */

enum { SA_NONE, SA_LINE, SA_LAST, SA_RE };
typedef struct SedAddr {
    int kind;
    long line;
    char *re;
    int has2;
    int kind2;
    long line2;
    char *re2;
} SedAddr;

enum { SC_S, SC_D, SC_P, SC_Q };
typedef struct SedCmd {
    SedAddr addr;
    int op;
    char *re;    /* SC_S */
    char *repl;  /* SC_S */
    int sglobal; /* SC_S: g */
    int sicase;  /* SC_S: i */
    int ere;     /* the -E/-r flavor, invocation-wide (round 32: groups) */
    int closepos; /* SC_S: 1-based offset of the closing delimiter in the script (GNU's
                   * "char N" in the invalid-reference error) */
    int active;  /* range state while running */
    int negate;  /* the address carries ! — the predicate result flips, the range still tracks */
} SedCmd;

/* reads one address (and optionally a second after a comma) before a command */
static int sed_parse_addr(const char **pp, SedAddr *addr) {
    const char *p = *pp;
    memset(addr, 0, sizeof *addr);
    addr->kind = SA_NONE;
    addr->kind2 = SA_NONE;
    if (*p >= '0' && *p <= '9') {
        addr->kind = SA_LINE;
        addr->line = strtol(p, (char **)&p, 10);
    } else if (*p == '$') {
        addr->kind = SA_LAST;
        p++;
    } else if (*p == '/') {
        p++;
        const char *start = p;
        while (*p && *p != '/') {
            if (*p == '\\' && p[1]) p++;
            p++;
        }
        if (!*p) return -1;
        addr->kind = SA_RE;
        addr->re = w2_strdup_n(start, (size_t)(p - start));
        p++;
    }
    if (*p == ',') {
        p++;
        addr->has2 = 1;
        if (*p >= '0' && *p <= '9') {
            addr->kind2 = SA_LINE;
            addr->line2 = strtol(p, (char **)&p, 10);
        } else if (*p == '$') {
            addr->kind2 = SA_LAST;
            p++;
        } else if (*p == '/') {
            p++;
            const char *start = p;
            while (*p && *p != '/') {
                if (*p == '\\' && p[1]) p++;
                p++;
            }
            if (!*p) return -1;
            addr->kind2 = SA_RE;
            addr->re2 = w2_strdup_n(start, (size_t)(p - start));
            p++;
        } else {
            return -1;
        }
    }
    *pp = p;
    return 0;
}

static int sed_parse_script(const char *script, SedCmd **out, int *ncmds, int ere) {
    int cap = 16, n = 0;
    SedCmd *cmds = (SedCmd *)calloc((size_t)cap, sizeof(SedCmd));
    if (!cmds) wu_die();
    const char *p = script;
    for (;;) {
        while (*p == ';' || *p == '\n') p++;
        if (!*p) break;
        if (n == cap) {
            cap *= 2;
            SedCmd *nc = (SedCmd *)realloc(cmds, (size_t)cap * sizeof(SedCmd));
            if (!nc) wu_die();
            cmds = nc;
        }
        SedCmd *c = &cmds[n];
        memset(c, 0, sizeof *c);
        if (sed_parse_addr(&p, &c->addr)) { fputs("sed: bad address\n", stderr); return -1; }
        if (*p == '!') { c->negate = 1; p++; }
        char op = *p++;
        if (op == 's') {
            if (!*p) { fputs("sed: s needs a delimiter\n", stderr); return -1; }
            char delim = *p++;
            const char *start = p;
            while (*p && *p != delim) { /* an escaped delimiter stays in the text */
                if (*p == '\\' && p[1]) p++;
                p++;
            }
            if (!*p) { fputs("sed: unterminated s command\n", stderr); return -1; }
            c->re = w2_strdup_n(start, (size_t)(p - start));
            p++;
            start = p;
            while (*p && *p != delim) {
                if (*p == '\\' && p[1]) p++;
                p++;
            }
            if (!*p) { fputs("sed: unterminated s command\n", stderr); return -1; }
            c->repl = w2_strdup_n(start, (size_t)(p - start));
            p++;
            c->closepos = (int)(p - script); /* 1-based: GNU's "char N" anchors here */
            while (*p == 'g' || *p == 'i') {
                if (*p == 'g') c->sglobal = 1;
                else c->sicase = 1;
                p++;
            }
            c->op = SC_S;
        } else if (op == 'd' || op == 'p' || op == 'q') {
            c->op = op == 'd' ? SC_D : op == 'p' ? SC_P : SC_Q;
        } else {
            fprintf(stderr, "sed: unknown command '%c'\n", op);
            return -1;
        }
        n++;
    }
    /* every regex is validated once, up front — never silently mis-matched */
    for (int k = 0; k < n; k++) {
        SedCmd *c = &cmds[k];
        c->ere = ere;
        if (c->addr.kind == SA_RE && wu_rx_match_ex(c->addr.re, "", 0, ere) < 0) {
            fputs("sed: bad pattern in address\n", stderr);
            return -1;
        }
        if (c->addr.has2 && c->addr.kind2 == SA_RE && wu_rx_match_ex(c->addr.re2, "", 0, ere) < 0) {
            fputs("sed: bad pattern in address\n", stderr);
            return -1;
        }
        if (c->op == SC_S) {
            if (wu_rx_match_ex(c->re, "", c->sicase, ere) < 0) {
                fputs("sed: bad pattern in s command\n", stderr);
                return -1;
            }
            /* GNU validates \N replacement refs up front and refuses the whole run
             * (probed: "sed: -e expression #1, char 7: invalid reference \1 on `s'
             * command's RHS", rc 1, nothing read); N is the closing delimiter's own
             * 1-based offset in the script, char-for-char on the probes */
            int ng = wu_rx_count_groups(c->re, ere);
            if (ng >= 0) {
                for (const char *q = c->repl; *q; q++) {
                    if (*q != '\\' || !q[1]) continue;
                    q++;
                    if (*q >= '1' && *q <= '9' && *q - '0' > ng) {
                        fprintf(stderr,
                                "sed: -e expression #1, char %d: invalid reference \\%c on `s' command's RHS\n",
                                c->closepos, *q);
                        return -1;
                    }
                }
            }
        }
    }
    *out = cmds;
    *ncmds = n;
    return 0;
}

static void sed_free_cmds(SedCmd *cmds, int n) {
    for (int k = 0; k < n; k++) {
        free(cmds[k].addr.re);
        free(cmds[k].addr.re2);
        free(cmds[k].re);
        free(cmds[k].repl);
    }
    free(cmds);
}

static int sed_addr_on(SedCmd *c, long idx, long total, const char *line) {
    SedAddr *a = &c->addr;
    if (a->kind == SA_NONE) return 1;
    if (!a->has2) {
        switch (a->kind) {
            case SA_LINE: return idx + 1 == a->line;
            case SA_LAST: return idx + 1 == total;
            default: return wu_rx_match_ex(a->re, line, 0, c->ere) == 1;
        }
    }
    int start_hit;
    switch (a->kind) {
        case SA_LINE: start_hit = idx + 1 == a->line; break;
        case SA_LAST: start_hit = idx + 1 == total; break;
        default: start_hit = wu_rx_match_ex(a->re, line, 0, c->ere) == 1; break;
    }
    int end_hit;
    switch (a->kind2) {
        case SA_LINE: end_hit = idx + 1 == a->line2; break;
        case SA_LAST: end_hit = idx + 1 == total; break;
        default: end_hit = wu_rx_match_ex(a->re2, line, 0, c->ere) == 1; break;
    }
    if (!c->active) {
        if (!start_hit) return 0;
        c->active = 1;
        if (end_hit) c->active = 0; /* a one-line range: open and closed on the same line */
        return 1;
    }
    if (end_hit) c->active = 0;
    return 1;
}

/* one s command over the whole line; returns the substitution count or -1. The
 * replacement speaks & (the whole match), \0 (also the whole match, GNU) and the
 * round-34 \1..\9 capture refs (BRE \(..\) and -E (..) groups alike; an unset group
 * expands empty, GNU's rule for a group that did not participate). */
static long sed_subst(const char *re, const char *repl, char **line, int icase, int gflag, int ere) {
    const char *s = *line;
    StrBuf b = {NULL, 0, 0};
    long from = 0, count = 0;
    long caps[20];
    for (;;) {
        long ms, me;
        int r = wu_rx_search_caps(re, s, from, icase, ere, &ms, &me, caps);
        if (r < 0) { free(b.s); return -1; }
        if (r == 0) break;
        sb_putn(&b, s + from, (size_t)(ms - from));
        for (const char *q = repl; *q; q++) { /* & is the whole match, \x the escapes */
            if (*q == '&') { sb_putn(&b, s + ms, (size_t)(me - ms)); continue; }
            if (*q == '\\' && q[1]) {
                q++;
                if (*q >= '0' && *q <= '9') { /* \0 and \1..\9: the capture refs */
                    int g = *q - '0';
                    long a = g == 0 ? ms : caps[g * 2];
                    long z = g == 0 ? me : caps[g * 2 + 1];
                    if (a >= 0 && z >= a) sb_putn(&b, s + a, (size_t)(z - a));
                    continue;
                }
                if (*q == 'n') sb_putn(&b, "\n", 1);
                else if (*q == 't') sb_putn(&b, "\t", 1);
                else sb_putn(&b, q, 1); /* \\ -> \, \& -> &, \/ -> /, \c -> c */
                continue;
            }
            sb_putn(&b, q, 1);
        }
        from = me;
        count++;
        if (!gflag) break;
        if (me == ms) { /* an empty match must advance or we loop forever */
            if (!s[me]) break;
            sb_putn(&b, s + me, 1);
            from = me + 1;
        }
    }
    sb_putn(&b, s + from, strlen(s + from));
    free(*line);
    *line = b.s;
    return count;
}

/* runs the parsed script over one LineBuf, writing the result to out; shared by the stdout
 * path and -i's temp files. final_nl==0 means the source's last line had no trailing
 * newline, so the cycle-end print of that line must not add one (GNU probed: sed 'p' on a
 * newline-less "aa" gives "aa\naa" — p's own copy always ends in \n, only the final print
 * honours the missing newline). */
static void sed_process(LineBuf *b, SedCmd *cmds, int ncmds, FILE *out, int quiet,
                        int final_nl, int *rc) {
    for (long idx = 0; idx < b->n; idx++) {
        char *line = b->v[idx]; /* owned here; subst may hand back a new one */
        int deleted = 0, quit = 0;
        for (int k = 0; k < ncmds && !deleted; k++) {
            SedCmd *c = &cmds[k];
            int hit = sed_addr_on(c, idx, b->n, line);
            if (c->negate) hit = !hit; /* the range state advanced inside; only the answer flips */
            if (!hit) continue;
            switch (c->op) {
                case SC_S:
                    if (sed_subst(c->re, c->repl, &line, c->sicase, c->sglobal, c->ere) < 0) {
                        fputs("sed: bad pattern\n", stderr); /* validated upfront; a guard */
                        *rc = 1;
                        deleted = 1;
                    }
                    break;
                case SC_D: deleted = 1; break;
                case SC_P: fputs(line, out); fputc('\n', out); break; /* p always ends in \n */
                case SC_Q: quit = 1; break;
            }
        }
        if (!deleted && !quiet) { /* -n kills the cycle-end print; p already printed */
            int last = idx == b->n - 1;
            fputs(line, out);
            if (!(last && !final_nl)) fputc('\n', out);
        }
        b->v[idx] = line;
        if (quit) break;
    }
}

/* builds a fresh temp path beside path (same directory so the rename stays atomic); the
 * caller frees. NULL when every candidate name is taken. */
static char *sed_temp_name(const char *path) {
    size_t dl = 0;
    for (const char *q = path; *q; q++)
        if (w2_is_sep(*q)) dl = (size_t)(q - path) + 1;
    size_t need = dl + 64;
    char *name = (char *)malloc(need);
    if (!name) wu_die();
    for (int tryn = 0; tryn < 1000; tryn++) {
        snprintf(name, need, "%.*s.sedtmp%d_%d", (int)dl, path,
#ifdef _WIN32
                 (int)_getpid(),
#else
                 (int)getpid(),
#endif
                 tryn);
        if (wu_exists(name)) continue;
        return name;
    }
    free(name);
    return NULL;
}

/* the -i pass: rewrite each operand in place. GNU probed: line numbers restart per file,
 * any unreadable operand is exit 2 (even when others succeed), "-" is not stdin under -i
 * (GNU says can't read it), the backup keeps the ORIGINAL bytes, and the permissions of
 * the original follow the rewrite (POSIX mode bits; Windows has none to carry here). */
static int sed_inplace(const char *const *paths, int npaths, SedCmd *cmds, int ncmds,
                       int quiet, const char *suffix) { /* the -E flavor rides in the cmds */
    int rc = 0;
    for (int p = 0; p < npaths; p++) {
        const char *path = paths[p];
        if (strcmp(path, "-") == 0) { /* GNU cannot read stdin in place */
            fprintf(stderr, "sed: -: cannot open\n");
            rc = 2;
            continue;
        }
        FILE *f = wu_open_read(path);
        if (!f) { wu_print_open_error("sed", path); rc = 2; continue; }
        LineBuf b;
        lb_init(&b);
        int final_nl = 1;
        char *raw = NULL;
        size_t cap = 0;
        while (wu_read_line(f, &raw, &cap)) {
            size_t n = strlen(raw);
            if (n && raw[n - 1] == '\n') raw[n - 1] = 0;
            else final_nl = 0;
            lb_push(&b, raw);
            raw = NULL;
            cap = 0;
        }
        free(raw);
        wu_close_read(f);
#ifndef _WIN32
        struct stat st;
        int have_mode = stat(path, &st) == 0; /* GNU keeps the original's permissions */
#endif
        char *tmp = sed_temp_name(path);
        if (!tmp) { fprintf(stderr, "sed: %s: cannot create the temp file\n", path); rc = 2; lb_free(&b); continue; }
        FILE *out = w2_open_write(tmp, 0);
        if (!out) {
            fprintf(stderr, "sed: %s: cannot write\n", tmp);
            rc = 2;
            wu_unlink_one(tmp);
            free(tmp);
            lb_free(&b);
            continue;
        }
        int prc = 0;
        sed_process(&b, cmds, ncmds, out, quiet, final_nl, &prc);  /* ere rides in the cmds */
        if (fclose(out) != 0) prc = 2;
        if (prc) { /* a processing failure must not leave a half result */
            wu_unlink_one(tmp);
            free(tmp);
            lb_free(&b);
            if (prc > rc) rc = prc;
            continue;
        }
        if (suffix[0]) { /* the backup keeps the ORIGINAL bytes */
            size_t bl = strlen(path) + strlen(suffix) + 1;
            char *bak = (char *)malloc(bl);
            if (!bak) wu_die();
            snprintf(bak, bl, "%s%s", path, suffix);
            if (wu_copy_file(path, bak)) {
                fprintf(stderr, "sed: %s: cannot create the backup\n", bak);
                rc = 2;
                free(bak);
                wu_unlink_one(tmp);
                free(tmp);
                lb_free(&b);
                continue;
            }
            free(bak);
        }
        if (wu_move_one(tmp, path)) {
            fprintf(stderr, "sed: %s: cannot rename the temp file over it\n", path);
            rc = 2;
            wu_unlink_one(tmp);
        }
#ifndef _WIN32
        else if (have_mode) chmod(path, st.st_mode & 07777);
#endif
        free(tmp);
        lb_free(&b);
    }
    return rc;
}

int wu_sed(int argc, char **argv) {
    int quiet = 0, inplace = 0, ere = 0, i = 1;
    char *suffix = NULL; /* -i's attached suffix; NULL until the first -i, GNU's last wins */
    StrBuf script = {NULL, 0, 0};
    int have_script = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "-n") == 0) { quiet = 1; continue; }
        if (strcmp(a, "-E") == 0 || strcmp(a, "-r") == 0) { ere = 1; continue; }
        if (a[1] == 'i') { /* -i or -i.suffix, attached only; a later -i replaces the suffix */
            inplace = 1;
            free(suffix);
            suffix = w2_strdup(a + 2);
            continue;
        }
        if (strcmp(a, "-e") == 0) {
            if (i + 1 >= argc) { fputs("sed: -e needs a script\n", stderr); return 2; }
            i++;
            if (have_script) sb_putn(&script, ";", 1);
            sb_putn(&script, argv[i], strlen(argv[i]));
            have_script = 1;
            continue;
        }
        fprintf(stderr, "sed: unknown flag %s\n", a);
        return 2;
    }
    if (!have_script) {
        if (i >= argc) { fputs("sed: no script\n", stderr); return 2; }
        sb_putn(&script, argv[i], strlen(argv[i]));
        i++;
    }
    SedCmd *cmds = NULL;
    int ncmds = 0;
    if (sed_parse_script(script.s, &cmds, &ncmds, ere)) {
        free(script.s);
        free(suffix);
        return 1; /* GNU: every script compile error (unmatched [, unterminated s,
                   * an invalid \N ref) is exit 1, probed on GNU sed 4.x */
    }
    free(script.s);
    int rc;
    if (inplace) {
        if (i >= argc) { /* GNU: "sed: no input files", exit 4, only under -i */
            fputs("sed: no input files\n", stderr);
            sed_free_cmds(cmds, ncmds);
            free(suffix);
            return 4;
        }
        rc = sed_inplace((const char *const *)argv + i, argc - i, cmds, ncmds, quiet, suffix);
    } else {
        LineBuf b;
        lb_init(&b);
        int fnl;
        rc = read_streams(argc - i + 1, argv + i - 1, "sed", &b, &fnl);
        if (rc) rc = 2; /* GNU: any unreadable operand is exit 2, the rest still runs */
        sed_process(&b, cmds, ncmds, stdout, quiet, fnl, &rc);
        lb_free(&b);
    }
    sed_free_cmds(cmds, ncmds);
    free(suffix);
    return rc;
}

/* ------------------------------------------------------------------- find --- */
/* A GNU-shaped expression tree: tests (-name -iname -type -mtime -newer), actions
 * (-print -delete) and operators ! -a/-and -o/-or with ( ) grouping, GNU's precedence
 * (! binds over -a over -o, adjacent terms join with an implicit -a). Actions fire in
 * evaluation order and return their success, so -print and -delete gate what follows
 * them like GNU. Without ANY action the whole tree runs as ( expr ) -a -print; -delete
 * anywhere makes the walk depth-first (children before their directory, GNU's -depth)
 * and suppresses the wrap. -maxdepth is a global option GNU accepts anywhere in the
 * expression (before or after tests). The literal "." start point is never deleted
 * (GNU's own rule, silent); parse errors carry GNU's wording and exit 1. */

enum { FN_NAME, FN_TYPE, FN_MTIME, FN_NEWER, FN_PRINT, FN_DELETE,
       FN_NOT, FN_AND, FN_OR, FN_TRUE };

typedef struct FNode {
    int kind;
    char *pat;      /* -name/-iname pattern, borrowed from argv */
    int iname;      /* -iname folds the case */
    char type;      /* 'f' or 'd' */
    long mtime_days;
    int mtime_sign; /* -1 fewer, 0 exactly, 1 more */
    char *newer;    /* -newer reference path, borrowed */
    long long newer_mtime; /* filled after the parse, one stat per -newer node */
    struct FNode *l, *r;
} FNode;

static FNode *fnode_new(int kind) {
    FNode *n = (FNode *)calloc(1, sizeof(FNode));
    if (!n) wu_die();
    n->kind = kind;
    return n;
}

static void fnode_free(FNode *n) {
    if (!n) return;
    fnode_free(n->l);
    fnode_free(n->r);
    free(n);
}

typedef struct FParse {
    char **argv;
    int argc;
    int i;
    int err;     /* 1: a message is already out, the caller exits 1 */
    long maxdepth; /* the global -maxdepth value, -1 unlimited */
} FParse;

static int fp_more(const FParse *p) { return p->i < p->argc && !p->err; }

/* a token that can begin a term: anything except a closer, the -o operator and the end */
static int fp_term_start(const FParse *p) {
    if (!fp_more(p)) return 0;
    const char *a = p->argv[p->i];
    if (!strcmp(a, ")") || !strcmp(a, "-o") || !strcmp(a, "-or")) return 0;
    return 1;
}

static void fp_badop(FParse *p, const char *op) {
    fprintf(stderr, "find: invalid expression; you have used a binary operator '%s' with nothing before it.\n", op);
    p->err = 1;
}

static FNode *find_parse_or(FParse *p);
static FNode *find_parse_and(FParse *p);
static FNode *find_parse_not(FParse *p);

static FNode *find_parse_atom(FParse *p) {
    if (!fp_more(p)) { p->err = 1; return NULL; }
    const char *a = p->argv[p->i];
    if (!strcmp(a, "(")) {
        p->i++;
        FNode *root = find_parse_or(p);
        if (p->err) return root;
        if (!fp_more(p) || strcmp(p->argv[p->i], ")") != 0) {
            fputs("find: invalid expression; I was expecting to find a ')' somewhere but did not see one.\n", stderr);
            p->err = 1;
            fnode_free(root);
            return NULL;
        }
        p->i++;
        return root;
    }
    if (!strcmp(a, ")")) { fputs("find: you have too many ')'\n", stderr); p->err = 1; return NULL; }
    if (!strcmp(a, "-o") || !strcmp(a, "-or")) { fp_badop(p, "-o"); return NULL; }
    if (!strcmp(a, "-a") || !strcmp(a, "-and")) { fp_badop(p, "-a"); return NULL; }
    if (a[0] != '-' && strcmp(a, "!")) {
        /* a path-looking token after the expression began */
        fprintf(stderr, "find: paths must precede expression: `%s'\n", a);
        p->err = 1;
        return NULL;
    }
    if (!strcmp(a, "-maxdepth")) {
        /* a global option: GNU takes it anywhere in the expression, tests may surround it */
        p->i++;
        if (!fp_more(p)) { fputs("find: missing argument to `-maxdepth'\n", stderr); p->err = 1; return NULL; }
        char *end = NULL;
        long v = strtol(p->argv[p->i], &end, 10);
        if (end == p->argv[p->i] || *end || v < 0) {
            fprintf(stderr, "find: Expected a positive decimal integer argument to -maxdepth, but got \xE2\x80\x98%s\xE2\x80\x99\n", p->argv[p->i]);
            p->err = 1;
            return NULL;
        }
        p->maxdepth = v;
        p->i++;
        if (!fp_term_start(p)) return fnode_new(FN_TRUE); /* nothing follows the option */
        return find_parse_not(p); /* the option is transparent to the next term */
    }
    if (!strcmp(a, "-name") || !strcmp(a, "-iname")) {
        p->i++;
        if (!fp_more(p)) { fprintf(stderr, "find: missing argument to `%s'\n", a); p->err = 1; return NULL; }
        FNode *n = fnode_new(FN_NAME);
        n->pat = p->argv[p->i];
        n->iname = (strcmp(a, "-iname") == 0);
        p->i++;
        return n;
    }
    if (!strcmp(a, "-type")) {
        p->i++;
        if (!fp_more(p)) { fputs("find: missing argument to `-type'\n", stderr); p->err = 1; return NULL; }
        const char *t = p->argv[p->i];
        if ((t[0] != 'f' && t[0] != 'd') || t[1]) {
            fprintf(stderr, "find: Unknown argument to -type: %s\n", t);
            p->err = 1;
            return NULL;
        }
        FNode *n = fnode_new(FN_TYPE);
        n->type = t[0];
        p->i++;
        return n;
    }
    if (!strcmp(a, "-mtime")) {
        p->i++;
        if (!fp_more(p)) { fputs("find: missing argument to `-mtime'\n", stderr); p->err = 1; return NULL; }
        const char *tok = p->argv[p->i];
        const char *v = tok;
        int sign = 0;
        if (*v == '-') { sign = -1; v++; }
        else if (*v == '+') { sign = 1; v++; }
        char *end = NULL;
        long d = strtol(v, &end, 10);
        if (end == v || *end) {
            fprintf(stderr, "find: invalid argument `%s' to `-mtime'\n", tok);
            p->err = 1;
            return NULL;
        }
        FNode *n = fnode_new(FN_MTIME);
        n->mtime_days = d;
        n->mtime_sign = sign;
        p->i++;
        return n;
    }
    if (!strcmp(a, "-newer")) {
        p->i++;
        if (!fp_more(p)) { fputs("find: missing argument to `-newer'\n", stderr); p->err = 1; return NULL; }
        FNode *n = fnode_new(FN_NEWER);
        n->newer = p->argv[p->i];
        p->i++;
        return n;
    }
    if (!strcmp(a, "-print")) { p->i++; return fnode_new(FN_PRINT); }
    if (!strcmp(a, "-delete")) { p->i++; return fnode_new(FN_DELETE); }
    fprintf(stderr, "find: unknown predicate `%s'\n", a);
    p->err = 1;
    return NULL;
}

static FNode *find_parse_not(FParse *p) {
    int nots = 0;
    while (fp_more(p) && (!strcmp(p->argv[p->i], "!") || !strcmp(p->argv[p->i], "-not"))) { nots++; p->i++; }
    if (nots && !fp_more(p)) {
        fputs("find: expected an expression after '!'\n", stderr);
        p->err = 1;
        return NULL;
    }
    FNode *a = find_parse_atom(p);
    if (p->err) return a;
    while (nots--) {
        FNode *n = fnode_new(FN_NOT);
        n->l = a;
        a = n;
    }
    return a;
}

static FNode *find_parse_and(FParse *p) {
    FNode *l = find_parse_not(p);
    if (p->err) return l;
    for (;;) {
        int explicit_a = fp_more(p) && (!strcmp(p->argv[p->i], "-a") || !strcmp(p->argv[p->i], "-and"));
        if (explicit_a) {
            p->i++;
            if (!fp_term_start(p)) {
                if (fp_more(p) && (!strcmp(p->argv[p->i], "-o") || !strcmp(p->argv[p->i], "-or"))) {
                    /* GNU: "-name x -a -o" reports the empty -o side (probed) */
                    fp_badop(p, p->argv[p->i]);
                    fnode_free(l);
                    return NULL;
                }
                if (!fp_more(p)) {
                    fputs("find: expected an expression after '-a'\n", stderr);
                    p->err = 1;
                    fnode_free(l);
                    return NULL;
                }
                break; /* a ')': the caller's group check handles it */
            }
        } else if (!fp_term_start(p)) break; /* no implicit term follows */
        FNode *r = find_parse_not(p);
        if (p->err) { fnode_free(l); return r; }
        FNode *n = fnode_new(FN_AND);
        n->l = l;
        n->r = r;
        l = n;
    }
    return l;
}

static FNode *find_parse_or(FParse *p) {
    FNode *l = find_parse_and(p);
    if (p->err) return l;
    while (fp_more(p) && (!strcmp(p->argv[p->i], "-o") || !strcmp(p->argv[p->i], "-or"))) {
        p->i++;
        if (!fp_term_start(p)) {
            fputs("find: expected an expression after '-o'\n", stderr);
            p->err = 1;
            fnode_free(l);
            return NULL;
        }
        FNode *r = find_parse_and(p);
        if (p->err) { fnode_free(l); return r; }
        FNode *n = fnode_new(FN_OR);
        n->l = l;
        n->r = r;
        l = n;
    }
    return l;
}

typedef struct FindWalk {
    const FNode *root;
    long maxdepth; /* -1: unlimited */
    int depthfirst; /* -delete anywhere: children before their directory */
    int rc;
    long long now;
} FindWalk;

static char *fold_dup(const char *s) {
    char *p = w2_strdup(s);
    for (char *q = p; *q; q++) *q = (char)tolower((unsigned char)*q);
    return p;
}

static int find_eval(const FNode *n, FindWalk *w, const char *path, const WuEnt *e) {
    switch (n->kind) {
    case FN_NAME: {
        int r;
        if (n->iname) {
            char *lp = fold_dup(n->pat), *ln = fold_dup(e->name);
            if (!lp || !ln) r = 0;
            else {
                r = wu_fnmatch(lp, ln);
                free(lp);
                free(ln);
            }
        } else {
            r = wu_fnmatch(n->pat, e->name);
        }
        return r == 1;
    }
    case FN_TYPE:
        return (n->type == 'd') == (e->isdir != 0);
    case FN_MTIME: {
        long age = (long)((w->now - e->mtime) / 86400);
        if (age < 0) age = 0;
        if (n->mtime_sign < 0) return age < n->mtime_days;
        if (n->mtime_sign > 0) return age > n->mtime_days;
        return age == n->mtime_days;
    }
    case FN_NEWER:
        return e->mtime > n->newer_mtime;
    case FN_PRINT:
        puts(path);
        return 1;
    case FN_DELETE:
        /* the literal "." start point stays, like GNU's own -delete (silent) */
        if (wu_final_dot(path) || wu_root_like(path)) return 1;
        if (e->isdir) {
            if (wu_rmdir_one(path)) {
                fprintf(stderr, "find: cannot delete '%s': %s\n", path, strerror(errno));
                w->rc = 1;
                return 0;
            }
        } else if (wu_unlink_one(path)) {
            fprintf(stderr, "find: cannot delete '%s': %s\n", path, strerror(errno));
            w->rc = 1;
            return 0;
        }
        return 1;
    case FN_NOT:
        return !find_eval(n->l, w, path, e);
    case FN_AND:
        return find_eval(n->l, w, path, e) && find_eval(n->r, w, path, e);
    case FN_OR:
        return find_eval(n->l, w, path, e) || find_eval(n->r, w, path, e);
    case FN_TRUE:
        return 1;
    }
    return 0;
}

static int find_has_delete(const FNode *n) {
    if (!n) return 0;
    if (n->kind == FN_DELETE) return 1;
    return find_has_delete(n->l) || find_has_delete(n->r);
}

/* an action anywhere (-print or -delete) suppresses GNU's implicit -print wrap */
static int find_has_action(const FNode *n) {
    if (!n) return 0;
    if (n->kind == FN_PRINT || n->kind == FN_DELETE) return 1;
    return find_has_action(n->l) || find_has_action(n->r);
}

/* stat every -newer reference once, into its own node (each -newer keeps its own mtime) */
static int find_fill_newer(FNode *n) {
    if (!n) return 0;
    if (n->kind == FN_NEWER) {
        WuEnt ref;
        if (wu_stat_ent(n->newer, n->newer, &ref)) {
            fprintf(stderr, "find: \xE2\x80\x98%s\xE2\x80\x99: No such file or directory\n", n->newer);
            return 1;
        }
        n->newer_mtime = ref.mtime;
        return 0;
    }
    return find_fill_newer(n->l) || find_fill_newer(n->r);
}

static void find_children(FindWalk *w, const char *path, int depth);

static void find_walk(FindWalk *w, const char *path, const WuEnt *ent, int depth) {
    int descend = ent->isdir && (w->maxdepth < 0 || depth < w->maxdepth);
    if (w->depthfirst) {
        /* -delete implies -depth: children go first so a directory can be removed */
        if (descend) find_children(w, path, depth);
        find_eval(w->root, w, path, ent);
    } else {
        find_eval(w->root, w, path, ent);
        if (descend) find_children(w, path, depth);
    }
}

static void find_children(FindWalk *w, const char *path, int depth) {
    int count = 0;
    WuEnt *e = wu_list_dir(path, &count);
    if (!e) return; /* an unreadable directory is skipped, like GNU's permission path */
    for (int k = 0; k < count; k++) {
        char *full = wu_path_join(path, e[k].name);
        find_walk(w, full, &e[k], depth + 1);
        free(full);
    }
    wu_free_ents(e, count);
}

int wu_find(int argc, char **argv) {
    char **paths = (char **)calloc((size_t)(argc > 1 ? argc : 2), sizeof(char *));
    if (!paths) wu_die();
    FParse fp = { argv, argc, 1, 0, -1 };
    int npaths = 0;
    while (fp.i < fp.argc) {
        const char *a = argv[fp.i];
        if ((a[0] == '-' && a[1]) || !strcmp(a, "(") || !strcmp(a, ")") || !strcmp(a, "!")) break;
        paths[npaths++] = (char *)a;
        fp.i++;
    }
    if (npaths == 0) paths[npaths++] = (char *)".";
    FNode *root = fp_term_start(&fp) ? find_parse_or(&fp) : fnode_new(FN_TRUE);
    if (fp.err) {
        fnode_free(root);
        free(paths);
        return 1;
    }
    if (fp.i < fp.argc) { /* only a stray ')' can stop the parse */
        fputs("find: you have too many ')'\n", stderr);
        fnode_free(root);
        free(paths);
        return 1;
    }
    if (find_fill_newer(root)) {
        fnode_free(root);
        free(paths);
        return 1;
    }
    if (!find_has_action(root)) {
        /* GNU: with no action in the expression, the whole tree is wrapped in -print */
        FNode *andn = fnode_new(FN_AND);
        andn->l = root;
        andn->r = fnode_new(FN_PRINT);
        root = andn;
    }
    FindWalk w = { root, fp.maxdepth, find_has_delete(root) ? 1 : 0, 0,
                   (long long)time(NULL) };
    int rc = 0;
    for (int k = 0; k < npaths; k++) {
        const char *base = paths[k]; /* -name tests the basename, even for the start point */
        for (const char *q = paths[k]; *q; q++)
            if (*q == '/' || *q == '\\') base = q + 1;
        WuEnt e;
        if (wu_stat_ent(paths[k], base, &e)) {
            fprintf(stderr, "find: \xE2\x80\x98%s\xE2\x80\x99: No such file or directory\n", paths[k]);
            rc = 1;
            continue;
        }
        find_walk(&w, paths[k], &e, 0);
    }
    fnode_free(root);
    free(paths);
    return rc | w.rc;
}
