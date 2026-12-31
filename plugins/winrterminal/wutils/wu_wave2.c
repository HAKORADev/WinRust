/* wu_wave2.c — the wave-2 half of wutils (round 27): sort uniq sed find ln rmdir dirname
 * basename tee sleep true false yes date df du, plus the -name glob find needs.
 *
 * Same story as waves past: the Windows side does its path work through wide APIs with UTF-8
 * in and out via the shell's codec (wu.h includes windows.h inside its branch — the r25
 * lesson), the POSIX branch mirrors everything so the host replica builds and tests the same
 * logic. Honest scope everywhere: sed speaks s/d/p/q (no groups, no backrefs, no -i),
 * find ANDs its predicates (no -o, no parentheses), df/du report byte sizes, date's +FORMAT
 * knows a small specifier set, ln -s needs the symlink privilege on stock Windows. */
#include "wu.h"
#include <ctype.h>
#include <errno.h>
#include <time.h>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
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
 * their '\n'; no operands means stdin, like GNU */
static int read_streams(int argc, char **argv, const char *prog, LineBuf *b) {
    int rc = 0;
    if (argc < 2) {
        char *raw = NULL;
        size_t cap = 0;
        while (wu_read_line(stdin, &raw, &cap)) {
            size_t n = strlen(raw);
            if (n && raw[n - 1] == '\n') raw[n - 1] = 0;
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
         * exists on newer Windows, so try it and retry without */
        ok = CreateSymbolicLinkW(wl, wt, 0x2) != 0 || CreateSymbolicLinkW(wl, wt, 0) != 0;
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
                sym ? " (symlinks may need privileges on Windows)" : "");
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

static int g_sort_r, g_sort_n, g_sort_f, g_sort_h, g_sort_k;

/* -k N sorts from field N (1-based, blank-separated) to the end of the line */
static const char *sort_key(const char *s) {
    if (g_sort_k < 2) return s;
    const char *p = s;
    int field = 1;
    while (*p == ' ' || *p == '\t') p++;
    while (field < g_sort_k && *p) {
        while (*p && *p != ' ' && *p != '\t') p++;
        while (*p == ' ' || *p == '\t') p++;
        field++;
    }
    return p;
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
    g_sort_r = g_sort_n = g_sort_f = g_sort_h = 0;
    g_sort_k = 1;
    int uniq = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "-k") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0] || argv[i + 1][0] == '-') {
                fputs("sort: -k needs a field number\n", stderr);
                return 2;
            }
            g_sort_k = atoi(argv[++i]);
            if (g_sort_k < 1) { fputs("sort: -k needs a field number of 1 or more\n", stderr); return 2; }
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
                if (g_sort_k < 1) { fputs("sort: -k needs a field number of 1 or more\n", stderr); return 2; }
                break; /* the rest of this argument is the field number */
            }
            else { fprintf(stderr, "sort: unknown flag -%c\n", *p); return 2; }
        }
    }
    if (g_sort_n && g_sort_h) {
        fputs("sort: -h and -n cannot be combined\n", stderr);
        return 2;
    }
    LineBuf b;
    lb_init(&b);
    int rc = read_streams(argc - i + 1, argv + i - 1, "sort", &b);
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
    int rc = read_streams(argc - i + 1, argv + i - 1, "uniq", &b);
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
 * half: no ( ) groups and no backreferences, printed in wutils' usage. */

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

static int sed_parse_script(const char *script, SedCmd **out, int *ncmds) {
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
        if (c->addr.kind == SA_RE && wu_rx_match_ex(c->addr.re, "", 0, 0) < 0) {
            fputs("sed: bad pattern in address\n", stderr);
            return -1;
        }
        if (c->addr.has2 && c->addr.kind2 == SA_RE && wu_rx_match_ex(c->addr.re2, "", 0, 0) < 0) {
            fputs("sed: bad pattern in address\n", stderr);
            return -1;
        }
        if (c->op == SC_S && wu_rx_match_ex(c->re, "", c->sicase, 0) < 0) {
            fputs("sed: bad pattern in s command\n", stderr);
            return -1;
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
            default: return wu_rx_match_ex(a->re, line, 0, 0) == 1;
        }
    }
    int start_hit;
    switch (a->kind) {
        case SA_LINE: start_hit = idx + 1 == a->line; break;
        case SA_LAST: start_hit = idx + 1 == total; break;
        default: start_hit = wu_rx_match_ex(a->re, line, 0, 0) == 1; break;
    }
    int end_hit;
    switch (a->kind2) {
        case SA_LINE: end_hit = idx + 1 == a->line2; break;
        case SA_LAST: end_hit = idx + 1 == total; break;
        default: end_hit = wu_rx_match_ex(a->re2, line, 0, 0) == 1; break;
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

/* one s command over the whole line; returns the substitution count or -1 */
static long sed_subst(const char *re, const char *repl, char **line, int icase, int gflag) {
    const char *s = *line;
    StrBuf b = {NULL, 0, 0};
    long from = 0, count = 0;
    for (;;) {
        long ms, me;
        int r = wu_rx_search_ex(re, s, from, icase, 0, &ms, &me);
        if (r < 0) { free(b.s); return -1; }
        if (r == 0) break;
        sb_putn(&b, s + from, (size_t)(ms - from));
        for (const char *q = repl; *q; q++) { /* & is the whole match, \x the escapes */
            if (*q == '&') { sb_putn(&b, s + ms, (size_t)(me - ms)); continue; }
            if (*q == '\\' && q[1]) {
                q++;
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

int wu_sed(int argc, char **argv) {
    int quiet = 0, i = 1;
    StrBuf script = {NULL, 0, 0};
    int have_script = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "-n") == 0) { quiet = 1; continue; }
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
    if (sed_parse_script(script.s, &cmds, &ncmds)) {
        free(script.s);
        return 2;
    }
    free(script.s);
    LineBuf b;
    lb_init(&b);
    int rc = read_streams(argc - i + 1, argv + i - 1, "sed", &b);
    for (long idx = 0; idx < b.n; idx++) {
        char *line = b.v[idx]; /* owned here; subst may hand back a new one */
        int deleted = 0, quit = 0;
        for (int k = 0; k < ncmds && !deleted; k++) {
            SedCmd *c = &cmds[k];
            int hit = sed_addr_on(c, idx, b.n, line);
            if (c->negate) hit = !hit; /* the range state advanced inside; only the answer flips */
            if (!hit) continue;
            switch (c->op) {
                case SC_S:
                    if (sed_subst(c->re, c->repl, &line, c->sicase, c->sglobal) < 0) {
                        fputs("sed: bad pattern\n", stderr); /* validated upfront; a guard */
                        rc = 1;
                        deleted = 1;
                    }
                    break;
                case SC_D: deleted = 1; break;
                case SC_P: puts(line); break; /* GNU's p prints the pattern space at once */
                case SC_Q: quit = 1; break;
            }
        }
        if (!deleted && !quiet) puts(line); /* -n kills the cycle-end print; p already printed */
        b.v[idx] = line;
        if (quit) break;
    }
    lb_free(&b);
    sed_free_cmds(cmds, ncmds);
    return rc;
}

/* ------------------------------------------------------------------- find --- */
/* Predicates are ANDed (no -o, no parentheses): -name GLOB -iname GLOB -type f|d
 * -maxdepth N -mtime [-+]N -newer FILE -print -delete. Without an action, -print is
 * implied; -delete walks depth-first (children before their directory), like GNU's -depth. */

typedef struct FindPred {
    char *name;
    char *iname;
    char type;       /* 'f', 'd', or 0 */
    long maxdepth;   /* -1: unlimited */
    int mtime_set;
    long mtime_days;
    int mtime_sign;  /* -1: fewer, 0: exactly, 1: more */
    char *newer;     /* -newer FILE: the borrowed reference path */
    int newer_set;
    long long newer_mtime;
    int print;
    int del;
    int any_action;
} FindPred;

typedef struct FindWalk {
    const FindPred *p;
    int rc;
    long long now;
    long long newer_mtime;
} FindWalk;

static char *fold_dup(const char *s) {
    char *p = w2_strdup(s);
    for (char *q = p; *q; q++) *q = (char)tolower((unsigned char)*q);
    return p;
}

static void find_act(FindWalk *w, const char *path, const WuEnt *e) {
    const FindPred *p = w->p;
    if (p->name && wu_fnmatch(p->name, e->name) != 1) return;
    if (p->iname) {
        char *lp = fold_dup(p->iname), *ln = fold_dup(e->name);
        int r = wu_fnmatch(lp, ln);
        free(lp);
        free(ln);
        if (r != 1) return;
    }
    if (p->type && ((p->type == 'd') != (e->isdir != 0))) return;
    if (p->mtime_set) {
        long age = (long)((w->now - e->mtime) / 86400);
        if (age < 0) age = 0;
        if (p->mtime_sign < 0 && !(age < p->mtime_days)) return;
        if (p->mtime_sign > 0 && !(age > p->mtime_days)) return;
        if (p->mtime_sign == 0 && age != p->mtime_days) return;
    }
    if (p->newer_set && e->mtime <= w->newer_mtime) return;
    if (p->print) puts(path);
    if (p->del) {
        if (wu_final_dot(path) || wu_root_like(path)) {
            fprintf(stderr, "find: refusing to delete '%s' (it is ., .. or a root)\n", path);
            w->rc = 1;
            return;
        }
        if (e->isdir) {
            if (wu_rmdir_one(path)) { fprintf(stderr, "find: %s: cannot remove\n", path); w->rc = 1; }
        } else if (wu_unlink_one(path)) {
            fprintf(stderr, "find: %s: cannot remove\n", path);
            w->rc = 1;
        }
    }
}

static void find_children(FindWalk *w, const char *path, int depth);

static void find_walk(FindWalk *w, const char *path, const WuEnt *ent, int depth) {
    const FindPred *p = w->p;
    int descend = ent->isdir && (p->maxdepth < 0 || depth < p->maxdepth);
    if (p->del) {
        /* -delete implies -depth: children go first so a directory can be removed */
        if (descend) find_children(w, path, depth);
        find_act(w, path, ent);
    } else {
        find_act(w, path, ent);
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
    FindPred p;
    memset(&p, 0, sizeof p);
    p.maxdepth = -1;
    char **paths = (char **)calloc((size_t)(argc > 1 ? argc : 2), sizeof(char *));
    if (!paths) wu_die();
    int npaths = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1]) break;
        paths[npaths++] = (char *)a;
    }
    if (npaths == 0) paths[npaths++] = (char *)".";
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) {
            fputs("find: paths must come before predicates\n", stderr);
            free(paths);
            return 2;
        }
        if (strcmp(a, "-name") == 0 || strcmp(a, "-iname") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "find: %s needs a pattern\n", a); free(paths); return 2; }
            if (a[1] == 'n') p.name = argv[++i];
            else p.iname = argv[++i];
        } else if (strcmp(a, "-type") == 0) {
            if (i + 1 >= argc || (argv[i + 1][0] != 'f' && argv[i + 1][0] != 'd') || argv[i + 1][1]) {
                fputs("find: -type needs f or d\n", stderr);
                free(paths);
                return 2;
            }
            p.type = argv[++i][0];
        } else if (strcmp(a, "-maxdepth") == 0) {
            char *end = NULL;
            long v;
            if (i + 1 >= argc || (v = strtol(argv[i + 1], &end, 10), *end) || v < 0) {
                fputs("find: -maxdepth needs a number of 0 or more\n", stderr);
                free(paths);
                return 2;
            }
            p.maxdepth = v;
            i++;
        } else if (strcmp(a, "-mtime") == 0) {
            if (i + 1 >= argc) { fputs("find: -mtime needs a number of days\n", stderr); free(paths); return 2; }
            const char *v = argv[++i];
            p.mtime_sign = 0;
            if (*v == '-') { p.mtime_sign = -1; v++; }
            else if (*v == '+') { p.mtime_sign = 1; v++; }
            char *end = NULL;
            long d = strtol(v, &end, 10);
            if (end == v || *end) { fputs("find: -mtime needs a number of days\n", stderr); free(paths); return 2; }
            p.mtime_days = d;
            p.mtime_set = 1;
        } else if (strcmp(a, "-newer") == 0) {
            if (i + 1 >= argc) { fputs("find: -newer needs a file\n", stderr); free(paths); return 2; }
            p.newer = argv[++i];
            p.newer_set = 1;
        } else if (strcmp(a, "-print") == 0) {
            p.print = 1;
            p.any_action = 1;
        } else if (strcmp(a, "-delete") == 0) {
            p.del = 1;
            p.any_action = 1;
        } else {
            fprintf(stderr, "find: unknown predicate %s\n", a);
            free(paths);
            return 2;
        }
    }
    if (!p.any_action) p.print = 1;
    long long newer_mtime = 0;
    if (p.newer_set) {
        WuEnt ref;
        if (wu_stat_ent(p.newer, p.newer, &ref)) {
            fprintf(stderr, "find: %s: no such file\n", p.newer);
            free(paths);
            return 1;
        }
        newer_mtime = ref.mtime;
    }
    FindWalk w = { &p, 0, (long long)time(NULL), newer_mtime };
    int rc = 0;
    for (int k = 0; k < npaths; k++) {
        const char *base = paths[k]; /* -name tests the basename, even for the start point */
        for (const char *q = paths[k]; *q; q++)
            if (*q == '/' || *q == '\\') base = q + 1;
        WuEnt e;
        if (wu_stat_ent(paths[k], base, &e)) {
            fprintf(stderr, "find: %s: no such file\n", paths[k]);
            rc = 1;
            continue;
        }
        find_walk(&w, paths[k], &e, 0);
    }
    free(paths);
    return rc | w.rc;
}
