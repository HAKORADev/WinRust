/* wu_text.c — the text half of wave 1: cat, echo, head, tail, wc, grep.
 *
 * Streams are byte streams through the CRT (cat stays binary); paths handed to fopen go
 * through the same UTF-8 -> wide conversion the rest of wutils uses on Windows. grep ships a
 * regex subset with a small backtracker — the honest scope is printed in its usage and pinned
 * by the unit tests. */
#include "wu.h"
#include <ctype.h>

#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#endif

void wu_die(void) { fputs("wutils: out of memory\n", stderr); exit(2); }

/* --------------------------------------------------------------- shared streams --- */

/* Opens a UTF-8 path for reading; "-" means stdin. NULL on failure (caller prints). */
FILE *wu_open_read(const char *path) {
    if (strcmp(path, "-") == 0) return stdin;
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return NULL;
    FILE *f = _wfopen(w, L"rb");
    free(w);
    return f;
#else
    return fopen(path, "rb");
#endif
}

void wu_close_read(FILE *f) { if (f && f != stdin) fclose(f); }

void wu_print_open_error(const char *prog, const char *path) {
    fprintf(stderr, "%s: %s: cannot open\n", prog, path);
}

/* ASCII-tolerant case-insensitive substring */
static const char *strcasestr_fallback(const char *hay, const char *needle) {
    if (!*needle) return hay;
    for (const char *h = hay; *h; h++) {
        const char *a = h, *b = needle;
        while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
        if (!*b) return h;
    }
    return NULL;
}

/* reads one '\n'-terminated line into a growable buffer; the '\n' is kept so byte counts stay
 * exact for wc. Returns 0 at EOF with nothing read; the buffer persists across calls.
 * Public since wave 2 — sort, uniq, sed and tee walk the same streams. */
int wu_read_line(FILE *f, char **out, size_t *cap) {
    if (!*out) {
        *cap = 256;
        *out = (char *)malloc(*cap);
        if (!*out) wu_die();
    }
    size_t n = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > *cap) {
            *cap *= 2;
            char *p = (char *)realloc(*out, *cap);
            if (!p) wu_die();
            *out = p;
        }
        (*out)[n++] = (char)c;
        if (c == '\n') break;
    }
    (*out)[n] = 0;
    return n > 0;
}

/* ------------------------------------------------------------------------ cat --- */

int wu_cat(int argc, char **argv) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    int rc = 0;
    char buf[65536];
    if (argc < 2) { /* GNU cat with no operand reads stdin */
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, stdin)) > 0) fwrite(buf, 1, n, stdout);
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        FILE *f = wu_open_read(argv[i]); /* "-" is stdin by the same rule */
        if (!f) { wu_print_open_error("cat", argv[i]); rc = 1; continue; }
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) fwrite(buf, 1, n, stdout);
        if (ferror(f)) { fprintf(stderr, "cat: %s: read error\n", argv[i]); rc = 1; }
        wu_close_read(f);
    }
    return rc;
}

/* ----------------------------------------------------------------------- echo --- */

/* -n drops the newline, -e interprets the usual escapes; flags must come first, like GNU. */
static void echo_write(const char *s, int esc) {
    if (!esc) { fputs(s, stdout); return; }
    for (const char *p = s; *p; p++) {
        if (*p != '\\') { fputc(*p, stdout); continue; }
        p++;
        switch (*p) {
            case 'n': fputc('\n', stdout); break;
            case 't': fputc('\t', stdout); break;
            case 'r': fputc('\r', stdout); break;
            case 'a': fputc('\a', stdout); break;
            case 'b': fputc('\b', stdout); break;
            case 'f': fputc('\f', stdout); break;
            case 'v': fputc('\v', stdout); break;
            case '\\': fputc('\\', stdout); break;
            case '0': { /* \0NNN octal, GNU style */
                int v = 0, d = 0;
                while (d < 3 && p[1] >= '0' && p[1] <= '7') { v = v * 8 + (p[1] - '0'); p++; d++; }
                fputc(v, stdout);
                break;
            }
            case 0: fputc('\\', stdout); p--; break; /* trailing backslash prints itself */
            default: fputc('\\', stdout); fputc(*p, stdout); break;
        }
    }
}

int wu_echo(int argc, char **argv) {
    int newline = 1, esc = 0, i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1]) {
        if (strcmp(argv[i], "-n") == 0) { newline = 0; i++; continue; }
        if (strcmp(argv[i], "-e") == 0) { esc = 1; i++; continue; }
        if (strcmp(argv[i], "-ne") == 0 || strcmp(argv[i], "-en") == 0) { newline = 0; esc = 1; i++; continue; }
        break;
    }
    int sep = 0;
    for (; i < argc; i++) {
        if (sep) fputc(' ', stdout);
        sep = 1;
        echo_write(argv[i], esc);
    }
    if (newline) fputc('\n', stdout);
    return 0;
}

/* ----------------------------------------------------------------------- head --- */

static long head_stream(FILE *f, long n) {
    char *line = NULL;
    size_t cap = 0;
    long k = 0;
    while (k < n && wu_read_line(f, &line, &cap)) { fputs(line, stdout); k++; }
    free(line);
    return k;
}

/* head -c N: exactly N bytes, in chunks */
static void head_bytes(FILE *f, long n) {
    char buf[65536];
    while (n > 0) {
        size_t want = n < (long)sizeof buf ? (size_t)n : sizeof buf;
        size_t got = fread(buf, 1, want, f);
        if (!got) break;
        fwrite(buf, 1, got, stdout);
        n -= (long)got;
    }
}

/* parses the leading count options; returns the new i or -1 on a malformed flag.
 * *n is the line count, *bytes the byte count (-1 when -c was not given). */
static int count_opt(int argc, char **argv, const char *prog, long *n, long *bytes) {
    int i = 1;
    *n = 10;
    *bytes = -1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "-n") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0] || argv[i + 1][0] == '-') {
                fprintf(stderr, "%s: -n needs a number\n", prog);
                return -1;
            }
            *n = atol(argv[++i]);
            *bytes = -1;
        } else if (a[1] == 'n' && a[2]) {
            *n = atol(a + 2);
            *bytes = -1;
        } else if (strcmp(a, "-c") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0] || argv[i + 1][0] == '-') {
                fprintf(stderr, "%s: -c needs a number of bytes\n", prog);
                return -1;
            }
            *bytes = atol(argv[++i]);
        } else if (a[1] == 'c' && a[2]) {
            *bytes = atol(a + 2);
        } else if (a[1] >= '0' && a[1] <= '9') { /* GNU's head -5 form */
            *n = atol(a + 1);
            *bytes = -1;
        } else break;
    }
    if (*n < 0) *n = 0;
    if (*bytes < 0 && *bytes != -1) *bytes = 0;
    return i;
}

int wu_head(int argc, char **argv) {
    long n, bytes;
    int i = count_opt(argc, argv, "head", &n, &bytes);
    if (i < 0) return 2;
    int files = argc - i;
    if (files == 0) {
        if (bytes >= 0) head_bytes(stdin, bytes); else head_stream(stdin, n);
        return 0;
    }
    int rc = 0;
    for (int k = i; k < argc; k++) {
        if (files > 1) printf("%s==> %s <==\n", k > i ? "\n" : "", argv[k]);
        FILE *f = wu_open_read(argv[k]);
        if (!f) { wu_print_open_error("head", argv[k]); rc = 1; continue; }
        if (bytes >= 0) head_bytes(f, bytes); else head_stream(f, n);
        wu_close_read(f);
    }
    return rc;
}

/* ----------------------------------------------------------------------- tail --- */

/* prints the last n lines via a ring buffer of line copies */
static long tail_stream(FILE *f, long n) {
    if (n <= 0) { /* still read to EOF so a pipe behaves, but print nothing */
        char *line = NULL; size_t cap = 0;
        while (wu_read_line(f, &line, &cap)) { if (n > 0) fputs(line, stdout); }
        free(line);
        return 0;
    }
    char **ring = (char **)calloc((size_t)n, sizeof(char *));
    if (!ring) wu_die();
    long count = 0, at = 0;
    char *line = NULL;
    size_t cap = 0;
    while (wu_read_line(f, &line, &cap)) {
        free(ring[at]);
        ring[at] = line;
        line = NULL; cap = 0;
        at = (at + 1) % n;
        count++;
    }
    free(line);
    long start = count < n ? 0 : at; /* at is the oldest slot once the buffer wrapped */
    long show = count < n ? count : n;
    for (long k = 0; k < show; k++) fputs(ring[(start + k) % n], stdout);
    for (long k = 0; k < n; k++) free(ring[k]);
    free(ring);
    return show;
}

/* tail -c N: the last N bytes (the whole stream is buffered; honest for terminal use) */
static void tail_bytes(FILE *f, long n) {
    size_t cap = 65536, len = 0;
    char *all = (char *)malloc(cap);
    if (!all) wu_die();
    size_t got;
    while ((got = fread(all + len, 1, cap - len, f)) > 0) {
        len += got;
        if (len == cap) { cap *= 2; char *p = (char *)realloc(all, cap); if (!p) wu_die(); all = p; }
    }
    if (n > 0 && (size_t)n < len) fwrite(all + len - (size_t)n, 1, (size_t)n, stdout);
    else fwrite(all, 1, len, stdout);
    free(all);
}

int wu_tail(int argc, char **argv) {
    long n, bytes;
    int i = count_opt(argc, argv, "tail", &n, &bytes);
    if (i < 0) return 2;
    int files = argc - i;
    if (files == 0) {
        if (bytes >= 0) tail_bytes(stdin, bytes); else tail_stream(stdin, n);
        return 0;
    }
    int rc = 0;
    for (int k = i; k < argc; k++) {
        if (files > 1) printf("%s==> %s <==\n", k > i ? "\n" : "", argv[k]);
        FILE *f = wu_open_read(argv[k]);
        if (!f) { wu_print_open_error("tail", argv[k]); rc = 1; continue; }
        if (bytes >= 0) tail_bytes(f, bytes); else tail_stream(f, n);
        wu_close_read(f);
    }
    return rc;
}

/* ------------------------------------------------------------------------- wc --- */

static void wc_one(FILE *f, long long *l, long long *w, long long *b) {
    long long lines = 0, words = 0, bytes = 0;
    int inword = 0, c;
    while ((c = fgetc(f)) != EOF) {
        bytes++;
        if (c == '\n') lines++;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v') inword = 0;
        else if (!inword) { inword = 1; words++; }
    }
    *l = lines; *w = words; *b = bytes;
}

static void wc_print(long long l, long long w, long long b, int fl, int fw, int fb, const char *name, int with_name) {
    if (fl) printf("%7lld ", l);
    if (fw) printf("%7lld ", w);
    if (fb) printf("%7lld ", b);
    if (with_name && name) printf("%s", name);
    printf("\n");
}

int wu_wc(int argc, char **argv) {
    int fl = 0, fw = 0, fb = 0, i = 1;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) fl = 1;
        else if (strcmp(argv[i], "-w") == 0) fw = 1;
        else if (strcmp(argv[i], "-c") == 0) fb = 1;
        else break;
    }
    if (!fl && !fw && !fb) { fl = fw = fb = 1; } /* no flags: GNU's all three columns */
    int files = argc - i;
    long long tl = 0, tw = 0, tb = 0;
    int rc = 0;
    for (int k = i; k < argc; k++) {
        long long l, w, b;
        if (strcmp(argv[k], "-") == 0) { wc_one(stdin, &l, &w, &b); }
        else {
            FILE *f = wu_open_read(argv[k]);
            if (!f) { wu_print_open_error("wc", argv[k]); rc = 1; continue; }
            wc_one(f, &l, &w, &b);
            fclose(f);
        }
        wc_print(l, w, b, fl, fw, fb, argv[k], 1);
        tl += l; tw += w; tb += b;
    }
    if (files == 0) { wc_one(stdin, &tl, &tw, &tb); wc_print(tl, tw, tb, fl, fw, fb, NULL, 0); }
    else if (files > 1) wc_print(tl, tw, tb, fl, fw, fb, "total", 1);
    return rc;
}

/* ----------------------------------------------------------------------- grep --- */
/* Pattern subset: literal, ., * (on a literal/. /[class]), ^ and $ anchors, [class] with
 * ranges, negation and a literal ] as the first member, \x escapes; -E adds top-level |
 * alternation, + ? postfix and {m} {m,} {m,n} braces. -F is plain substring text. */

enum { RX_LIT, RX_ANY, RX_CLASS, RX_BOL, RX_EOL };
typedef struct RxNode {
    int type;
    int ch;                /* RX_LIT */
    int min, max;          /* repetition bounds; max < 0 means unbounded */
    unsigned char set[32]; /* RX_CLASS bitmap, 256 bits */
    int negate;
} RxNode;

#define RX_MAXNODES 256
typedef struct Rx { RxNode n[RX_MAXNODES]; int len; } Rx;

static int rx_add_atom(Rx *r, int type, int ch, int negate, const unsigned char *set) {
    if (r->len >= RX_MAXNODES) return -1;
    RxNode *n = &r->n[r->len++];
    n->type = type; n->ch = ch; n->min = 1; n->max = 1; n->negate = negate;
    if (set) memcpy(n->set, set, 32);
    return 0;
}

/* parses one [...] class; p points at the char after '['; returns the char after ']' or NULL */
static const char *rx_parse_class(const char *p, unsigned char *set, int *negate) {
    memset(set, 0, 32);
    *negate = 0;
    if (*p == '^' || *p == '!') { *negate = 1; p++; }
    int first = 1;
    for (; *p; first = 0) {
        if (*p == ']' && !first) return p + 1;
        int lo;
        if (*p == '\\' && p[1]) { p++; lo = (unsigned char)*p++; }
        else lo = (unsigned char)*p++;
        if (*p == '-' && p[1] && p[1] != ']') {
            p++;
            int hi;
            if (*p == '\\' && p[1]) { p++; hi = (unsigned char)*p++; }
            else hi = (unsigned char)*p++;
            if (hi < lo) return NULL;
            for (int c = lo; c <= hi; c++) set[c >> 3] |= (unsigned char)(1 << (c & 7));
        } else {
            set[lo >> 3] |= (unsigned char)(1 << (lo & 7));
        }
    }
    return NULL; /* ran off the end: unmatched [ */
}

/* compiles one alternation branch (no top-level | here); -1 on a malformed pattern */
static int rx_compile_branch(Rx *r, const char *pat, int ere) {
    r->len = 0;
    const char *p = pat;
    while (*p) {
        if (r->len >= RX_MAXNODES - 1) return -1;
        if (*p == '*' || (ere && (*p == '+' || *p == '?'))) return -1; /* nothing to repeat */
        if (ere && (*p == '(' || *p == ')')) return -1; /* no ( ) grouping in the wave-1 subset */
        if (*p == '^') {
            if (r->len != 0) return -1; /* ^ only anchors the whole branch, like GNU BRE */
            if (rx_add_atom(r, RX_BOL, 0, 0, NULL)) return -1;
            p++;
            continue;
        }
        if (*p == '$') {
            if (p[1]) return -1; /* $ only anchors the end */
            if (rx_add_atom(r, RX_EOL, 0, 0, NULL)) return -1;
            p++;
            continue;
        }
        if (*p == '.') {
            if (rx_add_atom(r, RX_ANY, 0, 0, NULL)) return -1;
            p++;
        } else if (*p == '[') {
            unsigned char set[32];
            int neg;
            const char *q = rx_parse_class(p + 1, set, &neg);
            if (!q) return -1;
            if (rx_add_atom(r, RX_CLASS, 0, neg, set)) return -1;
            p = q;
        } else if (*p == '\\') {
            if (!p[1]) return -1; /* a trailing backslash is malformed, like GNU grep */
            if (rx_add_atom(r, RX_LIT, (unsigned char)p[1], 0, NULL)) return -1;
            p += 2;
        } else {
            if (rx_add_atom(r, RX_LIT, (unsigned char)*p, 0, NULL)) return -1;
            p++;
        }
        /* postfix operators on the atom just added */
        RxNode *last = &r->n[r->len - 1];
        if (*p == '*') { last->min = 0; last->max = -1; p++; }
        else if (ere && *p == '+') { last->min = 1; last->max = -1; p++; }
        else if (ere && *p == '?') { last->min = 0; last->max = 1; p++; }
        else if (ere && *p == '{') {
            long m = 0, mx = -2; /* -2: no upper bound given yet */
            int digits = 0, comma = 0;
            p++;
            while (*p >= '0' && *p <= '9') { m = m * 10 + (*p - '0'); p++; digits = 1; }
            if (*p == ',') { comma = 1; p++; mx = -1; /* {m,} is unbounded */
                while (*p >= '0' && *p <= '9') { if (mx < 0) mx = 0; mx = mx * 10 + (*p - '0'); p++; }
            }
            if (*p != '}' || !digits || (mx >= 0 && mx < m)) return -1;
            (void)comma;
            p++;
            last->min = (int)m;
            last->max = (mx == -2) ? (int)m : (int)mx;
        }
        if (last->max >= 0 && last->max < last->min) return -1;
    }
    return 0;
}

static int rx_char_ok(const RxNode *nd, unsigned char c, int icase) {
    if (nd->type == RX_LIT) {
        if (icase) return tolower(c) == tolower((unsigned char)nd->ch);
        return c == (unsigned char)nd->ch;
    }
    if (nd->type == RX_ANY) return c != '\n';
    /* RX_CLASS: fold the other case into membership, then negate, so [^a] under -i
     * rejects both a and A */
    int in = !!(nd->set[c >> 3] & (1 << (c & 7)));
    if (icase) {
        unsigned char o = (unsigned char)(isupper(c) ? tolower(c) : toupper(c));
        if (o != c) in = in || !!(nd->set[o >> 3] & (1 << (o & 7)));
    }
    return nd->negate ? !in : in;
}

/* backtracking match of nodes[0..hi) against s starting at k; returns the end offset of the
 * first way to consume all nodes, or -1. Greedy on the repetition, then backs off. */
static long rx_run(const RxNode *nodes, int hi, const char *s, long k, int icase, int depth) {
    if (depth > 512) return -1; /* runaway backtracking on pathological patterns */
    long i = k;
    for (int j = 0; j < hi; j++) {
        const RxNode *nd = &nodes[j];
        if (nd->type == RX_BOL) { if (i != 0) return -1; continue; }
        if (nd->type == RX_EOL) { if (s[i] != 0) return -1; continue; }
        long maxrep = nd->max < 0 ? (1L << 30) : nd->max;
        long used = 0;
        while (used < maxrep && s[i + used] && rx_char_ok(nd, (unsigned char)s[i + used], icase)) used++;
        if (used < nd->min) return -1;
        for (long c = used; c >= nd->min; c--) {
            long r = rx_run(nd + 1, hi - j - 1, s, i + c, icase, depth + 1);
            if (r >= 0) return r;
        }
        return -1;
    }
    return i;
}

/* the shared engine under wu_rx_match_ex / wu_rx_search_ex / the -w matcher: tries the top-
 * level | branches in order (| inside [...] never splits), then the whole pattern; at every
 * offset >= from it anchors one attempt and reports where it ended. Returns 1 with the match
 * offsets, 0 without, -1 on a malformed pattern. */
static int rx_engine(const char *pat, const char *s, long from, int icase, int ere,
                     long *mstart, long *mend) {
    while (ere) { /* top-level alternation: try each | branch; | inside [...] never splits */
        const char *p = pat;
        int inclass = 0, found = 0;
        while (*p) {
            if (*p == '[') inclass = 1;
            else if (*p == ']') inclass = 0;
            else if (*p == '\\' && p[1]) p++;
            else if (*p == '|' && !inclass) { found = 1; break; }
            p++;
        }
        if (!found) break;
        size_t n = (size_t)(p - pat);
        if (n >= 512) return -1;
        char branch[512];
        memcpy(branch, pat, n); branch[n] = 0;
        Rx r;
        if (rx_compile_branch(&r, branch, ere) < 0) return -1;
        for (long k = from; ; k++) {
            long e = rx_run(r.n, r.len, s, k, icase, 0);
            if (e >= 0) { if (mstart) *mstart = k; if (mend) *mend = e; return 1; }
            if (!s[k]) break;
        }
        pat = p + 1; /* the rest becomes the next branch (and may split again) */
    }
    Rx r;
    if (rx_compile_branch(&r, pat, ere) < 0) return -1;
    for (long k = from; ; k++) {
        long e = rx_run(r.n, r.len, s, k, icase, 0);
        if (e >= 0) { if (mstart) *mstart = k; if (mend) *mend = e; return 1; }
        if (!s[k]) break;
    }
    return 0;
}

int wu_rx_match_ex(const char *pat, const char *s, int icase, int ere) {
    if (!pat) return -1;
    return rx_engine(pat, s, 0, icase, ere, NULL, NULL);
}

int wu_rx_search_ex(const char *pat, const char *s, long from, int icase, int ere,
                    long *mstart, long *mend) {
    if (!pat) return -1;
    if (from < 0) from = 0;
    return rx_engine(pat, s, from, icase, ere, mstart, mend);
}

/* ASCII word char for -w */
static int rx_word(unsigned char c) {
    return isalnum(c) || c == '_';
}

int wu_rx_word_match_ex(const char *pat, const char *s, int icase, int ere) {
    if (!pat) return -1;
    for (long k = 0; ; k++) {
        long ms, me;
        int r = rx_engine(pat, s, k, icase, ere, &ms, &me);
        if (r < 0) return -1;
        if (r == 1) {
            int before_ok = (ms == 0) || !rx_word((unsigned char)s[ms - 1]);
            int after_ok = !rx_word((unsigned char)s[me]);
            if (before_ok && after_ok) return 1;
        }
        if (!s[k]) break;
    }
    return 0;
}

int wu_rx_match(const char *pat, const char *s) { return wu_rx_match_ex(pat, s, 0, 0); }

typedef struct GrepOpt {
    int icase, invert, lineno, count, quiet, lflag, ere, fixed;
    int word; /* -w: the match must start and end on word boundaries */
    int prefix; /* filename prefix, automatic with more than one file */
} GrepOpt;

/* -F with -w: word-bounded substring hits */
static int fixed_word_hit(const char *hay, const char *needle, int icase) {
    size_t nl = strlen(needle);
    if (!nl) return 1;
    for (const char *h = hay; *h; h++) {
        const char *at = icase ? strcasestr_fallback(h, needle) : strstr(h, needle);
        if (!at) return 0;
        size_t off = (size_t)(at - hay);
        long end = (long)off + (long)nl;
        int before_ok = (off == 0) || !rx_word((unsigned char)hay[off - 1]);
        int after_ok = !rx_word((unsigned char)hay[end]); /* hay[end] is NUL at the string end */
        if (before_ok && after_ok) return 1;
        h = at; /* keep scanning from this occurrence */
    }
    return 0;
}

static int grep_stream(const char *path, FILE *f, const char *pat, const GrepOpt *o, long long *hits) {
    char *line = NULL;
    size_t cap = 0;
    long long lineno = 0, nhit = 0;
    while (wu_read_line(f, &line, &cap)) {
        lineno++;
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[n - 1] = 0;
        int m;
        if (o->fixed) {
            m = o->word
                ? fixed_word_hit(line, pat, o->icase)
                : (o->icase ? strcasestr_fallback(line, pat) != NULL : strstr(line, pat) != NULL);
        } else {
            m = o->word ? wu_rx_word_match_ex(pat, line, o->icase, o->ere)
                        : wu_rx_match_ex(pat, line, o->icase, o->ere);
            if (m < 0) { free(line); return -1; }
            m = (m == 1);
        }
        if (m != o->invert) {
            nhit++;
            if (!o->count && !o->quiet && !o->lflag) {
                if (o->prefix) printf("%s:", path);
                if (o->lineno) printf("%lld:", lineno);
                puts(line);
            }
        }
    }
    free(line);
    *hits = nhit;
    return 0;
}

int wu_grep(int argc, char **argv) {
    GrepOpt o = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    int nopfx = 0;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1] || strcmp(a, "-") == 0) break;
        for (const char *p = a + 1; *p; p++) {
            switch (*p) {
                case 'i': o.icase = 1; break;
                case 'v': o.invert = 1; break;
                case 'n': o.lineno = 1; break;
                case 'c': o.count = 1; break;
                case 'q': o.quiet = 1; break;
                case 'l': o.lflag = 1; break;
                case 'w': o.word = 1; break;
                case 'H': break; /* the filename prefix is already the default with files */
                case 'h': nopfx = 1; break;
                case 'E': o.ere = 1; break;
                case 'F': o.fixed = 1; break;
                default:
                    fprintf(stderr, "grep: unknown flag -%c\n", *p);
                    return 2;
            }
        }
    }
    if (o.fixed) o.ere = 0;
    if (i >= argc) { fputs("grep: no pattern\n", stderr); return 2; }
    const char *pat = argv[i++];
    if (!o.fixed && wu_rx_match_ex(pat, "", o.icase, o.ere) < 0) {
        fputs("grep: bad pattern (see the subset in wutils' usage)\n", stderr);
        return 2;
    }
    int files = argc - i;
    o.prefix = files > 1 && !nopfx;
    int rc = 0, matched_any = 0;
    for (int k = i; k < argc; k++) {
        FILE *f = wu_open_read(argv[k]);
        if (!f) { wu_print_open_error("grep", argv[k]); rc = 2; continue; }
        long long hits;
        if (grep_stream(argv[k], f, pat, &o, &hits) < 0) { fclose(f); fputs("grep: bad pattern\n", stderr); return 2; }
        wu_close_read(f);
        if (o.count) printf("%lld\n", hits);
        if (o.lflag && hits > 0) puts(argv[k]);
        if (hits > 0) matched_any = 1;
    }
    if (files == 0) {
        long long hits;
        if (grep_stream("stdin", stdin, pat, &o, &hits) < 0) { fputs("grep: bad pattern\n", stderr); return 2; }
        if (o.count) printf("%lld\n", hits);
        if (hits > 0) matched_any = 1;
    }
    if (rc) return rc;
    return matched_any ? 0 : 1;
}
