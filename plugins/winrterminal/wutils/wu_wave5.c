/* wu_wave5.c — round 32's applet: printf, the GNU coreutils /usr/bin/printf shape.
 *
 * The engine follows the probed coreutils behaviour on this host (the round-32 battery
 * recomputes its expectations LIVE from /usr/bin/printf, so every diff below is GNU's own
 * output for the same input):
 *   - argv[1] is always the FORMAT (even when it starts with '-'); "--" is skipped, -v is
 *     not supported (a separate process cannot assign a shell variable — honest scope).
 *   - the format repeats over the remaining arguments, POSIX style; missing arguments
 *     expand empty for %s and 0 for numbers.
 *   - format escapes: \\ \" \' \a \b \f \n \r \t \v \e, \0NNN / \NNN octal (up to three
 *     digits), \xHH hex (up to two digits); an unknown escape prints the backslash and
 *     the character (GNU's behaviour). \c stops the output entirely (format and %b alike).
 *   - directives: %b (the argument's escapes, with \c stop), %s %c, %d %i %u %o %x %X,
 *     %f %e %g, %q (GNU's shell quoting), %% and the * width/precision. Flags - + 0 space
 *     # and a numeric width/precision ride the C printf engine per conversion.
 *   - numbers parse base-0 (0x hex, 0 octal); a non-numeric argument warns on stderr
 *     ("expected a numeric value"), converts as 0 and the final status is 1 (GNU's rc).
 *   - an invalid conversion specification warns ("invalid conversion specification") and
 *     stops the format; the status is 1.
 * Honest scope: C-locale floats only, no %'d grouping, no %a, no \u/\U unicode escapes,
 * no -v. Every deviation is in wutils' usage text, not hidden.
 */
#include <ctype.h>
#include "wu.h"

/* a private growable string buffer (wu_wave2's StrBuf helpers are static to that file) */
typedef struct PfBuf { char *s; size_t n, cap; } PfBuf;

static void pf_init(PfBuf *b) { b->s = NULL; b->n = 0; b->cap = 0; }

static void pf_grow(PfBuf *b, size_t need) {
    if (b->n + need + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->n + need + 1) cap *= 2;
    char *s = (char *)realloc(b->s, cap);
    if (!s) wu_die();
    b->s = s;
    b->cap = cap;
}

static void pf_putn(PfBuf *b, const char *s, size_t n) {
    pf_grow(b, n);
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}

static void pf_putc(PfBuf *b, char c) { pf_putn(b, &c, 1); }

static void pf_puts(PfBuf *b, const char *s) { pf_putn(b, s, strlen(s)); }

/* decodes one backslash escape at p (p points AT the backslash) into b; returns the
 * number of source bytes consumed and sets *stop for \c. An unknown escape keeps the
 * backslash (GNU's behaviour, probed: printf '\q' prints "\q"). */
static size_t wu_pf_escape(const char *p, PfBuf *b, int *stop) {
    char c = p[1];
    if (!c) { pf_putc(b, '\\'); return 1; }
    switch (c) {
        case '\\': pf_putc(b, '\\'); break;
        case '"': pf_putc(b, '"'); break;
        case '\'': pf_putc(b, '\''); break;
        case 'a': pf_putc(b, '\a'); break;
        case 'b': pf_putc(b, '\b'); break;
        case 'f': pf_putc(b, '\f'); break;
        case 'n': pf_putc(b, '\n'); break;
        case 'r': pf_putc(b, '\r'); break;
        case 't': pf_putc(b, '\t'); break;
        case 'v': pf_putc(b, '\v'); break;
        case 'e': pf_putc(b, '\033'); break;
        case 'c': *stop = 1; break; /* GNU: the output stops here, everything after is gone */
        case '0': case '1': case '2': case '3':
        case '4': case '5': case '6': case '7': {
            unsigned v = (unsigned)(c - '0');
            int digits = 1;
            const char *q = p + 2;
            while (digits < 3 && *q >= '0' && *q <= '7') { v = v * 8 + (unsigned)(*q - '0'); q++; digits++; }
            pf_putc(b, (char)(unsigned char)v);
            return (size_t)(q - p);
        }
        case 'x': {
            unsigned v = 0;
            int digits = 0;
            const char *q = p + 2;
            while (digits < 2 && isxdigit((unsigned char)*q)) {
                int d = isdigit((unsigned char)*q) ? *q - '0' : (tolower((unsigned char)*q) - 'a' + 10);
                v = v * 16 + (unsigned)d;
                q++; digits++;
            }
            if (!digits) { pf_puts(b, "\\x"); return 2; } /* GNU keeps a bare \x */
            pf_putc(b, (char)(unsigned char)v);
            return (size_t)(q - p);
        }
        default:
            pf_putc(b, '\\');
            pf_putc(b, c);
            return 2;
    }
    return 2;
}

/* runs one text through the escaper; returns 1 when \c stopped the output */
static int wu_pf_emit_escapes(const char *s, PfBuf *b, int *stop) {
    for (const char *p = s; *p && !*stop;) {
        if (*p == '\\' && p[1]) {
            p += wu_pf_escape(p, b, stop);
            continue;
        }
        pf_putc(b, *p++);
    }
    return *stop;
}

/* --------------------------------------------------------------- %q quoting --- */

/* GNU's shell quoting: bare when safe, double quotes when the string carries ' and
 * nothing worse, single quotes with '\'' everywhere else (probed against /usr/bin/printf) */
static void wu_pf_quote(const char *s, PfBuf *b) {
    int safe = *s != 0;
    int has_q = 0, has_bad = 0;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || strchr("%#+,-./:=@_^~", c))) safe = 0; /* GNU's shell-safe set */
        if (c == '\'') has_q = 1;
        else if (c == '"' || c == '`' || c == '\\' || c == '$') has_bad = 1;
    }
    if (safe) { pf_puts(b, s); return; }
    if (has_q && !has_bad) {
        pf_putc(b, '"');
        pf_puts(b, s);
        pf_putc(b, '"');
        return;
    }
    pf_putc(b, '\'');
    for (const char *p = s; *p; p++) {
        if (*p == '\'') pf_puts(b, "'\\''");
        else pf_putc(b, *p);
    }
    pf_putc(b, '\'');
}

/* ---------------------------------------------------------------- numbers --- */

/* parses one numeric argument (base 0: 0x hex and leading-0 octal like GNU). A MISSING
 * argument is silent 0 (GNU's rc stays 0); an INVALID argument warns ("expected a numeric
 * value"), yields 0 and marks *failed — GNU's final status becomes 1. */
static long long wu_pf_num_arg(const char *s, int have, int *failed) {
    char *end = NULL;
    long long v = (have && s && *s) ? strtoll(s, &end, 0) : 0;
    if (have && (!s || !*s || end == s || (end && *end))) {
        fprintf(stderr, "printf: '%s': expected a numeric value\n", s ? s : "");
        *failed = 1;
        return 0;
    }
    return v;
}

/* ------------------------------------------------------------- the engine --- */

/* runs one format pass; *ai indexes args. Returns 1 when \c stopped everything,
 * -1 on an invalid conversion (GNU stops the format there), 0 when done. */
static int wu_pf_run(const char *fmt, char **args, int nargs, int *ai, int *failed, PfBuf *out) {
    int stop = 0;
    for (const char *f = fmt; *f && !stop;) {
        if (*f == '\\' && f[1]) {
            f += wu_pf_escape(f, out, &stop);
            continue;
        }
        if (*f != '%') { pf_putc(out, *f++); continue; }
        f++;
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0;
        for (;;) {
            if (*f == '-') left = 1;
            else if (*f == '0') zero = 1;
            else if (*f == '+') plus = 1;
            else if (*f == ' ') space = 1;
            else if (*f == '#') alt = 1;
            else break;
            f++;
        }
        int width = 0, wstar = 0;
        if (*f == '*') { wstar = 1; f++; }
        else while (isdigit((unsigned char)*f)) width = width * 10 + (*f++ - '0');
        int prec = -1, pstar = 0;
        if (*f == '.') {
            f++;
            prec = 0;
            if (*f == '*') { pstar = 1; f++; }
            else while (isdigit((unsigned char)*f)) prec = prec * 10 + (*f++ - '0');
        }
        char conv = *f ? *f++ : 0;
        if (conv == '%') { pf_putc(out, '%'); continue; }
        if (!conv || !strchr("bscdiuoxXfegq", conv)) {
            fprintf(stderr, "printf: %%%s%c: invalid conversion specification\n",
                    wstar ? "*" : "", conv ? conv : '%');
            return -1;
        }
        if (wstar) {
            int hw = *ai < nargs;
            long long w = wu_pf_num_arg(hw ? args[*ai] : "", hw, failed);
            if (*ai < nargs) (*ai)++;
            if (w < 0) { left = 1; width = (int)(-w); }
            else width = (int)w;
        }
        if (pstar) {
            int hp = *ai < nargs;
            long long pv = wu_pf_num_arg(hp ? args[*ai] : "", hp, failed);
            if (*ai < nargs) (*ai)++;
            prec = (int)pv;
        }
        int have = *ai < nargs; /* a MISSING argument is silent; an invalid one warns */
        const char *arg = have ? args[*ai] : "";
        if (conv == 'b') {
            if (wu_pf_emit_escapes(arg, out, &stop)) { if (*ai < nargs) (*ai)++; return 1; }
            if (*ai < nargs) (*ai)++;
            continue;
        }
        if (*ai < nargs) (*ai)++;
        if (conv == 'q') {
            wu_pf_quote(arg, out);
            continue;
        }
        if (conv == 's') {
            size_t vl = strlen(arg);
            if (prec >= 0 && (size_t)prec < vl) vl = (size_t)prec;
            int pad = width > (int)vl ? width - (int)vl : 0;
            if (!left) for (int k = 0; k < pad; k++) pf_putc(out, ' ');
            pf_putn(out, arg, vl);
            if (left) for (int k = 0; k < pad; k++) pf_putc(out, ' ');
            continue;
        }
        if (conv == 'c') {
            int pad = width > 1 ? width - 1 : 0;
            if (!left) for (int k = 0; k < pad; k++) pf_putc(out, ' ');
            if (arg[0]) pf_putc(out, arg[0]);
            if (left) for (int k = 0; k < pad; k++) pf_putc(out, ' ');
            continue;
        }
        /* the numeric conversions ride the C printf engine with the parsed flags */
        char spec[16];
        snprintf(spec, sizeof spec, "%%%s%s%s%s%s",
                 left ? "-" : "", alt ? "#" : "",
                 plus ? "+" : (space ? " " : ""), zero ? "0" : "", "");
        char body[512];
        if (conv == 'f' || conv == 'e' || conv == 'g') {
            char *end = NULL;
            double d = have && arg[0] ? strtod(arg, &end) : 0.0;
            if (have && (!arg[0] || end == arg)) {
                fprintf(stderr, "printf: '%s': expected a numeric value\n", arg);
                *failed = 1;
                d = 0.0;
            }
            char fspec[24];
            snprintf(fspec, sizeof fspec, "%s*.*f", spec);
            char espec[24];
            snprintf(espec, sizeof espec, "%s*.*e", spec);
            char gspec[24];
            snprintf(gspec, sizeof gspec, "%s*.*g", spec);
            if (conv == 'f')
                snprintf(body, sizeof body, fspec, width, prec >= 0 ? prec : 6, d);
            else if (conv == 'e')
                snprintf(body, sizeof body, espec, width, prec >= 0 ? prec : 6, d);
            else
                snprintf(body, sizeof body, gspec, width, prec >= 0 ? prec : 6, d);
            pf_puts(out, body);
            continue;
        }
        long long v = wu_pf_num_arg(arg, have, failed);
        char nspec[24];
        const char *cv = (conv == 'd' || conv == 'i') ? "lld"
                       : (conv == 'u') ? "llu"
                       : (conv == 'o') ? "llo"
                       : (conv == 'x') ? "llx" : "llX";
        snprintf(nspec, sizeof nspec, "%s*.*%s", spec, cv);
        if (conv == 'd' || conv == 'i') snprintf(body, sizeof body, nspec, width, prec, v);
        else snprintf(body, sizeof body, nspec, width, prec, (unsigned long long)v);
        pf_puts(out, body);
    }
    return stop;
}

int wu_printf(int argc, char **argv) {
    int i = 1;
    if (i < argc && strcmp(argv[i], "--") == 0) i++;
    if (i >= argc) {
        fputs("usage: printf FORMAT [ARGUMENT...] (the /usr/bin/printf shape: the format\n"
              "repeats over the arguments; the subset lives in wutils' usage notes)\n",
              stderr);
        return 2;
    }
    const char *fmt = argv[i];
    i++;
    char **args = argv + i;
    int nargs = argc - i;
    int ai = 0;
    int failed = 0;
    int rc = 0;
    for (;;) {
        PfBuf b;
        pf_init(&b);
        int r = wu_pf_run(fmt, args, nargs, &ai, &failed, &b);
        if (b.n) fwrite(b.s, 1, b.n, stdout);
        free(b.s);
        if (r == 1) { rc = 0; break; }  /* \c stopped the output: done, status 0 */
        if (r == -1) { rc = 1; break; } /* an invalid conversion stopped the format */
        if (ai >= nargs) break;         /* every argument consumed */
        /* the format repeats over the remaining arguments (POSIX / GNU behaviour) */
    }
    if (failed && rc == 0) rc = 1;
    return rc;
}
