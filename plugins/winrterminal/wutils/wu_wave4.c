/* wu_wave4.c — the wave-4 half of wutils (round 30): xargs realpath readlink tac, the by-use
 * extras. Same story as waves past: the Windows side does its path and link work through wide
 * APIs with UTF-8 in and out via the shell's codec (wu.h includes windows.h inside its branch —
 * the r25 lesson), the POSIX branch mirrors everything so the host replica builds and tests the
 * same logic. Honest scope everywhere, printed in wutils' usage:
 *   xargs   builds command lines from stdin items; -0 and -d C give exact NUL/character
 *           delimited items, the default splits on whitespace runs WITHOUT quote processing;
 *           -n N caps items per invocation, -I STR substitutes STR per trimmed line, -r skips
 *           an empty run, -t traces to stderr. No -P, no -L, no -s length cap. Child exits
 *           1-125 map to 123 (GNU's convention); a child's own 126/127 stops the run and is
 *           returned directly. With no command, items are echoed (GNU defaults to /bin/echo).
 *   realpath makes paths absolute and resolves . and ..; default requires every component but
 *           the last to exist, -e requires all, -m checks nothing. POSIX resolves symlinks
 *           through realpath(3); Windows does NOT follow symlinks (rare and privileged on
 *           stock Windows — use readlink for a link's target) and rejects drive-relative
 *           operands like "C:file" instead of guessing that drive's own current directory.
 *   readlink prints a symlink's or junction's target; POSIX uses readlink(2), Windows decodes
 *           the reparse point (IO_REPARSE_TAG_SYMLINK / MOUNT_POINT, print name first, a
 *           "\??\" substitute-name device prefix is stripped). -f canonicalizes like
 *           realpath's default, -n omits the newline. Exactly one operand without -f, like GNU.
 *   tac     prints records in reverse: the default separator is a newline placed after each
 *           record, -s SEP names a fixed-string separator (newlines stay ordinary bytes), -b
 *           places the separator before the record instead. -r (regex separators) is rejected
 *           rather than mis-read.
 */
#include "wu.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>

#ifdef _WIN32
#include <process.h>
#include <winioctl.h> /* FSCTL_GET_REPARSE_POINT + the reparse tags (after windows.h) */
#else
#include <unistd.h>
#include <sys/wait.h>
#endif

#define W4_PATH_MAX 4096

/* ----------------------------------------------------------- small helpers --- */

static char *w4_strdup(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) wu_die();
    memcpy(p, s, n + 1);
    return p;
}

static char *w4_strdup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) wu_die();
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

/* reads all of f into one growing buffer (terminal-scale inputs); NUL-terminated on top */
static char *w4_slurp(FILE *f, size_t *len) {
    size_t cap = 65536, n = 0;
    char *all = (char *)malloc(cap);
    if (!all) wu_die();
    size_t got;
    while ((got = fread(all + n, 1, cap - n - 1, f)) > 0) {
        n += got;
        if (n + 1 >= cap) {
            cap *= 2;
            char *p = (char *)realloc(all, cap);
            if (!p) wu_die();
            all = p;
        }
    }
    all[n] = 0;
    *len = n;
    return all;
}

/* the current working directory as UTF-8 (the caller frees); NULL on failure */
static char *w4_cwd(void) {
#ifdef _WIN32
    wchar_t buf[W4_PATH_MAX];
    DWORD n = GetCurrentDirectoryW(W4_PATH_MAX, buf);
    if (n == 0 || n >= W4_PATH_MAX) return NULL;
    return wish_utf8(buf);
#else
    char buf[W4_PATH_MAX];
    if (!getcwd(buf, sizeof buf)) return NULL;
    return w4_strdup(buf);
#endif
}

/* ------------------------------------------------- the path normalizer (pure) --- */
/* Lexical canonicalization shared by realpath and readlink -f: makes `path` absolute against
 * `cwd`, drops "." and empty components, resolves ".." (popping at the root only for absolute
 * paths), collapses repeated separators and trailing slashes. win selects the flavour: the
 * output separator is "\" and a "C:" style drive prefix is kept; the POSIX flavour keeps "/".
 * Returns 0 with the result in out, -1 when the buffer would overflow or the input is not a
 * usable path, -2 for a drive-relative operand ("C:file" — Windows would resolve it against
 * that drive's own current directory, which we do not track). */
int wu_path_normalize(const char *path, const char *cwd, int win, char *out, size_t outn) {
    char sep = win ? '\\' : '/';
    /* 1. absolute base: the drive prefix, a UNC share, "/" or the cwd */
    char base[W4_PATH_MAX];
    const char *rest = path;
    if (win && path[0] && path[1] == ':') {
        if (path[2] && path[2] != '/' && path[2] != '\\') return -2;
        base[0] = path[0];
        base[1] = ':';
        base[2] = 0;
        rest = path + 2;
    } else if (win && path[0] == '\\' && path[1] == '\\') {
        /* UNC \\server\share: kept verbatim as the root, components after it normalize */
        const char *p = path + 2;
        while (*p && *p != '\\' && *p != '/') p++;
        if (!*p) return -1; /* "\\server" alone is not a usable root */
        const char *q = p + 1;
        while (*q && *q != '\\' && *q != '/') q++;
        size_t n = (size_t)(q - path);
        if (n >= sizeof base) return -1;
        memcpy(base, path, n);
        base[n] = 0;
        rest = *q ? q + 1 : q;
    } else if ((win && (path[0] == '/' || path[0] == '\\')) || (!win && path[0] == '/')) {
        base[0] = sep;
        base[1] = 0;
        if (win) rest = path; /* the walk eats the separators */
        else rest = path;
    } else {
        /* relative: prepend the cwd; a missing cwd is an honest failure */
        if (!cwd || !*cwd) return -1;
        size_t n = strlen(cwd);
        /* strip trailing separators but never bare the root: POSIX keeps "/", a Windows
         * drive keeps "C:\", a UNC share keeps its last separator */
        size_t minkeep = 1;
        if (win) minkeep = (cwd[0] == '\\' && cwd[1] == '\\') ? 1 : 3;
        while (n > minkeep && (cwd[n - 1] == '/' || (win && cwd[n - 1] == '\\'))) n--;
        if (n >= sizeof base) return -1;
        memcpy(base, cwd, n);
        base[n] = 0;
        rest = path;
    }
    /* 2. split the base into its un-poppable root and its own components, then walk the
     * rest: "." drops, ".." pops the rest stack, else the base's last component (an
     * absolute path can climb into its own prefix), else stays for a relative path */
    size_t rootlen;
    if (!win) rootlen = (base[0] == '/') ? 1 : 0;
    else if (base[0] == '\\' && base[1] == '\\') rootlen = strlen(base); /* the UNC share */
    else rootlen = (base[2] == '\\') ? 3 : 2;                            /* "C:\" or "C:" */
    const char *bcomps[128];
    size_t bclens[128];
    int nbase = 0;
    for (const char *p = base + rootlen; *p; ) {
        while (*p == sep) p++;
        if (!*p) break;
        bcomps[nbase] = p;
        while (*p && *p != sep) p++;
        bclens[nbase] = (size_t)(p - bcomps[nbase]);
        nbase++;
    }
    const char *comps[128];
    size_t clens[128];
    int nc = 0;
    int absolute = rootlen > 0;
    while (*rest) {
        if (win) { while (*rest == '/' || *rest == '\\') rest++; }
        else { while (*rest == '/') rest++; }
        if (!*rest) break;
        const char *start = rest;
        while (*rest && *rest != '/' && !(win && *rest == '\\')) rest++;
        size_t n = (size_t)(rest - start);
        if (n == 1 && start[0] == '.') continue;
        if (n == 2 && start[0] == '.' && start[1] == '.') {
            if (nc > 0) nc--;
            else if (absolute && nbase > 0) nbase--;
            else if (!absolute) { comps[nc] = ".."; clens[nc] = 2; nc++; }
            continue;
        }
        if (nc >= 128) return -1;
        comps[nc] = start;
        clens[nc] = n;
        nc++;
    }
    /* 3. rejoin: root + the base's remaining components + the walked ones */
    size_t need = rootlen + 2;
    for (int k = 0; k < nbase; k++) need += bclens[k] + 1;
    for (int k = 0; k < nc; k++) need += clens[k] + 1;
    if (need > outn) return -1;
    memcpy(out, base, rootlen);
    size_t w = rootlen;
    for (int k = 0; k < nbase; k++) {
        if (w > 0 && out[w - 1] != sep) out[w++] = sep;
        memcpy(out + w, bcomps[k], bclens[k]);
        w += bclens[k];
    }
    for (int k = 0; k < nc; k++) {
        if (w > 0 && out[w - 1] != sep) out[w++] = sep;
        memcpy(out + w, comps[k], clens[k]);
        w += clens[k];
    }
    if (w == 0) out[w++] = sep; /* a relative path that normalized to empty is the root cwd */
    if (win && w == 2 && out[1] == ':') out[w++] = sep; /* "C:" stays "C:\" */
    if (!win && w == 0) out[w++] = '/';
    out[w] = 0;
    return 0;
}

/* ------------------------------------------------------- realpath --- */
/* Honest scope: absolute + "."/".." resolution; default requires every component but the
 * last to exist, -e requires all, -m checks nothing. POSIX follows symlinks through
 * realpath(3); Windows does not follow symlinks (see the header note). */

#ifdef _WIN32
/* the component-existence walk for the Windows branch: `abs` is a normalized absolute path;
 * upto_all checks every component (realpath -e), otherwise all but the last. 0 exists,
 * -1 a component is missing, -2 the check itself failed (allocation). */
static int w4_win_exists(const char *abs, int upto_all) {
    int n = (int)strlen(abs);
    char *probe = (char *)malloc((size_t)n + 2);
    if (!probe) return -2;
    int rc = 0;
    for (int i = 0; i <= n; i++) {
        if (abs[i] == '\\' || abs[i] == '\0') {
            int last = (i == n);
            int is_drive_root = (i <= 3 && abs[1] == ':'); /* "C:" or "C:\" */
            int is_unc_root = (abs[0] == '\\' && abs[1] == '\\');
            if (!is_drive_root && !is_unc_root && (upto_all || !last)) {
                probe[i] = 0;
                wchar_t *w = wish_utf16(probe);
                if (!w) { free(probe); return -2; }
                DWORD at = GetFileAttributesW(w);
                free(w);
                if (at == INVALID_FILE_ATTRIBUTES) { rc = -1; break; }
            }
            probe[i] = abs[i];
        } else probe[i] = abs[i];
    }
    free(probe);
    return rc;
}
#endif

/* the POSIX canonicalizer behind realpath's default mode and readlink -f: realpath(3) when
 * everything exists, else (GNU's all-but-last rule) the canonical parent plus the tail.
 * 0 ok with out filled, -1 on failure (errno preserved for the caller's message).
 * POSIX-only: realpath(3) has no mingw declaration (the CI lesson from round 29's
 * windows.h — the Windows flavour stays lexical). */
#if !defined(_WIN32)
static int w4_canon_posix(const char *in, char *out, size_t outn) {
    char *r = realpath(in, NULL);
    if (r) {
        int ok = snprintf(out, outn, "%s", r) < (int)outn;
        free(r);
        return ok ? 0 : -1;
    }
    int saved = errno;
    if (saved != ENOENT) return -1;
    /* GNU's default mode lets the LAST component be missing: canonicalize the parent
     * and append the tail (readlink -f semantics) */
    const char *slash = strrchr(in, '/');
    if (!slash) {
        char *rd = realpath(".", NULL);
        if (rd && strlen(rd) + strlen(in) + 2 <= outn) {
            snprintf(out, outn, "%s/%s", rd, in);
            free(rd);
            return 0;
        }
        free(rd);
        return -1;
    }
    if (slash == in) {
        char *rd = realpath("/", NULL);
        if (rd) {
            int ok = snprintf(out, outn, "/%s", slash + 1) < (int)outn;
            free(rd);
            return ok ? 0 : -1;
        }
        return -1;
    }
    size_t dl = (size_t)(slash - in);
    char *dir = (char *)malloc(dl + 1);
    if (!dir) return -1;
    memcpy(dir, in, dl);
    dir[dl] = 0;
    char *rd = realpath(dir, NULL);
    int ok = 0;
    if (rd) {
        const char *tail = slash + 1;
        if (!tail[0]) ok = snprintf(out, outn, "%s", rd) < (int)outn;
        else if (strlen(rd) + strlen(tail) + 2 <= outn) ok = snprintf(out, outn, "%s/%s", rd, tail) < (int)outn;
    }
    free(rd);
    free(dir);
    return ok ? 0 : -1;
}
#endif /* !_WIN32 */

int wu_realpath(int argc, char **argv) {
    int mode = 0; /* 0 default (all but last must exist), 1 = -e, 2 = -m */
    int i = 1, ddash = -1, anyop = 0;
    /* GNU permutes: -e/-m are collected wherever they appear, operands keep their order */
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) { anyop = 1; continue; }
        if (strcmp(a, "--") == 0) { ddash = i; break; }
        if (strcmp(a, "-e") == 0) { mode = 1; continue; }
        if (strcmp(a, "-m") == 0) { mode = 2; continue; }
        fflush(stdout); fprintf(stderr, "realpath: unknown flag %s\n", a);
        return 2;
    }
    if (!anyop) {
        fputs("realpath: missing operand\nusage: realpath [-e|-m] PATH...\n", stderr);
        return 1; /* GNU exits 1 on a missing operand */
    }
    char *cwd = w4_cwd();
    int rc = 0;
    for (int k = 1; k < argc; k++) {
        const char *in0 = argv[k];
        if ((ddash < 0 || k < ddash) && in0[0] == '-' && in0[1]) continue; /* flags above */
        /* GNU strips trailing slashes from the operand before the existence walk
         * ("nope/" resolves like "nope"); keep a bare "/" as the root */
        char clean[W4_PATH_MAX];
        size_t cl = strlen(in0);
        while (cl > 1 && in0[cl - 1] == '/') cl--;
        if (cl >= sizeof clean) { fflush(stdout); fprintf(stderr, "realpath: %s: path too long\n", in0); rc = 1; continue; }
        memcpy(clean, in0, cl);
        clean[cl] = 0;
        const char *in = clean;
        char out[W4_PATH_MAX];
        int ok = 0;
        if (!in[0]) { fflush(stdout); fprintf(stderr, "realpath: : No such file or directory\n"); rc = 1; continue; }
#ifdef _WIN32
        int nz = wu_path_normalize(in, cwd, 1, out, sizeof out);
        if (nz == -2) { fflush(stdout); fprintf(stderr, "realpath: %s: drive-relative paths are out of scope\n", in); rc = 1; continue; }
        if (nz != 0) { fflush(stdout); fprintf(stderr, "realpath: %s: path too long\n", in); rc = 1; continue; }
        if (mode != 2) {
            int ex = w4_win_exists(out, mode == 1);
            if (ex == -1) { fflush(stdout); fprintf(stderr, "realpath: %s: No such file or directory\n", in); rc = 1; continue; }
            if (ex == -2) { fflush(stdout); fprintf(stderr, "realpath: %s: out of memory\n", in); rc = 1; continue; }
        }
        ok = 1;
#else
        if (mode == 2) {
            if (wu_path_normalize(in, cwd, 0, out, sizeof out) != 0) {
                fflush(stdout); fprintf(stderr, "realpath: %s: path too long\n", in);
                rc = 1;
                continue;
            }
            ok = 1;
        } else if (mode == 1) {
            /* -e: every component must exist, so plain realpath(3) */
            char *r = realpath(in, NULL);
            if (!r) {
                fflush(stdout); fprintf(stderr, "realpath: %s: %s\n", in,
                                        errno == ENOENT ? "No such file or directory" : strerror(errno));
                rc = 1;
                continue;
            }
            int fit = snprintf(out, sizeof out, "%s", r) < (int)sizeof out;
            free(r);
            if (!fit) { fflush(stdout); fprintf(stderr, "realpath: %s: path too long\n", in); rc = 1; continue; }
            ok = 1;
        } else {
            if (w4_canon_posix(in, out, sizeof out) != 0) {
                if (errno == ENOENT) {
                    fflush(stdout); fprintf(stderr, "realpath: %s: No such file or directory\n", in);
                    rc = 1;
                    continue;
                }
                fflush(stdout); fprintf(stderr, "realpath: %s: %s\n", in, strerror(errno));
                rc = 1;
                continue;
            }
            ok = 1;
        }
#endif
        if (ok) puts(out);
    }
    free(cwd);
    return rc;
}

/* ------------------------------------------------------- readlink --- */
/* Honest scope: the immediate target of a symlink or junction. POSIX uses readlink(2);
 * Windows opens the reparse point and decodes it, preferring the print name and stripping
 * the "\??\" device prefix from a substitute name. -f canonicalizes like realpath's default
 * (all but the last component must exist); -n omits the trailing newline. GNU takes exactly
 * one operand without -f. */

#ifdef _WIN32
static USHORT w4_us(const unsigned char *p) { USHORT v; memcpy(&v, p, 2); return v; }
static ULONG w4_ul(const unsigned char *p) { ULONG v; memcpy(&v, p, 4); return v; }

/* 0 ok with *target malloc'd, -1 not a reparse point (or an unsupported tag), -2 other failure
 * (errno set to ENOENT for a missing path) */
static int w4_win_link_target(const char *path, char **target) {
    wchar_t *w = wish_utf16(path);
    if (!w) { errno = ENOMEM; return -2; }
    HANDLE h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        errno = (e == 2 || e == 3) ? ENOENT : (e == 5 ? EACCES : EINVAL);
        return (e == 2 || e == 3) ? -2 : -1;
    }
    unsigned char buf[16 * 1024];
    DWORD got = 0;
    int ok = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, buf, sizeof buf, &got, NULL);
    CloseHandle(h);
    if (!ok) {
        DWORD e = GetLastError();
        errno = (e == 4390 /* ERROR_NOT_A_REPARSE_POINT */) ? EINVAL : EIO;
        return e == 4390 ? -1 : -2;
    }
    ULONG tag = w4_ul(buf);
    /* the per-tag struct starts right after the fixed 8-byte header; the name offsets are
     * relative to that union start and count BYTES of UTF-16 */
    size_t base = 8;
    if (tag != IO_REPARSE_TAG_SYMLINK && tag != IO_REPARSE_TAG_MOUNT_POINT) {
        errno = EINVAL;
        return -1;
    }
    /* both tags share the layout SubstituteNameOffset, SubstituteNameLength,
     * PrintNameOffset, PrintNameLength (the symlink tag then carries a Flags dword) */
    unsigned po = w4_us(buf + base + 4), pl = w4_us(buf + base + 6);
    unsigned so = w4_us(buf + base), sl = w4_us(buf + base + 2);
    const wchar_t *pb = (const wchar_t *)(buf + base);
    const wchar_t *src = NULL;
    unsigned blen = 0;
    if (pl > 0) { src = pb + po / 2; blen = pl / 2; }
    else if (sl > 0) { src = pb + so / 2; blen = sl / 2; }
    else { errno = EINVAL; return -1; }
    wchar_t *wtmp = (wchar_t *)malloc((blen + 1) * sizeof(wchar_t));
    if (!wtmp) { errno = ENOMEM; return -2; }
    size_t wl = 0;
    while (wl < blen && src[wl]) wl++;
    memcpy(wtmp, src, wl * sizeof(wchar_t));
    wtmp[wl] = 0;
    if (wl >= 4 && wtmp[0] == '\\' && wtmp[1] == '?' && wtmp[2] == '?' && wtmp[3] == '\\') {
        memmove(wtmp, wtmp + 4, (wl - 3) * sizeof(wchar_t));
    }
    char *out = wish_utf8(wtmp);
    free(wtmp);
    if (!out) { errno = ENOMEM; return -2; }
    *target = out;
    return 0;
}
#endif

int wu_readlink(int argc, char **argv) {
    int canon = 0, nonl = 0, i = 1, ddash = -1, nops = 0;
    /* GNU permutes: -f/-n are collected wherever they appear, operands keep their order;
     * a "--" ends the flags and its followers are operands even when dash-like */
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) { nops++; continue; } /* an operand */
        if (strcmp(a, "--") == 0) { ddash = i; break; }
        if (strcmp(a, "-f") == 0) { canon = 1; continue; }
        if (strcmp(a, "-n") == 0) { nonl = 1; continue; }
        fprintf(stderr, "readlink: unknown flag %s\n", a);
        return 2;
    }
    if (ddash >= 0) nops += argc - ddash - 1;
    if (nops == 0) {
        fputs("readlink: missing operand\nusage: readlink [-f] [-n] FILE...\n", stderr);
        return 1; /* GNU exits 1 on a missing operand */
    }
    /* GNU's -n only suppresses the newline for a single operand */
    int nonl_eff = nonl && nops == 1;
    int rc = 0;
    for (int k = 1; k < argc; k++) {
        const char *in = argv[k];
        if ((ddash < 0 || k < ddash) && in[0] == '-' && in[1]) continue; /* flags above */
        char *out = NULL;
        int got = 0;
#ifdef _WIN32
        if (canon) {
            char *cwd = w4_cwd();
            char abs[W4_PATH_MAX];
            int nz = wu_path_normalize(in, cwd, 1, abs, sizeof abs);
            free(cwd);
            if (nz != 0) { rc = 1; continue; } /* GNU readlink fails silently */
            int ex = w4_win_exists(abs, 0);
            if (ex != 0) { rc = 1; continue; }
            out = w4_strdup(abs);
            got = 1;
        } else {
            int t = w4_win_link_target(in, &out);
            if (t == 0) got = 1;
            else { rc = 1; continue; } /* GNU readlink fails silently */
        }
#else
        if (canon) {
            /* GNU -f resolves symlinks like realpath's default mode (all but the last
             * component must exist); the Windows branch above stays lexical by design */
            char abs[W4_PATH_MAX];
            if (w4_canon_posix(in, abs, sizeof abs) != 0) { rc = 1; continue; }
            out = w4_strdup(abs);
            got = 1;
        } else {
            size_t cap = 256;
            for (;;) {
                char *b = (char *)malloc(cap);
                if (!b) { fprintf(stderr, "readlink: out of memory\n"); rc = 1; break; }
                ssize_t n = readlink(in, b, cap);
                if (n < 0) {
                    free(b);
                    rc = 1; /* GNU readlink fails silently: no stdout, no stderr */
                    break;
                }
                if ((size_t)n < cap) { b[n] = 0; out = b; got = 1; break; }
                free(b);
                cap *= 2;
            }
        }
#endif
        if (got) {
            if (nonl_eff) fputs(out, stdout);
            else puts(out);
            free(out);
        }
    }
    return rc;
}

/* ----------------------------------------------------------- tac --- */
/* Reads each file (or stdin) whole, collects the record boundaries and prints the records in
 * reverse. Default mode records own their trailing separator; -b records own their leading
 * separator, so the first record keeps none. Both match the reference tac byte for byte on
 * the round's corpus (see scripts/verify_replica_r30.sh). */

/* one stream in, reversed records out; returns 0 or 1 (the caller ORs the statuses) */
static int w4_tac_emit(FILE *f, const char *sep, size_t seplen, int before) {
    size_t n, total;
    char *all = w4_slurp(f, &n);
    total = n;
    all[total] = 0;
    /* the separator positions (forward scan); each record owns one separator: the one after
     * it by default, the one before it with -b */
    size_t nsep = 0;
    for (size_t p = 0; p + seplen <= total; ) {
        if (memcmp(all + p, sep, seplen) == 0) { nsep++; p += seplen; }
        else p++;
    }
    /* boundaries: after-mode b[k] = end of record k (its separator included);
     * before-mode  b[k] = start of record k (its separator included); the first record
     * before any separator is [0, s0) with no leading separator. */
    size_t *bounds = (size_t *)malloc((nsep + 4) * sizeof(size_t));
    if (!bounds) wu_die();
    int nb = 0;
    if (!before) {
        bounds[nb++] = 0;
        for (size_t p = 0; p + seplen <= total; ) {
            if (memcmp(all + p, sep, seplen) == 0) { bounds[nb++] = p + seplen; p += seplen; }
            else p++;
        }
        if (bounds[nb - 1] < total) bounds[nb++] = total; /* a last record without a sep */
    } else {
        /* before-mode: boundaries at the separator positions; the tail after the last
         * separator is the last record, and text before the first separator is the head
         * record with no leading separator (bounds[0] = 0) */
        size_t first = (size_t)-1;
        for (size_t p = 0; p + seplen <= total; ) {
            if (memcmp(all + p, sep, seplen) == 0) {
                if (first == (size_t)-1) first = p;
                bounds[nb++] = p;
                p += seplen;
            } else p++;
        }
        if (first == (size_t)-1) { bounds[nb++] = 0; }
        else if (first > 0) {
            memmove(bounds + 1, bounds, (size_t)nb * sizeof(size_t));
            bounds[0] = 0;
            nb++;
        }
        if (bounds[nb - 1] < total) bounds[nb++] = total;
    }
    /* print the records in reverse; zero-length slots (the -b head) emit nothing */
    for (int k = nb - 1; k > 0; k--) {
        size_t lo = bounds[k - 1], hi = bounds[k];
        if (hi > lo) fwrite(all + lo, 1, hi - lo, stdout);
    }
    if (nb > 0) {
        size_t hi = bounds[0];
        if (hi > 0) fwrite(all, 1, hi, stdout);
    }
    free(bounds);
    free(all);
    return 0;
}

int wu_tac(int argc, char **argv) {
    int before = 0, i = 1;
    const char *sep = "\n";
    size_t seplen = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        if (strcmp(a, "-b") == 0) { before = 1; continue; }
        if (strcmp(a, "-r") == 0) { fputs("tac: -r is not supported (regex separators are out of scope)\n", stderr); return 2; }
        if (a[1] == 's') {
            const char *s = a[2] ? a + 2 : NULL;
            if (!s && i + 1 < argc) s = argv[++i];
            if (!s || !*s) { fputs("tac: -s needs a separator string\n", stderr); return 2; }
            sep = s;
            seplen = strlen(s);
            continue;
        }
        fprintf(stderr, "tac: unknown flag %s\n", a);
        return 2;
    }
    int rc = 0;
    /* GNU tac reverses EACH file's records separately and emits file by file, so the
     * whole-buffer state lives inside the emit step */
    int any = (i < argc);
    for (int k = i; k < argc; k++) {
        FILE *f;
        if (strcmp(argv[k], "-") == 0) f = stdin;
        else {
            f = wu_open_read(argv[k]);
            if (!f) { wu_print_open_error("tac", argv[k]); rc = 1; continue; }
        }
        rc |= w4_tac_emit(f, sep, seplen, before);
        if (f != stdin) wu_close_read(f);
    }
    if (!any) rc |= w4_tac_emit(stdin, sep, seplen, before);
    return rc;
}

/* ------------------------------------------------------------ xargs --- */
/* Builds command lines from stdin items. Default splits on whitespace runs without quote
 * processing; -0 and -d C take exact items. -n N caps items per invocation, -I STR substitutes
 * per trimmed line, -r skips an empty run, -t traces to stderr. The default command is our own
 * echo applet (GNU defaults to /bin/echo). Child exits 1-125 map to 123 at the end; a child's
 * own 126/127 stops the run and is returned directly. */

/* the whitespace splitter (pure, pinned by tests): NUL-terminates each item in place, fills
 * items[0..cap-1], returns the item count */
int wu_xargs_split(char *buf, char **items, int cap) {
    int n = 0;
    char *p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        if (n < cap) items[n] = p;
        n++;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        if (*p) *p++ = 0;
    }
    return n;
}

/* converts the GetEnvironmentStringsW block into the CRT's expected array-of-pointers form
 * (the r28 env spawn passed the raw block — that is CreateProcess's format, not the CRT's;
 * fixed in wave 4). *arr points into *blk; free the strings block first, then the array. */
#ifdef _WIN32
static wchar_t **w4_env_arr(wchar_t **blk) {
    wchar_t *b = GetEnvironmentStringsW();
    if (!b) { *blk = NULL; return NULL; }
    *blk = b;
    int n = 0;
    for (const wchar_t *p = b; *p; p += wcslen(p) + 1) n++;
    wchar_t **arr = (wchar_t **)malloc((size_t)(n + 1) * sizeof(wchar_t *));
    if (!arr) { FreeEnvironmentStringsW(b); *blk = NULL; return NULL; }
    int k = 0;
    for (const wchar_t *p = b; *p; p += wcslen(p) + 1) arr[k++] = (wchar_t *)p;
    arr[n] = NULL;
    return arr;
}
#endif

static int w4_spawn(const char *cmd, char **argv, int nargs) {
    (void)nargs; /* the POSIX branch replaces the process and takes argv straight */
#ifdef _WIN32
    wchar_t *cmdw = wish_utf16(cmd);
    if (!cmdw) return 127;
    wchar_t **av = (wchar_t **)calloc((size_t)(nargs + 2), sizeof(wchar_t *));
    if (!av) { free(cmdw); return 126; }
    for (int k = 0; k < nargs; k++) av[k] = wish_utf16(argv[k]);
    wchar_t *blk = NULL;
    wchar_t **env = w4_env_arr(&blk);
    int rc;
    if (!env) rc = 126;
    else {
        intptr_t r = _wspawnvpe(_P_WAIT, cmdw, av, env);
        if (r < 0) {
            rc = (errno == ENOENT) ? 127 : 126;
            fprintf(stderr, "xargs: %s: %s\n", cmd, rc == 127 ? "command not found" : "cannot execute");
        } else rc = (int)r;
        FreeEnvironmentStringsW(blk);
        free(env);
    }
    free(cmdw);
    for (int k = 0; k < nargs; k++) free(av[k]);
    free(av);
    return rc;
#else
    pid_t pid = fork();
    if (pid < 0) { fprintf(stderr, "xargs: fork: %s\n", strerror(errno)); return 126; }
    if (pid == 0) {
        execvp(cmd, argv);
        fprintf(stderr, "xargs: %s: %s\n", cmd, errno == ENOENT ? "command not found" : strerror(errno));
        _exit(errno == ENOENT ? 127 : 126);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return 126;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return 125;
#endif
}

/* GNU -I substitution: every occurrence of STR in `s` becomes `item`; malloc'd */
static char *w4_ireplace(const char *s, const char *str, const char *item) {
    size_t sl = strlen(str), il = strlen(item);
    size_t hits = 0;
    for (const char *p = s; (p = strstr(p, str)) != NULL; p += sl) hits++;
    char *out = (char *)malloc(strlen(s) + hits * (il > sl ? il - sl : 0) + 1);
    if (!out) wu_die();
    char *w = out;
    const char *p = s;
    for (;;) {
        const char *h = strstr(p, str);
        if (!h) { strcpy(w, p); break; }
        memcpy(w, p, (size_t)(h - p));
        w += h - p;
        memcpy(w, item, il);
        w += il;
        p = h + sl;
    }
    return out;
}

int wu_xargs(int argc, char **argv) {
    int nul = 0, norun = 0, trace = 0;
    long per = -1;               /* -n N */
    const char *delim = NULL;    /* -d C */
    const char *istr = NULL;     /* -I STR */
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        if (strcmp(a, "-0") == 0) { nul = 1; delim = NULL; continue; }
        if (strcmp(a, "-r") == 0) { norun = 1; continue; }
        if (strcmp(a, "-t") == 0) { trace = 1; continue; }
        if (a[1] == 'n') {
            const char *v = a[2] ? a + 2 : NULL;
            if (!v && i + 1 < argc) v = argv[++i];
            if (!v || !*v || atol(v) < 1) { fputs("xargs: -n needs a positive number\n", stderr); return 2; }
            per = atol(v);
            istr = NULL; /* GNU: -n and -I are mutually exclusive */
            continue;
        }
        if (a[1] == 'd') {
            const char *v = a[2] ? a + 2 : NULL;
            if (!v && i + 1 < argc) v = argv[++i];
            if (!v || !*v) { fputs("xargs: -d needs a delimiter character\n", stderr); return 2; }
            if (v[1]) { fputs("xargs: -d takes one character\n", stderr); return 2; }
            delim = v;
            nul = 0;
            continue;
        }
        if (a[1] == 'I') {
            const char *v = a[2] ? a + 2 : NULL;
            if (!v && i + 1 < argc) v = argv[++i];
            if (!v || !*v) { fputs("xargs: -I needs a replace string\n", stderr); return 2; }
            istr = v;
            per = -1;
            continue;
        }
        fprintf(stderr, "xargs: unknown flag %s\n", a);
        return 2;
    }
    const char *cmd = i < argc ? argv[i] : NULL;
    int ninit = argc - i - (cmd ? 1 : 0);
    char **init = cmd ? argv + i + 1 : NULL;
    if (istr && ninit == 0) { fputs("xargs: -I needs initial arguments to substitute into\n", stderr); return 2; }

    /* collect stdin whole, then split per the mode; each item consumes at least one byte of
     * the buffer, so len + 2 slots can never overflow */
    size_t len;
    char *buf = w4_slurp(stdin, &len);
    int icap = (int)(len + 2);
    char **items = (char **)malloc((size_t)icap * sizeof(char *));
    if (!items) wu_die();
    int nitems = 0;
    if (nul) {
        /* exact NUL-separated items; the buffer carries them as embedded NULs */
        char *p = buf, *end = buf + len;
        while (p < end) {
            items[nitems++] = p;
            p += strlen(p) + 1;
        }
    } else if (delim) {
        /* exact single-character-separated items, newlines stay ordinary bytes */
        char *p = buf, *end = buf + len, *start = buf;
        while (p < end) {
            if (*p == delim[0]) {
                *p = 0;
                items[nitems++] = start;
                start = p + 1;
            }
            p++;
        }
        if (start < end) items[nitems++] = start;
    } else if (istr) {
        /* -I: one item per line, trimmed, blank lines skipped */
        char *p = buf;
        while (p <= buf + len) {
            char *nl = p < buf + len ? strchr(p, '\n') : NULL;
            size_t n = nl ? (size_t)(nl - p) : strlen(p);
            while (n > 0 && (p[0] == ' ' || p[0] == '\t' || p[0] == '\r')) { p++; n--; }
            while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t' || p[n - 1] == '\r')) n--;
            if (n > 0 && nitems < icap) { items[nitems] = w4_strdup_n(p, n); nitems++; }
            if (!nl) break;
            p = nl + 1;
        }
    } else {
        nitems = wu_xargs_split(buf, items, icap);
    }
    int owned = istr ? 1 : 0; /* -I items are strdup'd, the rest point into buf */

    int worst = 0, saw123 = 0;
    if (nitems == 0 && !norun) {
        /* GNU runs the command once with no items when input is empty and -r is absent;
         * the child's argv[0] must be the command name itself (execvp convention) */
        if (!cmd) { char *noargs[1]; noargs[0] = (char *)"echo"; wu_echo(1, noargs); }
        else {
            char **av = (char **)malloc((size_t)(ninit + 2) * sizeof(char *));
            if (!av) wu_die();
            av[0] = (char *)cmd;
            for (int j = 0; j < ninit; j++) av[1 + j] = init[j];
            av[ninit + 1] = NULL;
            int rc = w4_spawn(cmd, av, ninit + 1);
            free(av);
            if (rc == 126 || rc == 127) worst = rc;
            else if (rc > 0) saw123 = 1;
        }
    }
    if (istr && worst == 0) {
        /* the guard above rejects -I with no initial arguments, so cmd is non-NULL here */
        for (int k = 0; k < nitems; k++) {
            char **av = (char **)malloc((size_t)(ninit + 2) * sizeof(char *));
            if (!av) wu_die();
            av[0] = (char *)cmd;
            for (int j = 0; j < ninit; j++) av[1 + j] = w4_ireplace(init[j], istr, items[k]);
            if (trace) {
                for (int j = 0; j < ninit + 1; j++) fprintf(stderr, "%s%s", j ? " " : "", av[j]);
                fputc('\n', stderr);
            }
            int rc = w4_spawn(cmd, av, ninit + 1);
            for (int j = 1; j < ninit + 1; j++) free(av[j]); /* av[0] aliases cmd */
            free(av);
            if (rc == 126 || rc == 127) { worst = rc; break; }
            if (rc > 0) saw123 = 1;
        }
    } else if (worst == 0) {
        int at = 0;
        while (at < nitems) {
            int batch = per > 0 ? per : nitems - at;
            if (!cmd) {
                char **av = (char **)malloc((size_t)(batch + 2) * sizeof(char *));
                if (!av) wu_die();
                av[0] = (char *)"echo";
                for (int k = 0; k < batch; k++) av[1 + k] = items[at + k];
                wu_echo(batch + 1, av);
                free(av);
            } else {
                int na = ninit + batch + 1;
                char **av = (char **)malloc((size_t)(na + 1) * sizeof(char *));
                if (!av) wu_die();
                av[0] = (char *)cmd;
                int w = 1;
                for (int j = 0; j < ninit; j++) av[w++] = init[j];
                for (int k = 0; k < batch; k++) av[w++] = items[at + k];
                av[w] = NULL;
                if (trace) {
                    for (int j = 0; j < na; j++) fprintf(stderr, "%s%s", j ? " " : "", av[j]);
                    fputc('\n', stderr);
                }
                int rc = w4_spawn(cmd, av, na);
                free(av);
                if (rc == 126 || rc == 127) { worst = rc; break; }
                if (rc > 0) saw123 = 1;
            }
            at += batch;
        }
    }
    if (owned) for (int k = 0; k < nitems; k++) free(items[k]);
    free(items);
    free(buf);
    if (worst) return worst;
    if (saw123) return 123;
    return 0;
}
