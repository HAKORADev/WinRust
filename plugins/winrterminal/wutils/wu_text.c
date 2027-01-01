/* wu_text.c — the text half of wave 1: cat, echo, head, tail, wc, grep.
 *
 * Streams are byte streams through the CRT (cat stays binary); paths handed to fopen go
 * through the same UTF-8 -> wide conversion the rest of wutils uses on Windows. grep ships a
 * regex subset with a small backtracker — the honest scope is printed in its usage and pinned
 * by the unit tests. */
#include "wu.h"
#include <ctype.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>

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

/* parses the count options with GNU's permutation: flags are honoured wherever they appear
 * and the operand indices land in ops[0..*nops-1] in order. *n is the line count, *bytes the
 * byte count (-1 when -c was not given). Returns -1 on a malformed flag. "--" ends the
 * flags; everything after it is an operand even when dash-like. */
static int count_opt(int argc, char **argv, const char *prog, long *n, long *bytes,
                     int *quiet, int *verbose, int *ops, int *nops) {
    int i = 1;
    *n = 10;
    *bytes = -1;
    *quiet = 0;
    *verbose = 0;
    *nops = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) { i++; break; }
        if (a[0] == '-' && a[1]) {
        if (strcmp(a, "-q") == 0) { *quiet = 1; *verbose = 0; continue; }
        if (strcmp(a, "-v") == 0) { *verbose = 1; *quiet = 0; continue; }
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
        } else {
            fprintf(stderr, "%s: unknown flag %s\n", prog, a);
            return -1;
        }
        continue;
        }
        ops[(*nops)++] = i; /* an operand */
    }
    for (; i < argc; i++) ops[(*nops)++] = i; /* after "--": everything is an operand */
    if (*n < 0) *n = 0;
    if (*bytes < 0 && *bytes != -1) *bytes = 0;
    return 0;
}

int wu_head(int argc, char **argv) {
    long n, bytes;
    int quiet, verbose, nops;
    int *ops = (int *)malloc((size_t)(argc > 1 ? argc : 2) * sizeof(int));
    if (!ops) wu_die();
    int bad = count_opt(argc, argv, "head", &n, &bytes, &quiet, &verbose, ops, &nops) < 0;
    if (bad) { free(ops); return 2; }
    if (nops == 0) {
        if (verbose) printf("==> standard input <==\n");
        if (bytes >= 0) head_bytes(stdin, bytes); else head_stream(stdin, n);
        free(ops);
        return 0;
    }
    int rc = 0;
    for (int j = 0; j < nops; j++) {
        int k = ops[j];
        if (verbose || (nops > 1 && !quiet)) printf("%s==> %s <==\n", j > 0 ? "\n" : "", argv[k]);
        FILE *f = wu_open_read(argv[k]);
        if (!f) { wu_print_open_error("head", argv[k]); rc = 1; continue; }
        if (bytes >= 0) head_bytes(f, bytes); else head_stream(f, n);
        wu_close_read(f);
    }
    free(ops);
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
    int quiet, verbose, nops;
    int *ops = (int *)malloc((size_t)(argc > 1 ? argc : 2) * sizeof(int));
    if (!ops) wu_die();
    int bad = count_opt(argc, argv, "tail", &n, &bytes, &quiet, &verbose, ops, &nops) < 0;
    if (bad) { free(ops); return 2; }
    if (nops == 0) {
        if (verbose) printf("==> standard input <==\n");
        if (bytes >= 0) tail_bytes(stdin, bytes); else tail_stream(stdin, n);
        free(ops);
        return 0;
    }
    int rc = 0;
    for (int j = 0; j < nops; j++) {
        int k = ops[j];
        if (verbose || (nops > 1 && !quiet)) printf("%s==> %s <==\n", j > 0 ? "\n" : "", argv[k]);
        FILE *f = wu_open_read(argv[k]);
        if (!f) { wu_print_open_error("tail", argv[k]); rc = 1; continue; }
        if (bytes >= 0) tail_bytes(f, bytes); else tail_stream(f, n);
        wu_close_read(f);
    }
    free(ops);
    return rc;
}

/* ------------------------------------------------------------------------- wc --- */

/* the UTF-8 step counter behind -m: a complete sequence counts one character. GNU in a
 * UTF-8 locale counts an invalid or truncated sequence as ZERO characters (probed against
 * GNU coreutils 9.7: '\xff' -> 0, 'a\xffb' -> 2, 'a\xe4\xb8' -> 1); the partial/want pair
 * carries the in-flight sequence across calls, so the stream loop and the buffer helper
 * share one implementation. */
static void wc_utf8_step(unsigned char c, int *partial, int *want, long long *chars) {
    if (*partial > 0) {
        if (c >= 0x80 && c <= 0xBF) {
            if (++*partial == *want) { (*chars)++; *partial = 0; }
            return;
        }
        *partial = 0; /* the abandoned sequence counts zero, like GNU */
        if (c < 0x80) { (*chars)++; return; }
    }
    if (c < 0x80) { (*chars)++; return; }
    if (c >= 0xC2 && c <= 0xDF) { *partial = 1; *want = 2; return; }
    if (c >= 0xE0 && c <= 0xEF) { *partial = 1; *want = 3; return; }
    if (c >= 0xF0 && c <= 0xF4) { *partial = 1; *want = 4; return; }
    /* a stray continuation or a bad lead counts zero, like GNU */
}

long long wu_utf8_count_chars(const char *p, size_t n) {
    long long chars = 0;
    int partial = 0, want = 0;
    for (size_t k = 0; k < n; k++) wc_utf8_step((unsigned char)p[k], &partial, &want, &chars);
    return chars; /* a sequence truncated by the end counts zero, like GNU */
}

static void wc_one(FILE *f, long long *l, long long *w, long long *b, long long *m) {
    long long lines = 0, words = 0, bytes = 0, chars = 0;
    int inword = 0, partial = 0, want = 0, c;
    while ((c = fgetc(f)) != EOF) {
        bytes++;
        if (c == '\n') lines++;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v') inword = 0;
        else if (!inword) { inword = 1; words++; }
        wc_utf8_step((unsigned char)c, &partial, &want, &chars);
    }
    *l = lines; *w = words; *b = bytes; *m = chars;
}

/* GNU's column order is lines words chars bytes, whatever flag order they came in. The
 * column width is GNU's estimate: 1 (bare) when there are no file operands or exactly one
 * file operand with exactly one column; otherwise the digits of the summed regular-file
 * sizes, floored at 7 when any successfully statted operand is not a regular file (a pipe
 * or "-"). Verified against coreutils' wc.c compute_number_width/get_input_fstatus. */
static int wc_width = 1;

static void wc_print(long long l, long long w, long long m, long long b, int fl, int fw, int fm, int fb, const char *name, int with_name) {
    int sep = 0;
    if (fl) { printf("%*lld", wc_width, l); sep = 1; }
    if (fw) { printf("%s%*lld", sep ? " " : "", wc_width, w); sep = 1; }
    if (fm) { printf("%s%*lld", sep ? " " : "", wc_width, m); sep = 1; }
    if (fb) { printf("%s%*lld", sep ? " " : "", wc_width, b); sep = 1; }
    if (with_name && name) printf(" %s", name);
    printf("\n");
}

/* one operand's width contribution: 0 stat-failed (skipped), 1 regular, 2 non-regular */
static int wc_operand_kind(const char *path, long long *size) {
    *size = 0;
#ifdef _WIN32
    if (strcmp(path, "-") == 0) {
        DWORD t = GetFileType(GetStdHandle(STD_INPUT_HANDLE));
        return t == FILE_TYPE_DISK ? 1 : 2; /* a disk-redirected stdin counts regular */
    }
    wchar_t *w = wish_utf16(path);
    if (!w) return 0;
    WIN32_FILE_ATTRIBUTE_DATA at;
    int ok = GetFileAttributesExW(w, GetFileExInfoStandard, &at);
    free(w);
    if (!ok) return 0;
    *size = ((long long)at.nFileSizeHigh << 32) | at.nFileSizeLow;
    return (at.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 2 : 1;
#else
    struct stat st;
    int r;
    if (strcmp(path, "-") == 0) r = fstat(fileno(stdin), &st);
    else r = stat(path, &st);
    if (r != 0) return 0;
    *size = (long long)st.st_size;
    return S_ISREG(st.st_mode) ? 1 : 2;
#endif
}

int wu_wc(int argc, char **argv) {
    int fl = 0, fw = 0, fm = 0, fb = 0;
    /* GNU permutes: the flags are collected wherever they appear, operands keep order */
    int i, first = argc;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) fl = 1;
        else if (strcmp(argv[i], "-w") == 0) fw = 1;
        else if (strcmp(argv[i], "-m") == 0) fm = 1;
        else if (strcmp(argv[i], "-c") == 0) fb = 1;
        else if (strcmp(argv[i], "--") == 0) { first = i + 1; break; }
        else if (argv[i][0] != '-' || !argv[i][1]) { if (i < first) first = i; }
    }
    if (!fl && !fw && !fm && !fb) { fl = fw = fb = 1; } /* no flags: GNU's three columns */
    int files = 0;
    for (int k = first; k < argc; k++) {
        if (argv[k][0] == '-' && argv[k][1]) continue; /* a permuted flag */
        files++;
    }
    /* the column width, computed the way coreutils does (see wc_print above). stdin only:
     * GNU still fstats stdin when more than one column is requested, so a piped stdin pads
     * to 7 while a single column stays bare */
    if (files == 0) {
        if ((fl + fw + fm + fb) == 1) {
            wc_width = 1;
        } else {
            long long sz;
            int kind = wc_operand_kind("-", &sz);
            wc_width = 1;
            if (kind == 1) for (; 10 <= sz; sz /= 10) wc_width++;
            if (wc_width < 7 && kind == 2) wc_width = 7;
        }
    } else if (files == 1 && (fl + fw + fm + fb) == 1) {
        wc_width = 1;
    } else {
        long long total = 0;
        int nonreg = 0;
        for (int k = first; k < argc; k++) {
            if (argv[k][0] == '-' && argv[k][1]) continue;
            long long sz;
            int kind = wc_operand_kind(argv[k], &sz);
            if (kind == 2) nonreg = 1;
            else if (kind == 1) {
                if (total > LLONG_MAX / 2) { total = LLONG_MAX; break; }
                total += sz;
            }
        }
        wc_width = 1;
        for (; 10 <= total; total /= 10) wc_width++;
        if (wc_width < 7 && nonreg) wc_width = 7;
    }
    long long tl = 0, tw = 0, tm = 0, tb = 0;
    int rc = 0;
    for (int k = first; k < argc; k++) {
        if (argv[k][0] == '-' && argv[k][1]) continue;
        long long l, w, m, b;
        if (strcmp(argv[k], "-") == 0) { wc_one(stdin, &l, &w, &b, &m); }
        else {
            FILE *f = wu_open_read(argv[k]);
            if (!f) { wu_print_open_error("wc", argv[k]); rc = 1; continue; }
            wc_one(f, &l, &w, &b, &m);
            fclose(f);
        }
        wc_print(l, w, m, b, fl, fw, fm, fb, argv[k], 1);
        tl += l; tw += w; tm += m; tb += b;
    }
    if (files == 0) { wc_one(stdin, &tl, &tw, &tb, &tm); wc_print(tl, tw, tm, tb, fl, fw, fm, fb, NULL, 0); }
    else if (files > 1) wc_print(tl, tw, tm, tb, fl, fw, fm, fb, "total", 1);
    return rc;
}

/* ----------------------------------------------------------------------- grep --- */
/* Pattern subset: literal, ., * (on a literal/. /[class]), ^ and $ anchors, [class] with
 * ranges, negation and a literal ] as the first member, \x escapes; -E adds top-level |
 * alternation, + ? postfix and {m} {m,} {m,n} braces. -F is plain substring text. */

enum { RX_LIT, RX_ANY, RX_CLASS, RX_BOL, RX_EOL, RX_GROUP };
typedef struct RxNode {
    int type;
    int ch;                /* RX_LIT */
    long min, max;         /* repetition bounds; max < 0 means unbounded */
    unsigned char set[32]; /* RX_CLASS bitmap, 256 bits */
    int negate;
    struct Rx *alts[16];   /* RX_GROUP: the compiled group branches, freed by the owner */
    int nalts;
    int gidx;              /* RX_GROUP: capture number 1..9 in pattern order (0 = past
                            * the sed \1..\9 range: compiles, records no span) */
} RxNode;

#define RX_MAXNODES 256
#define RX_MAXDEPTH 8
typedef struct Rx { RxNode n[RX_MAXNODES]; int len; } Rx;

static void rx_free(Rx *r) {
    if (!r) return;
    for (int i = 0; i < r->len; i++)
        for (int k = 0; k < r->n[i].nalts; k++) rx_free(r->n[i].alts[k]);
    free(r);
}

static int rx_add_atom(Rx *r, int type, int ch, int negate, const unsigned char *set) {
    if (r->len >= RX_MAXNODES) return -1;
    RxNode *n = &r->n[r->len++];
    memset(n, 0, sizeof *n);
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

/* splits a pattern on its top-level | (paren-, class- and escape-aware, the ERE rule);
 * fills br[]/brlen[] and returns the branch count, or -1 when the caps are exceeded */
static int rx_split_alts(const char *pat, const char *br[], size_t brlen[], int maxbr) {
    const char *p = pat;
    int nbr = 0;
    int inclass = 0, pdepth = 0;
    br[0] = p;
    for (; *p; p++) {
        if (*p == '[') inclass = 1;
        else if (*p == ']') inclass = 0;
        else if (*p == '\\' && p[1]) p++;
        else if (!inclass && *p == '(') pdepth++;
        else if (!inclass && *p == ')' && pdepth > 0) pdepth--;
        else if (!inclass && *p == '|' && pdepth == 0) {
            if (nbr == maxbr - 1) return -1;
            brlen[nbr] = (size_t)(p - br[nbr]);
            nbr++;
            br[nbr] = p + 1;
        }
    }
    brlen[nbr] = strlen(br[nbr]);
    return nbr + 1;
}

/* scans to the ')' matching the '(' at q (class- and escape-aware); NULL when unterminated */
static const char *rx_group_end(const char *q) {
    const char *p = q + 1;
    int inclass = 0, depth = 1;
    for (; *p; p++) {
        if (*p == '[') inclass = 1;
        else if (*p == ']') inclass = 0;
        else if (*p == '\\' && p[1]) p++;
        else if (!inclass && *p == '(') depth++;
        else if (!inclass && *p == ')') {
            if (--depth == 0) return p;
        }
    }
    return NULL;
}

/* scans to the '\)' matching the '\(' at q (class-aware); NULL when unterminated.
 * Returns the pointer AT the backslash; the caller steps past '\)'. */
static const char *rx_group_end_bre(const char *q) {
    const char *p = q + 2;
    int inclass = 0, depth = 1;
    for (; *p; p++) {
        if (*p == '[') inclass = 1;
        else if (*p == ']') inclass = 0;
        else if (*p == '\\' && p[1]) {
            if (!inclass && p[1] == '(') { depth++; p++; continue; }
            if (!inclass && p[1] == ')') {
                if (--depth == 0) return p;
                p++;
                continue;
            }
            p++;
        }
    }
    return NULL;
}

/* compiles one alternation branch (no top-level | here; groups recurse); -1 on a
 * malformed pattern. depth caps the group nesting. gid is the pattern-wide capture
 * counter (groups number in encounter order, POSIX's rule); NULL when captures do
 * not matter. */
static int rx_compile_branch(Rx *r, const char *pat, int ere, int depth, int *gid) {
    r->len = 0;
    if (depth > RX_MAXDEPTH) return -1;
    const char *p = pat;
    while (*p) {
        if (r->len >= RX_MAXNODES - 1) return -1;
        if (*p == '*' || (ere && (*p == '+' || *p == '?'))) return -1; /* nothing to repeat */
        if (!ere && *p == '\\' && p[1] == '(') {
            /* BRE capture group: \( ... \) (round 34; the old literal behaviour is
             * gone — GNU grep/sed always spoke groups here). No | inside: POSIX BRE
             * has no alternation, GNU's \| stays out of the honest subset. */
            const char *close = rx_group_end_bre(p);
            if (!close) return -1; /* unmatched \( */
            size_t inner = (size_t)(close - p - 2);
            if (inner >= 512) return -1;
            char gbuf[512];
            memcpy(gbuf, p + 2, inner);
            gbuf[inner] = 0;
            if (r->len >= RX_MAXNODES - 1) return -1;
            RxNode *nd = &r->n[r->len];
            memset(nd, 0, sizeof *nd);
            nd->type = RX_GROUP;
            nd->min = 1; nd->max = 1;
            if (gid) {
                int idx = ++(*gid);
                nd->gidx = idx <= 9 ? idx : 0;
            }
            Rx *sub = (Rx *)calloc(1, sizeof(Rx));
            if (!sub) wu_die();
            if (rx_compile_branch(sub, gbuf, ere, depth + 1, gid) < 0) { rx_free(sub); return -1; }
            nd->alts[nd->nalts++] = sub;
            r->len++;
            p = close + 2;
        } else if (!ere && (*p == '(' || *p == ')')) {
            if (rx_add_atom(r, RX_LIT, (unsigned char)*p, 0, NULL)) return -1;
            p++;
            continue;
        } else if (ere && *p == ')') {
            /* an unmatched ) is a literal under -E (GNU grep's documented behaviour;
             * an unmatched ( still errors below) */
            if (rx_add_atom(r, RX_LIT, (unsigned char)*p, 0, NULL)) return -1;
            p++;
            continue;
        } else if (ere && *p == '(') {
            const char *close = rx_group_end(p);
            if (!close) return -1; /* unmatched ( */
            size_t inner = (size_t)(close - p - 1);
            if (inner >= 512) return -1;
            char gbuf[512];
            memcpy(gbuf, p + 1, inner);
            gbuf[inner] = 0;
            /* the group content is its own alternation */
            const char *gbr[16];
            size_t gbrlen[16];
            int ng = rx_split_alts(gbuf, gbr, gbrlen, 16);
            if (ng < 0) return -1;
            if (r->len >= RX_MAXNODES - 1) return -1;
            RxNode *nd = &r->n[r->len];
            memset(nd, 0, sizeof *nd);
            nd->type = RX_GROUP;
            nd->min = 1; nd->max = 1;
            if (gid) { /* capture number in encounter order, 1..9 like sed's refs */
                int idx = ++(*gid);
                nd->gidx = idx <= 9 ? idx : 0;
            }
            for (int b = 0; b < ng; b++) {
                Rx *sub = (Rx *)calloc(1, sizeof(Rx));
                if (!sub) wu_die();
                char piece[512];
                if (gbrlen[b] >= sizeof piece) { rx_free(sub); return -1; }
                memcpy(piece, gbr[b], gbrlen[b]);
                piece[gbrlen[b]] = 0;
                if (rx_compile_branch(sub, piece, ere, depth + 1, gid) < 0) { rx_free(sub); return -1; }
                if (nd->nalts >= 16) { rx_free(sub); return -1; }
                nd->alts[nd->nalts++] = sub;
            }
            r->len++;
            p = close + 1;
        } else if (*p == '^') {
            if (r->len != 0) return -1; /* ^ only anchors the whole branch, like GNU BRE */
            if (rx_add_atom(r, RX_BOL, 0, 0, NULL)) return -1;
            p++;
            continue;
        } else if (*p == '$') {
            if (p[1]) return -1; /* $ only anchors the end */
            if (rx_add_atom(r, RX_EOL, 0, 0, NULL)) return -1;
            p++;
            continue;
        } else if (*p == '.') {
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
            last->min = m;
            last->max = (mx == -2) ? m : mx;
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

/* ------------------------------------------------- the position-set engine --- */
/* Every node maps a set of reachable offsets to a new set; a branch's end set is the
 * fold over its nodes. Groups recurse (their step is the union over the group's
 * alternation branches). The engine then takes the LONGEST end over all branches at
 * the earliest offset — GNU's leftmost-longest, now group-aware. */

static void pset_set(unsigned char *b, long i) { b[i >> 3] |= (unsigned char)(1 << (i & 7)); }
static int pset_get(const unsigned char *b, long i) { return (b[i >> 3] >> (i & 7)) & 1; }

static unsigned char *pset_new(size_t nb) {
    unsigned char *b = (unsigned char *)calloc(1, nb);
    if (!b) wu_die();
    return b;
}

/* walks the set bits of one byte with a callback macro body (p = the offset) */
#define PSET_FOREACH(b, nb, body) do { \
        for (size_t _w = 0; _w < (nb); _w++) { \
            unsigned char _byte = (b)[_w]; \
            for (int _bit = 0; _byte; _bit++, _byte >>= 1) { \
                if (!(_byte & 1)) continue; \
                long _p = (long)_w * 8 + _bit; \
                { body } \
            } \
        } \
    } while (0)

static void seq_reach(const RxNode *nodes, int hi, const unsigned char *in, size_t nb,
                      const char *s, size_t slen, int icase, int depth, unsigned char *out);

/* one group application: the union over the group's alternation branches */
static void group_reach(const RxNode *nd, const unsigned char *in, size_t nb,
                        const char *s, size_t slen, int icase, int depth, unsigned char *out) {
    if (depth > RX_MAXDEPTH + 2) return;
    for (int a = 0; a < nd->nalts; a++)
        seq_reach(nd->alts[a]->n, nd->alts[a]->len, in, nb, s, slen, icase, depth + 1, out);
}

/* applies one node with its repetition bounds; out receives every offset reachable
 * after min..max applications */
static void node_reach(const RxNode *nd, const unsigned char *in, size_t nb,
                       const char *s, size_t slen, int icase, int depth, unsigned char *out) {
    if (nd->type == RX_BOL) {
        if (pset_get(in, 0)) pset_set(out, 0);
        return;
    }
    if (nd->type == RX_EOL) {
        PSET_FOREACH(in, nb, { if ((size_t)_p == slen) pset_set(out, _p); });
        return;
    }
    long maxrep = nd->max < 0 ? (1L << 30) : nd->max;
    if (maxrep > (long)slen + 1) maxrep = (long)slen + 1; /* bounded by the line anyway */
    unsigned char *cur = pset_new(nb);
    memcpy(cur, in, nb);
    if (nd->min == 0) memcpy(out, in, nb); /* zero applications are allowed */
    for (long t = 1; t <= maxrep; t++) {
        unsigned char *next = pset_new(nb);
        if (nd->type == RX_GROUP) group_reach(nd, cur, nb, s, slen, icase, depth, next);
        else PSET_FOREACH(cur, nb, {
            if ((size_t)_p < slen && rx_char_ok(nd, (unsigned char)s[_p], icase))
                pset_set(next, _p + 1);
        });
        int grew = memcmp(next, cur, nb) != 0;
        if (t >= nd->min)
            for (size_t w = 0; w < nb; w++) out[w] |= next[w];
        memcpy(cur, next, nb);
        free(next);
        if (!grew) break; /* a fixpoint: further applications add nothing */
    }
    free(cur);
}

/* folds a node sequence over a position set */
static void seq_reach(const RxNode *nodes, int hi, const unsigned char *in, size_t nb,
                      const char *s, size_t slen, int icase, int depth, unsigned char *out) {
    if (depth > RX_MAXDEPTH + 2) return;
    if (hi == 0) { /* an empty branch matches in place — OR it in: the caller unions
                    * several alternation branches into the same set */
        for (size_t w = 0; w < nb; w++) out[w] |= in[w];
        return;
    }
    unsigned char *cur = pset_new(nb);
    memcpy(cur, in, nb);
    for (int j = 0; j < hi; j++) {
        unsigned char *nxt = pset_new(nb);
        node_reach(&nodes[j], cur, nb, s, slen, icase, depth, nxt);
        memcpy(cur, nxt, nb);
        free(nxt);
        int any = 0;
        for (size_t w = 0; w < nb && !any; w++) any = cur[w] != 0;
        if (!any) break; /* nothing survives: the sequence cannot match from in */
    }
    for (size_t w = 0; w < nb; w++) out[w] |= cur[w];
    free(cur);
}

/* ------------------------------------------------- capture recovery (r34) --- */
/* The pset engine knows THAT a match exists and how long it is, not WHICH path the
 * nodes took — captures need the path. After the engine pins the overall span, a
 * small backtracking matcher re-walks the winning branch from the match start with
 * the end pinned, recording each group's (start, end) per application (the LAST
 * application of a repeated group wins the span, glibc's rule for backref purposes).
 * Greedy order: the most repetitions first, the first alternation branch that lets
 * the whole match complete. Groups past 9 compile but record nothing (sed only
 * speaks \1..\9). */
typedef struct { long s[10], e[10]; } RxCaps; /* group 1..9 spans; -1 unset */

static int bt_rest(const RxNode *nd, int hi, int j, const char *s, size_t slen,
                   long pos, long pin, int icase, RxCaps *c, int depth, long *outpos);

/* one application of nd from pos; *ap = the end offset, 0 when it cannot apply */
static int bt_apply_once(const RxNode *nd, const char *s, size_t slen, long pos,
                         int icase, RxCaps *c, int depth, long *ap) {
    if (depth > RX_MAXDEPTH + 4) return 0;
    if (nd->type == RX_GROUP) {
        for (int a = 0; a < nd->nalts; a++) {
            long bpos;
            RxCaps save = *c;
            if (bt_rest(nd->alts[a]->n, nd->alts[a]->len, 0, s, slen, pos, -1, icase,
                        c, depth + 1, &bpos)) {
                if (nd->gidx > 0 && nd->gidx <= 9) { c->s[nd->gidx] = pos; c->e[nd->gidx] = bpos; }
                *ap = bpos;
                return 1;
            }
            *c = save;
        }
        return 0;
    }
    if (nd->type == RX_BOL) { if (pos == 0) { *ap = 0; return 1; } return 0; }
    if (nd->type == RX_EOL) { if (pos == (long)slen) { *ap = pos; return 1; } return 0; }
    if (pos < (long)slen && rx_char_ok(nd, (unsigned char)s[pos], icase)) { *ap = pos + 1; return 1; }
    return 0;
}

/* applies nd exactly `reps` times from pos, then continues with node j+1 of seq */
static int bt_reps(const RxNode *m, const RxNode *seq, int hi, int j, long reps, const char *s,
                   size_t slen, long pos, long pin, int icase, RxCaps *c, int depth, long *outpos) {
    if (depth > RX_MAXDEPTH + 4) return 0;
    if (reps == 0) return bt_rest(seq, hi, j + 1, s, slen, pos, pin, icase, c, depth, outpos);
    long ap;
    RxCaps save = *c;
    if (!bt_apply_once(m, s, slen, pos, icase, c, depth, &ap)) { *c = save; return 0; }
    if (ap == pos && reps > 1) { *c = save; return 0; } /* an empty step cannot repeat */
    if (bt_reps(m, seq, hi, j, reps - 1, s, slen, ap, pin, icase, c, depth, outpos)) return 1;
    *c = save;
    return 0;
}

/* matches nodes j..hi from pos; pin >= 0 demands the sequence end exactly there */
static int bt_rest(const RxNode *nd, int hi, int j, const char *s, size_t slen,
                   long pos, long pin, int icase, RxCaps *c, int depth, long *outpos) {
    if (depth > RX_MAXDEPTH + 4) return 0;
    if (j == hi) {
        if (pin >= 0 && pos != pin) return 0;
        *outpos = pos;
        return 1;
    }
    const RxNode *m = &nd[j];
    long maxrep = m->max < 0 ? (long)slen + 1 : m->max;
    if (maxrep > (long)slen + 1) maxrep = (long)slen + 1;
    RxCaps save = *c;
    for (long rep = maxrep; rep >= m->min; rep--) { /* greedy: the most reps first */
        if (bt_reps(m, nd, hi, j, rep, s, slen, pos, pin, icase, c, depth, outpos)) return 1;
        *c = save;
    }
    *c = save;
    return 0;
}

/* the shared engine under wu_rx_match_ex / wu_rx_search_ex / the -w matcher: at every
 * offset >= from it folds each branch over the start position and reports the longest
 * end. With -E the top-level | splits (paren-, class- and escape-aware) and GNU's
 * leftmost-longest rule decides: the earliest start wins, and at that start the LONGEST
 * branch match wins — so -o 'a|ab' on "ab" prints "ab", and (a|ab) now repeats the
 * longest way (probed against GNU grep 9.x on the host). caps (may be NULL) receives
 * the capture spans of groups 1..9 on the winning match, recovered by the backtracker
 * above from the winning branch with the overall span pinned. */
static int rx_engine(const char *pat, const char *s, long from, int icase, int ere,
                     long *mstart, long *mend, long *caps) {
    const char *br[16];
    size_t brlen[16];
    int nbr;
    if (ere) {
        nbr = rx_split_alts(pat, br, brlen, 16);
        if (nbr < 0) return -1;
    } else {
        br[0] = pat;
        brlen[0] = strlen(pat);
        nbr = 1;
    }
    Rx *rs[16];
    int ok = 1;
    int gid = 0; /* the capture counter spans every branch, pattern-wide */
    for (int i = 0; i < nbr && ok; i++) {
        if (brlen[i] >= 512) { ok = 0; break; }
        char branch[512];
        memcpy(branch, br[i], brlen[i]);
        branch[brlen[i]] = 0;
        rs[i] = (Rx *)calloc(1, sizeof(Rx));
        if (!rs[i]) wu_die();
        if (rx_compile_branch(rs[i], branch, ere, 0, &gid) < 0) ok = 0;
    }
    if (!ok) {
        for (int i = 0; i < nbr; i++) rx_free(rs[i]);
        return -1;
    }
    size_t slen = strlen(s); /* offsets past the NUL must not be tried: ASan caught the
                              * search API reading s[k] for k > strlen (the unit pin "b"
                              * from=5 on "abcb"); k == strlen is the legal empty-match
                              * position and stays */
    size_t nb = slen / 8 + 2;
    int found = 0;
    for (long k = from; k <= (long)slen; k++) {
        long best = -1;
        int win = -1;
        for (int i = 0; i < nbr; i++) {
            unsigned char *start = pset_new(nb);
            pset_set(start, k);
            unsigned char *end = pset_new(nb);
            seq_reach(rs[i]->n, rs[i]->len, start, nb, s, slen, icase, 0, end);
            for (long e = (long)slen; e >= 0; e--)
                if (pset_get(end, e)) { if (e > best) { best = e; win = i; } break; }
            free(start);
            free(end);
        }
        if (best >= 0) {
            if (mstart) *mstart = k;
            if (mend) *mend = best;
            if (caps && win >= 0) {
                RxCaps c;
                for (int g = 0; g < 10; g++) { c.s[g] = -1; c.e[g] = -1; }
                long tmp;
                /* the winning branch re-walked with the overall span pinned; a refusal
                 * (a pathological rep chain) leaves the spans unset — honest empty */
                if (bt_rest(rs[win]->n, rs[win]->len, 0, s, slen, k, best, icase, &c, 0, &tmp))
                    for (int g = 1; g <= 9; g++) { caps[g * 2] = c.s[g]; caps[g * 2 + 1] = c.e[g]; }
            }
            found = 1;
            break;
        }
    }
    for (int i = 0; i < nbr; i++) rx_free(rs[i]);
    return found;
}

int wu_rx_match_ex(const char *pat, const char *s, int icase, int ere) {
    if (!pat) return -1;
    return rx_engine(pat, s, 0, icase, ere, NULL, NULL, NULL);
}

int wu_rx_search_ex(const char *pat, const char *s, long from, int icase, int ere,
                    long *mstart, long *mend) {
    if (!pat) return -1;
    if (from < 0) from = 0;
    return rx_engine(pat, s, from, icase, ere, mstart, mend, NULL);
}

/* like wu_rx_search_ex but also recovers the capture spans of groups 1..9 on the
 * winning match: caps[g*2] / caps[g*2+1] hold group g's span in s (unset groups are
 * -1). sed's \1..\9 replacement refs live on this. */
int wu_rx_search_caps(const char *pat, const char *s, long from, int icase, int ere,
                      long *mstart, long *mend, long caps[20]) {
    if (!pat) return -1;
    if (from < 0) from = 0;
    for (int g = 0; g < 10; g++) { caps[g * 2] = -1; caps[g * 2 + 1] = -1; }
    return rx_engine(pat, s, from, icase, ere, mstart, mend, caps);
}

/* how many capture groups the pattern opens (sed's \N validation): ERE counts
 * unescaped ( outside classes; BRE counts \( outside classes. -1 on an unbalanced
 * pattern (the compile will refuse it anyway, so no ref decision is made). */
int wu_rx_count_groups(const char *pat, int ere) {
    if (!pat) return -1;
    int n = 0, inclass = 0, depth = 0;
    for (const char *p = pat; *p; p++) {
        if (*p == '[') inclass = 1;
        else if (*p == ']') inclass = 0;
        else if (*p == '\\' && p[1]) {
            if (!inclass && !ere && p[1] == '(') n++;
            p++;
            continue;
        }
        else if (!inclass && ere && *p == '(') { n++; depth++; }
        else if (!inclass && ere && *p == ')') {
            depth--;
            if (depth < 0) return -1; /* a ) with no open ( is unbalanced */
        }
    }
    return depth != 0 ? -1 : n;
}

/* ASCII word char for -w */
static int rx_word(unsigned char c) {
    return isalnum(c) || c == '_';
}

int wu_rx_word_match_ex(const char *pat, const char *s, int icase, int ere) {
    if (!pat) return -1;
    for (long k = 0; ; k++) {
        long ms, me;
        int r = rx_engine(pat, s, k, icase, ere, &ms, &me, NULL);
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
    int only; /* -o: print each match on its own line, like GNU */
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
                if (o->only) {
                    /* GNU -o, probed on the host: each non-empty match prints on its own
                     * line with the usual prefix/-n decoration; empty matches print
                     * nothing (the line above already counted — -o 'a*' on "bbb" is
                     * rc 0 and -c gives 1 with no output); -w's selection already ran,
                     * so only word-bounded matches land here */
                    long from = 0;
                    for (;;) {
                        long ms = -1, me = -1;
                        if (o->fixed) {
                            const char *h = line + from;
                            const char *at = o->icase ? strcasestr_fallback(h, pat) : strstr(h, pat);
                            if (at) { ms = (long)(at - line); me = ms + (long)strlen(pat); }
                            else break;
                        } else {
                            int r = wu_rx_search_ex(pat, line, from, o->icase, o->ere, &ms, &me);
                            if (r <= 0) break;
                        }
                        if (o->word) {
                            int bok = ms == 0 || !rx_word((unsigned char)line[ms - 1]);
                            int aok = !rx_word((unsigned char)line[me]); /* line[me] is NUL at the end */
                            if (!bok || !aok) {
                                if (!line[ms]) break; /* nothing left on this line */
                                from = ms + 1;
                                continue;
                            }
                        }
                        if (me == ms) { /* GNU skips empty matches in -o output */
                            if (!line[ms]) break;
                            from = ms + 1;
                            continue;
                        }
                        if (o->prefix) printf("%s:", path);
                        if (o->lineno) printf("%lld:", lineno);
                        fwrite(line + ms, 1, (size_t)(me - ms), stdout);
                        putchar('\n');
                        from = me;
                    }
                } else {
                    if (o->prefix) printf("%s:", path);
                    if (o->lineno) printf("%lld:", lineno);
                    puts(line);
                }
            }
        }
    }
    free(line);
    *hits = nhit;
    return 0;
}

int wu_grep(int argc, char **argv) {
    GrepOpt o = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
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
                case 'o': o.only = 1; break;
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
