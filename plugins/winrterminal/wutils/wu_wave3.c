/* wu_wave3.c — the wave-3 half of wutils (round 28): seq cut tr env which stat nl, plus the
 * pure helpers the wave-2 gap-fills and the unit harness share (wu_ranges_parse, wu_tr_build).
 *
 * Same story as waves past: the Windows side does its path and spawn work through wide APIs
 * with UTF-8 in and out via the shell's codec (wu.h includes windows.h inside its branch — the
 * r25 lesson), the POSIX branch mirrors everything so the host replica builds and tests the
 * same logic. Honest scope everywhere, printed in wutils' usage: seq speaks -w and -s (no -f
 * printf formats); cut's -b/-c are byte-based (a -c is not character-wise through UTF-8); tr
 * speaks literals, a-z ranges and \escapes with -d -s -c but no [:class:] and no [c*n] repeats
 * and rejects them rather than mis-reading; env prints or runs a command with -i -u and
 * NAME=VALUE; which walks PATH (-a lists every match); stat is a small -c subset (%n %s %F %a
 * %y %Y) with %a derived from the mode string; nl speaks -b a|t|n -w -s -v -i -n.
 */
#if !defined(_WIN32)
#define _GNU_SOURCE /* execvpe on the POSIX replica side */
#endif
#include "wu.h"
#include <ctype.h>
#include <errno.h>
#include <time.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

/* ----------------------------------------------------------- small helpers --- */

static char *w3_strdup(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) wu_die();
    memcpy(p, s, n + 1);
    return p;
}

static char *w3_strdup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) wu_die();
    memcpy(p, s, n);
    p[n] = 0;
    return p;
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
static int w3_read_streams(int argc, char **argv, const char *prog, LineBuf *b) {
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
        fclose(f);
    }
    return rc;
}

/* ------------------------------------------------------------ seq --- */
/* Honest scope: -w (zero-pad to the widest value) and -s SEP. Values that are plain integers
 * stay exact in long long arithmetic; anything else goes through doubles printed with %.10g
 * (GNU's plain output shape). No -f printf formats. */

static int w3_seq_is_int(const char *s, long long *out) {
    for (const char *p = s; *p; p++)
        if (*p == '.' || *p == 'e' || *p == 'E') return 0;
    char *end = NULL;
    double v = strtod(s, &end);
    if (end == s || *end) return 0;
    if (v < -9e15 || v > 9e15) return 0;
    long long i = (long long)v;
    if ((double)i != v) return 0;
    *out = i;
    return 1;
}

typedef struct SeqList { char **v; int n, cap; } SeqList;
static void seq_push(SeqList *l, const char *s) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 32;
        char **nv = (char **)realloc(l->v, (size_t)l->cap * sizeof(char *));
        if (!nv) wu_die();
        l->v = nv;
    }
    l->v[l->n++] = w3_strdup(s);
}

static void seq_print(SeqList *l, const char *sep, int pad) {
    if (l->n == 0) return; /* an empty range prints nothing at all, like GNU */
    size_t width = 0;
    if (pad) {
        for (int k = 0; k < l->n; k++) {
            size_t n = strlen(l->v[k]);
            if (n > width) width = n;
        }
    }
    StrBuf b = {NULL, 0, 0};
    for (int k = 0; k < l->n; k++) {
        if (k) sb_putn(&b, sep, strlen(sep));
        if (pad) {
            const char *digits = l->v[k];
            if (*digits == '-') { sb_putn(&b, "-", 1); digits++; }
            for (size_t n = strlen(digits); n < width; n++) sb_putn(&b, "0", 1);
            sb_putn(&b, digits, strlen(digits));
        } else {
            sb_putn(&b, l->v[k], strlen(l->v[k]));
        }
    }
    sb_putn(&b, "\n", 1);
    fwrite(b.s, 1, b.n, stdout);
    free(b.s);
}

int wu_seq(int argc, char **argv) {
    const char *sep = "\n";
    int pad = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1] || strcmp(a, "--") == 0) break;
        if (strcmp(a, "-w") == 0) { pad = 1; continue; }
        if (a[1] == 's') { /* -s SEP and -sSEP */
            if (a[2]) sep = a + 2;
            else {
                if (i + 1 >= argc) { fputs("seq: -s needs a separator\n", stderr); return 2; }
                sep = argv[++i];
            }
            continue;
        }
        fprintf(stderr, "seq: unknown flag %s\n", a);
        return 2;
    }
    int nops = argc - i;
    if (nops < 1 || nops > 3) { fputs("seq: usage: seq [-w] [-s SEP] [FIRST [STEP]] LAST\n", stderr); return 2; }
    for (int k = 0; k < nops; k++) {
        double probe;
        char *end = NULL;
        probe = strtod(argv[i + k], &end);
        if (end == argv[i + k] || *end) {
            fprintf(stderr, "seq: invalid floating point argument: '%s'\n", argv[i + k]);
            return 1;
        }
        (void)probe;
    }

    SeqList l = {NULL, 0, 0};
    long long fi = 1, st = 1, la = 0;
    int all_int = 1;
    for (int k = 0; k < nops; k++)
        if (!w3_seq_is_int(argv[i + k], &la)) all_int = 0;
    if (all_int) {
        if (nops == 1) la = strtoll(argv[i], NULL, 10);
        else if (nops == 2) { fi = strtoll(argv[i], NULL, 10); la = strtoll(argv[i + 1], NULL, 10); }
        else { fi = strtoll(argv[i], NULL, 10); st = strtoll(argv[i + 1], NULL, 10); la = strtoll(argv[i + 2], NULL, 10); }
        if (nops == 3 && st == 0) {
            fprintf(stderr, "seq: invalid Zero increment value: '%s'\n", argv[i + 1]);
            return 1;
        }
        long long count = 0;
        if (st > 0) {
            if (la >= fi) {
                long long span = la - fi;
                if (span < 0) { fputs("seq: range too wide for exact integers\n", stderr); return 1; }
                count = span / st + 1;
            }
        } else {
            if (fi >= la) {
                long long span = fi - la;
                if (span < 0) { fputs("seq: range too wide for exact integers\n", stderr); return 1; }
                count = span / (-st) + 1;
            }
        }
        char buf[32];
        for (long long k = 0; k < count; k++) {
            snprintf(buf, sizeof buf, "%lld", fi + k * st);
            seq_push(&l, buf);
        }
    } else {
        double fd = 1.0, sd = 1.0, ld = 0.0;
        if (nops == 1) ld = strtod(argv[i], NULL);
        else if (nops == 2) { fd = strtod(argv[i], NULL); ld = strtod(argv[i + 1], NULL); }
        else {
            fd = strtod(argv[i], NULL);
            sd = strtod(argv[i + 1], NULL);
            ld = strtod(argv[i + 2], NULL);
        }
        if (nops == 3 && sd == 0.0) {
            fprintf(stderr, "seq: invalid Zero increment value: '%s'\n", argv[i + 1]);
            return 1;
        }
        double cur = fd, prev = 0;
        char buf[40];
        int first = 1;
        for (;;) {
            if (sd > 0 ? cur > ld : cur < ld) break;
            if (!first && cur == prev) break; /* a step too small to advance ends the loop */
            snprintf(buf, sizeof buf, "%.10g", cur);
            seq_push(&l, buf);
            prev = cur;
            cur += sd;
            first = 0;
            if (l.n > 10000000) { fputs("seq: range too wide\n", stderr); return 1; }
        }
    }
    seq_print(&l, sep, pad);
    for (int k = 0; k < l.n; k++) free(l.v[k]);
    free(l.v);
    return 0;
}

/* ------------------------------------------------------------ cut --- */
/* Honest scope: -b/-c LIST (byte-based both — a -c is not character-wise through UTF-8),
 * -d DELIM (one byte), -f LIST, -s. Lists are 1-based N, N-, -M, N-M; output always comes in
 * ascending order like GNU's, whatever the list said. */

int wu_ranges_parse(const char *spec, WuRange **out) {
    *out = NULL;
    if (!*spec) return -1;
    int n = 1;
    for (const char *p = spec; *p; p++)
        if (*p == ',') n++;
    WuRange *r = (WuRange *)malloc((size_t)n * sizeof(WuRange));
    if (!r) wu_die();
    const char *p = spec;
    int k = 0;
    while (*p) {
        char *end = NULL;
        long lo, hi;
        if (*p >= '0' && *p <= '9') {
            lo = strtol(p, &end, 10);
            p = end;
            if (*p == '-') {
                p++;
                if (*p >= '0' && *p <= '9') { hi = strtol(p, &end, 10); p = end; }
                else hi = 0x7fffffffL;
            } else {
                hi = lo;
            }
        } else if (*p == '-') {
            p++;
            if (*p >= '0' && *p <= '9') { hi = strtol(p, &end, 10); p = end; }
            else { free(r); return -1; }
            lo = 1;
        } else {
            free(r);
            return -1;
        }
        if (lo < 1 || hi < lo) { free(r); return -1; }
        r[k].lo = lo;
        r[k].hi = hi;
        k++;
        if (*p == ',') p++;
        else if (*p) { free(r); return -1; }
    }
    /* sort by lo, then merge overlapping or adjacent ranges */
    for (int a = 1; a < k; a++) {
        WuRange t = r[a];
        int b = a - 1;
        while (b >= 0 && r[b].lo > t.lo) { r[b + 1] = r[b]; b--; }
        r[b + 1] = t;
    }
    int m = 0;
    for (int a = 1; a < k; a++) {
        if (r[a].lo <= r[m].hi + 1) {
            if (r[a].hi > r[m].hi) r[m].hi = r[a].hi;
        } else {
            r[++m] = r[a];
        }
    }
    *out = r;
    return m + 1;
}

static void cut_bytes(const char *line, const WuRange *r, int nr) {
    size_t len = strlen(line);
    for (int k = 0; k < nr; k++) {
        long lo = r[k].lo, hi = r[k].hi;
        if ((size_t)lo > len) break;
        size_t upto = (size_t)hi < len ? (size_t)hi : len;
        fwrite(line + lo - 1, 1, upto - (size_t)(lo - 1), stdout);
    }
    putchar('\n');
}

static void cut_fields(const char *line, char delim, const WuRange *r, int nr, int suppress) {
    if (!strchr(line, delim)) {
        if (!suppress) puts(line); /* no delimiter: the whole line, unless -s */
        return;
    }
    long fno = 1;
    const char *p = line;
    int k = 0, printed = 0;
    StrBuf b = {NULL, 0, 0};
    while (*p && k < nr) {
        const char *nxt = strchr(p, delim);
        size_t flen = nxt ? (size_t)(nxt - p) : strlen(p);
        if (fno >= r[k].lo && fno <= r[k].hi) {
            if (printed) sb_putn(&b, &delim, 1);
            sb_putn(&b, p, flen);
            printed = 1;
        }
        while (k < nr && fno > r[k].hi) k++; /* this range is behind us */
        if (k >= nr) break;
        fno++;
        if (!nxt) break;
        p = nxt + 1;
    }
    sb_putn(&b, "\n", 1);
    fwrite(b.s, 1, b.n, stdout);
    free(b.s);
}

int wu_cut(int argc, char **argv) {
    WuRange *r = NULL;
    int nr = 0, freer = 0;
    char delim = '\t';
    int suppress = 0, mode = 0; /* mode 1 = bytes, 2 = fields */
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        char which = 0;
        const char *val = NULL;
        if (strcmp(a, "-b") == 0 || strcmp(a, "-c") == 0 || strcmp(a, "-d") == 0 ||
            strcmp(a, "-f") == 0 || strcmp(a, "-s") == 0) {
            which = a[1];
        } else if ((a[1] == 'b' || a[1] == 'c' || a[1] == 'd' || a[1] == 'f') && a[2]) {
            which = a[1];
            val = a + 2;
        } else {
            for (const char *p = a + 1; *p; p++) {
                fprintf(stderr, "cut: unknown flag -%c\n", *p);
                return 2;
            }
            continue;
        }
        if (which == 's') { suppress = 1; continue; }
        if (!val) {
            if (i + 1 >= argc) { fprintf(stderr, "cut: -%c needs a value\n", which); return 2; }
            val = argv[++i];
        }
        if (which == 'd') {
            if (strlen(val) != 1) { fputs("cut: the delimiter must be a single character\n", stderr); return 1; }
            delim = val[0];
            continue;
        }
        if (mode && ((mode == 1) == (which == 'f'))) {
            fputs("cut: only one type of list may be specified\n", stderr);
            return 1;
        }
        WuRange *rr = NULL;
        int n = wu_ranges_parse(val, &rr);
        if (n < 0) { fprintf(stderr, "cut: invalid range: %s\n", val); return 1; }
        if (freer) free(r);
        r = rr;
        nr = n;
        freer = 1;
        mode = which == 'f' ? 2 : 1;
    }
    if (!mode) {
        fputs("cut: you must specify a list of bytes, characters, or fields\n", stderr);
        return 1;
    }
    LineBuf b;
    lb_init(&b);
    int rc = w3_read_streams(argc - i + 1, argv + i - 1, "cut", &b);
    for (int k = 0; k < b.n; k++) {
        if (mode == 1) cut_bytes(b.v[k], r, nr);
        else cut_fields(b.v[k], delim, r, nr, suppress);
    }
    if (freer) free(r);
    lb_free(&b);
    return rc;
}

/* ------------------------------------------------------------ tr --- */
/* Honest scope: literals, a-z ranges (raw endpoints), \n \t \r \a \b \f \v \\ and \NNN octal
 * escapes; -d deletes, -s squeezes, -c complements SET1. [:class:] and [c*n] repeats are
 * rejected with an honest error, never mis-read. Sets are byte sets. */

static int tr_esc(const char *s, int *used) {
    char c = s[1];
    *used = 2;
    switch (c) {
        case '\\': return '\\';
        case 'a': return '\a';
        case 'b': return '\b';
        case 'f': return '\f';
        case 'n': return '\n';
        case 'r': return '\r';
        case 't': return '\t';
        case 'v': return '\v';
        case '0': case '1': case '2': case '3':
        case '4': case '5': case '6': case '7': {
            int v = 0, d = 0;
            const char *p = s + 1;
            while (d < 3 && *p >= '0' && *p <= '7') { v = v * 8 + (*p - '0'); p++; d++; }
            *used = 1 + d;
            return v & 0xff;
        }
        default:
            return -1; /* unknown escapes are errors, like GNU */
    }
}

int wu_tr_build(const char *s, unsigned char present[256], unsigned char ordered[256], int *nordered) {
    memset(present, 0, 256);
    *nordered = 0;
    /* the two bracket forms GNU knows are not in the subset: reject them up front */
    for (const char *p = s; *p; p++) {
        if (p[0] == '[') {
            const char *close = strchr(p + 1, ']');
            if (!close) continue; /* an unclosed [ is a literal, like GNU's */
            if (p[1] == ':') return -2;
            for (const char *q = p + 1; q < close; q++)
                if (*q == '*') return -2;
        }
    }
    const char *p = s;
    while (*p) {
        int c, used = 0;
        if (*p == '\\' && p[1]) {
            c = tr_esc(p, &used);
            if (c < 0) return -1;
            p += used;
            /* an escape is never a range endpoint in this subset */
            if (!present[c & 0xff]) {
                present[c & 0xff] = 1;
                ordered[(*nordered)++] = (unsigned char)c;
            }
            continue;
        }
        if (p[1] == '-' && p[2] && p[2] != '\\') {
            int lo = (unsigned char)p[0], hi = (unsigned char)p[2];
            if (lo > hi) return -1;
            for (int b = lo; b <= hi; b++)
                if (!present[b]) { present[b] = 1; ordered[(*nordered)++] = (unsigned char)b; }
            p += 3;
            continue;
        }
        c = (unsigned char)*p++;
        if (!present[c]) { present[c] = 1; ordered[(*nordered)++] = (unsigned char)c; }
    }
    return 0;
}

int wu_tr(int argc, char **argv) {
    int del = 0, squeeze = 0, complement = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1] || strcmp(a, "--") == 0) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'd') del = 1;
            else if (*p == 's') squeeze = 1;
            else if (*p == 'c' || *p == 'C') complement = 1;
            else { fprintf(stderr, "tr: unknown flag -%c\n", *p); return 2; }
        }
    }
    int nops = argc - i;
    if (nops < 1) { fputs("tr: usage: tr [-cds] SET1 [SET2]\n", stderr); return 2; }
    if (!del && !squeeze && nops < 2) {
        fputs("tr: two sets are needed when translating\n", stderr);
        return 1;
    }
    if (del && !squeeze && nops > 1) { fputs("tr: extra operand\n", stderr); return 2; }

    static unsigned char p1[256], o1[256], p2[256], o2[256];
    int n1 = 0, n2 = 0;
    if (wu_tr_build(argv[i], p1, o1, &n1) != 0) {
        fputs("tr: bad set (unknown escape or reversed range)\n", stderr);
        return 1;
    }
    int have_set2 = 0;
    if (nops >= 2) {
        if (wu_tr_build(argv[i + 1], p2, o2, &n2) != 0) {
            fputs("tr: bad set (unknown escape or reversed range)\n", stderr);
            return 1;
        }
        have_set2 = 1;
    }
    if (n1 == 0) { fputs("tr: empty SET1\n", stderr); return 1; }
    if (have_set2 && !del && n2 == 0) { fputs("tr: empty SET2\n", stderr); return 1; }

    /* the effective SET1 after -c: the complement, in ascending byte order */
    unsigned char src[256];
    int nsrc = 0;
    if (complement) {
        for (int b = 0; b < 256; b++)
            if (!p1[b]) src[nsrc++] = (unsigned char)b;
    } else {
        memcpy(src, o1, (size_t)n1);
        nsrc = n1;
    }

    unsigned char delset[256], sqset[256], map[256];
    memset(delset, 0, sizeof delset);
    memset(sqset, 0, sizeof sqset);
    int translate = !del && have_set2;
    for (int b = 0; b < 256; b++) map[b] = (unsigned char)b;
    if (translate) {
        for (int k = 0; k < nsrc; k++) {
            int v = k < n2 ? o2[k] : o2[n2 - 1]; /* a short SET2 repeats its last char, like GNU */
            map[src[k]] = (unsigned char)v;
        }
    }
    if (del) {
        if (complement) { for (int b = 0; b < 256; b++) delset[b] = p1[b] ? 0 : 1; }
        else { for (int k = 0; k < n1; k++) delset[o1[k]] = 1; }
        if (have_set2 && squeeze) memcpy(sqset, p2, sizeof sqset);
    } else if (squeeze) {
        if (translate) memcpy(sqset, p2, sizeof sqset);
        else memcpy(sqset, p1, sizeof p1);
    }

    int last = -1;
    int c;
    while ((c = getchar()) != EOF) {
        unsigned char b = (unsigned char)c;
        if (del && delset[b]) continue;
        if (translate) b = map[b];
        if (squeeze && sqset[b] && b == last) continue;
        last = b;
        putchar(b);
    }
    return 0;
}

/* ------------------------------------------------------------ env --- */
/* Honest scope: with no command the environment prints; with a command it runs after applying
 * -i (empty base), -u NAME and NAME=VALUE tweaks. The merge itself is the pure wu_env_apply,
 * pinned by tests; each branch only owns the base snapshot and the spawn. */

int wu_env_apply(char *const *base, int nbase, int empty_base,
                 char *const *unsets, int nunsets, char *const *sets, int nsets,
                 char **out, int maxout) {
    int n = 0;
    if (!empty_base) {
        for (int k = 0; k < nbase && n < maxout; k++) out[n++] = w3_strdup(base[k]);
    }
    for (int k = 0; k < nunsets; k++) {
        size_t nl = strlen(unsets[k]);
        for (int j = 0; j < n; j++) {
            if (strncmp(out[j], unsets[k], nl) == 0 && out[j][nl] == '=') {
                free(out[j]);
                out[j] = out[--n];
                j--;
            }
        }
    }
    for (int k = 0; k < nsets && n < maxout; k++) {
        const char *eq = strchr(sets[k], '=');
        if (!eq || eq == sets[k]) continue;
        size_t nl = (size_t)(eq - sets[k]);
        int replaced = 0;
        for (int j = 0; j < n; j++) {
            if (strncmp(out[j], sets[k], nl) == 0 && out[j][nl] == '=') {
                free(out[j]);
                out[j] = w3_strdup(sets[k]);
                replaced = 1;
                break;
            }
        }
        if (!replaced) out[n++] = w3_strdup(sets[k]);
    }
    return n;
}

#ifdef _WIN32
static int w3_env_snapshot(char ***out) {
    wchar_t *blk = GetEnvironmentStringsW();
    if (!blk) { *out = NULL; return 0; }
    int cap = 32, n = 0;
    char **v = (char **)malloc((size_t)cap * sizeof(char *));
    if (!v) wu_die();
    for (const wchar_t *p = blk; *p; p += wcslen(p) + 1) {
        char *s = wish_utf8(p);
        if (!s) continue;
        if (n == cap) {
            cap *= 2;
            char **nv = (char **)realloc(v, (size_t)cap * sizeof(char *));
            if (!nv) wu_die();
            v = nv;
        }
        v[n++] = s;
    }
    FreeEnvironmentStringsW(blk);
    *out = v;
    return n;
}
#else
extern char **environ;
static int w3_env_snapshot(char ***out) {
    int n = 0;
    while (environ[n]) n++;
    char **v = (char **)malloc((size_t)(n > 0 ? n : 1) * sizeof(char *));
    if (!v) wu_die();
    for (int k = 0; k < n; k++) v[k] = environ[k];
    *out = v;
    return n;
}
#endif

int wu_env(int argc, char **argv) {
    int empty = 0, i = 1;
    char **unsets = (char **)calloc((size_t)(argc > 1 ? argc : 2), sizeof(char *));
    char **sets = (char **)calloc((size_t)(argc > 1 ? argc : 2), sizeof(char *));
    if (!unsets || !sets) wu_die();
    int nunsets = 0, nsets = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        if (a[1] == 'i' && !a[2]) { empty = 1; continue; }
        if (a[1] == 'u') {
            const char *name = a[2] ? a + 2 : NULL;
            if (!name && i + 1 < argc) name = argv[++i];
            if (!name) { fputs("env: -u needs a name\n", stderr); return 2; }
            if (strchr(name, '=')) { fputs("env: -u needs a name without =\n", stderr); return 2; }
            unsets[nunsets++] = (char *)name;
            continue;
        }
        fprintf(stderr, "env: unknown flag %s\n", a);
        return 2;
    }
    /* assignments first; the first non-assignment starts the command */
    int cmd_at = -1;
    for (int k = i; k < argc; k++) {
        const char *eq = strchr(argv[k], '=');
        if (eq && eq != argv[k]) sets[nsets++] = argv[k];
        else { cmd_at = k; break; }
    }

    char **base = NULL;
    int nbase = w3_env_snapshot(&base);
    int maxout = nbase + nsets + nunsets + 1;
    char **eff = (char **)malloc((size_t)(maxout > 0 ? maxout : 1) * sizeof(char *));
    if (!eff) wu_die();
    int neff = wu_env_apply(base, nbase, empty, unsets, nunsets, sets, nsets, eff, maxout);
    if (base) free(base);
    free(unsets);
    free(sets);

    if (cmd_at < 0 || cmd_at >= argc) {
        for (int k = 0; k < neff; k++) puts(eff[k]);
        for (int k = 0; k < neff; k++) free(eff[k]);
        free(eff);
        return 0;
    }
    const char *cmd = argv[cmd_at];
    int rc;
#ifdef _WIN32
    wchar_t *cmdw = wish_utf16(cmd);
    if (!cmdw) { rc = 127; }
    else {
        int na = argc - cmd_at + 1;
        wchar_t **av = (wchar_t **)calloc((size_t)na, sizeof(wchar_t *));
        if (!av) wu_die();
        for (int k = 0; k < na - 1; k++) av[k] = wish_utf16(argv[cmd_at + k]);
        av[na - 1] = NULL;
        /* the CRT's _wspawnvpe wants an array of pointers to environment strings (its own
         * format), not the CreateProcess-style sequential block — wave 3 passed the raw
         * block, which the child would have read as pointer garbage; wave 4 fixed it */
        wchar_t **envp = (wchar_t **)calloc((size_t)(neff + 1), sizeof(wchar_t *));
        if (!envp) wu_die();
        for (int k = 0; k < neff; k++) envp[k] = wish_utf16(eff[k]);
        envp[neff] = NULL;
        intptr_t r = _wspawnvpe(_P_WAIT, cmdw, av, envp);
        if (r < 0) fprintf(stderr, "env: %s: command not found\n", cmd);
        rc = r < 0 ? 127 : (int)r;
        free(cmdw);
        for (int k = 0; k < na; k++) free(av[k]);
        free(av);
        for (int k = 0; k < neff; k++) free(envp[k]);
        free(envp);
    }
#else
    char **envp = (char **)calloc((size_t)(neff + 1), sizeof(char *));
    if (!envp) wu_die();
    for (int k = 0; k < neff; k++) envp[k] = eff[k];
    execvpe(cmd, argv + cmd_at, envp);
    fprintf(stderr, "env: %s: %s\n", cmd, strerror(errno));
    rc = 127;
#endif
    for (int k = 0; k < neff; k++) free(eff[k]);
    free(eff);
    return rc;
}

/* ---------------------------------------------------------- which --- */
/* Honest scope: names are searched on PATH; -a lists every match instead of the first. A name
 * with a slash is tested as-is. Windows adds the .exe/.com/.bat/.cmd candidates when the name
 * carries no extension. An empty POSIX PATH entry is the current directory (a relative
 * candidate). Exit 0 only when every name was found. */

#ifdef _WIN32
static int w3_name_has_ext(const char *name) {
    const char *b = name;
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return strchr(b, '.') != NULL;
}
#endif

static int w3_executable(const char *path) {
#ifdef _WIN32
    if (wu_is_dir(path)) return 0;
    return wu_exists(path);
#else
    return access(path, X_OK) == 0;
#endif
}

/* tests one directory against one name; 1 when something matched (printed already) */
static int w3_print_matches(const char *dir, const char *name, int all) {
    char *cand[4];
    int nc = 0, found = 0;
    if (!*dir) {
        cand[nc++] = w3_strdup(name);
    } else {
#ifdef _WIN32
        if (w3_name_has_ext(name)) {
            cand[nc++] = wu_path_join(dir, name);
        } else {
            static const char *const exts[] = { ".exe", ".com", ".bat", ".cmd" };
            for (int e = 0; e < 4 && nc < 4; e++) {
                size_t n = strlen(name) + strlen(exts[e]) + 1;
                char *j = (char *)malloc(n);
                if (!j) wu_die();
                snprintf(j, n, "%s%s", name, exts[e]);
                cand[nc++] = wu_path_join(dir, j);
                free(j);
            }
        }
#else
        cand[nc++] = wu_path_join(dir, name);
#endif
    }
    for (int k = 0; k < nc; k++) {
        if (w3_executable(cand[k])) {
            puts(cand[k]);
            found = 1;
            if (!all) break;
        }
        free(cand[k]);
    }
    return found;
}

int wu_which(int argc, char **argv) {
    int all = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1] || strcmp(a, "--") == 0) break;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'a') all = 1;
            else { fprintf(stderr, "which: unknown flag -%c\n", *p); return 2; }
        }
    }
    if (i >= argc) { fputs("which: no command given\n", stderr); return 1; }
    const char *path = getenv("PATH");
    if (!path) path = "";
    int rc = 0;
    for (int k = i; k < argc; k++) {
        const char *name = argv[k];
        int found = 0;
        if (strchr(name, '/') || strchr(name, '\\')) {
            if (w3_executable(name)) { puts(name); found = 1; }
        } else {
            const char *p = path;
            for (;;) {
                const char *e = p;
                while (*e && *e != ':' && *e != ';') e++;
                char *dir = w3_strdup_n(p, (size_t)(e - p));
                found = w3_print_matches(dir, name, all);
                free(dir);
                if (found && !all) break;
                if (!*e) break;
                p = e + 1;
            }
        }
        if (!found) rc = 1;
    }
    return rc;
}

/* ------------------------------------------------------------ stat --- */
/* Honest scope: a compact default block, and -c with %n %s %F %a %y %Y (plus %% and \n \t).
 * %a comes from the mode string's triads (dirs 777, readonly 444, otherwise 666 here) — the
 * honest note is in the usage. */

static void w3_mtime_str(long long mtime, char *out, size_t n) {
    time_t t = (time_t)mtime;
    struct tm *tm = localtime(&t);
    if (!tm) { snprintf(out, n, "?"); return; }
    strftime(out, n, "%Y-%m-%d %H:%M:%S", tm);
}

static void w3_mode_octal(const char mode[11], char *out, size_t n) {
    int oct = 0;
    for (int t = 0; t < 3; t++) {
        int d = (mode[1 + t * 3] == 'r' ? 4 : 0) + (mode[2 + t * 3] == 'w' ? 2 : 0) +
                (mode[3 + t * 3] == 'x' ? 1 : 0);
        oct = oct * 10 + d;
    }
    snprintf(out, n, "%d", oct);
}

static void w3_stat_block(const char *name, const WuEnt *e) {
    char mode[11], tstr[64];
    wu_mode_str(e->isdir, e->readonly, mode);
    w3_mtime_str(e->mtime, tstr, sizeof tstr);
    printf("  File: %s\n", name);
    printf("  Size: %-16lld  Type: %s\n", e->size, e->isdir ? "directory" : "regular file");
    printf("Access: %-16s  Modify: %s\n", mode, tstr);
}

static void w3_stat_fmt(const char *fmt, const char *name, const WuEnt *e) {
    char mode[11], tstr[64], as[8];
    wu_mode_str(e->isdir, e->readonly, mode);
    w3_mtime_str(e->mtime, tstr, sizeof tstr);
    w3_mode_octal(mode, as, sizeof as);
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            if (*p == '\\' && p[1] == 'n') { putchar('\n'); p++; }
            else if (*p == '\\' && p[1] == 't') { putchar('\t'); p++; }
            else putchar(*p);
            continue;
        }
        switch (*++p) {
            case 'n': fputs(name, stdout); break;
            case 's': printf("%lld", e->size); break;
            case 'F': fputs(e->isdir ? "directory" : "regular file", stdout); break;
            case 'a': fputs(as, stdout); break;
            case 'y': fputs(tstr, stdout); break;
            case 'Y': printf("%lld", e->mtime); break;
            case '%': putchar('%'); break;
            case 0: putchar('%'); p--; break;
            default: putchar('%'); putchar(*p); break;
        }
    }
    putchar('\n');
}

int wu_stat(int argc, char **argv) {
    const char *fmt = NULL;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (a[1] == 'c') {
            fmt = a[2] ? a + 2 : NULL;
            if (!fmt) {
                if (i + 1 >= argc) { fputs("stat: -c needs a format\n", stderr); return 2; }
                fmt = argv[++i];
            }
            continue;
        }
        fprintf(stderr, "stat: unknown flag %s\n", a);
        return 2;
    }
    if (i >= argc) { fputs("stat: missing operand\n", stderr); return 1; }
    int rc = 0, printed = 0;
    for (int k = i; k < argc; k++) {
        WuEnt e;
        if (wu_stat_ent(argv[k], argv[k], &e)) {
            fprintf(stderr, "stat: %s: no such file\n", argv[k]);
            rc = 1;
            continue;
        }
        if (printed && !fmt) putchar('\n'); /* GNU separates blocks with a blank line */
        if (fmt) w3_stat_fmt(fmt, argv[k], &e);
        else w3_stat_block(argv[k], &e);
        printed = 1;
    }
    return rc;
}

/* ------------------------------------------------------------- nl --- */
/* Honest scope: -b a|t|n, -w N, -s SEP, -v N, -i N, -n ln|rn|rz. Non-numbered lines print the
 * number field as spaces, then the separator, then the line — GNU's shape. The number field is
 * capped at 32 columns here (an honest error says so). */

static int w3_parse_long(const char *v, long *out) {
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (end == v || *end) return 0;
    *out = n;
    return 1;
}

int wu_nl(int argc, char **argv) {
    char bstyle = 't', nfmt = 'r';
    long width = 6, start = 1, step = 1;
    const char *sep = "\t";
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        char k = 0;
        const char *val = NULL;
        if (a[1] == 'b' || a[1] == 'n' || a[1] == 'w' || a[1] == 's' || a[1] == 'v' || a[1] == 'i') {
            k = a[1];
            if (a[2]) val = a + 2;
        } else {
            fprintf(stderr, "nl: unknown flag %s\n", a);
            return 2;
        }
        if (!val) {
            if (i + 1 >= argc) { fprintf(stderr, "nl: -%c needs a value\n", k); return 2; }
            val = argv[++i];
        }
        if (k == 'b') {
            if ((val[0] != 'a' && val[0] != 't' && val[0] != 'n') || val[1]) {
                fputs("nl: -b needs a, t or n\n", stderr);
                return 2;
            }
            bstyle = val[0];
        } else if (k == 'n') {
            if (strcmp(val, "ln") == 0) nfmt = 'l';
            else if (strcmp(val, "rn") == 0) nfmt = 'r';
            else if (strcmp(val, "rz") == 0) nfmt = 'z';
            else { fputs("nl: -n needs ln, rn or rz\n", stderr); return 2; }
        } else {
            if (k == 's') { sep = val; continue; }
            long n;
            if (!w3_parse_long(val, &n)) { fprintf(stderr, "nl: -%c needs a number\n", k); return 2; }
            if (k == 'w') {
                if (n < 1 || n > 32) { fputs("nl: -w needs a width of 1..32\n", stderr); return 2; }
                width = n;
            } else if (k == 'v') start = n;
            else if (k == 'i') step = n;
        }
    }
    LineBuf b;
    lb_init(&b);
    int rc = w3_read_streams(argc - i + 1, argv + i - 1, "nl", &b);
    long num = start;
    char field[40];
    for (int k = 0; k < b.n; k++) {
        const char *line = b.v[k];
        int numbered = 0;
        if (bstyle == 'a') numbered = 1;
        else if (bstyle == 't') numbered = line[0] != 0;
        if (numbered) {
            if (nfmt == 'r') snprintf(field, sizeof field, "%*ld", (int)width, num);
            else if (nfmt == 'l') snprintf(field, sizeof field, "%-*ld", (int)width, num);
            else snprintf(field, sizeof field, "%0*ld", (int)width, num);
            num += step;
            fputs(field, stdout);
            fputs(sep, stdout);
        } else {
            /* GNU pads the whole prefix with spaces — the number field plus the
             * separator's width, not the separator itself */
            snprintf(field, sizeof field, "%*s", (int)(width + strlen(sep)), "");
            fputs(field, stdout);
        }
        puts(line);
    }
    lb_free(&b);
    return rc;
}
