/* wish_expand.c — $ expansion with bash field semantics. Literal parts (single quotes, escapes)
 * pass through untouched; P_DQUOTE parts (double quotes) expand but never split; bare parts
 * expand AND split on space/tab/newline (bash's default IFS).
 * Understood forms:
 *   $NAME ${NAME} $? $$ $! $# $0..${NN} $* $@  ${NAME:-w} ${NAME:=w} ${NAME:+w} ${NAME:?msg}
 *   ${#NAME} ${NAME#pat} ${NAME##pat} ${NAME%pat} ${NAME%%pat}
 *   $(( arithmetic ))   $( command substitution )   `backticks`
 * A leading ~ on an unquoted word becomes HOME. Missing variables expand to nothing (bash's
 * default). Pure C, no platform code (wish_capture lives in wish_exec.c). */
#include "wish.h"
#include <stdarg.h>

WishCtx g_ctx = { 0, NULL, 0, 0, 0 };

/* -------------------------------------------------- hard expansion errors --- */
/* r34: the ${x?msg} abort, negative slice lengths, a scalar substring whose end is
 * below 0, and non-arithmetic slice words all abort the command with rc 1 (bash's
 * semantics, probed on bash 5.2: the message lands on stderr, the expansion yields
 * nothing, the command never runs and $? is 1; the script keeps its next commands
 * except for ?, which ends the script). expand_argv resets the flag at entry, checks
 * it after every word and hands NULL back so the executors can skip the command. */
int wish_expand_failed = 0;
static int g_script_exit = 0;

void wish_expand_fail(const char *fmt, ...) {
    if (wish_expand_failed) return; /* the first error wins; the message prints once */
    wish_expand_failed = 1;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "wish: ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

int wish_take_script_exit(void) {
    int v = g_script_exit;
    g_script_exit = 0;
    return v;
}

int wish_script_exit_pending(void) { return g_script_exit; }

static int name_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int name_char(char c) { return name_start(c) || (c >= '0' && c <= '9'); }

int wish_is_name(const char *s) {
    if (!name_start(*s)) return 0;
    for (const char *p = s + 1; *p; p++) if (!name_char(*p)) return 0;
    return 1;
}

/* the putenv strings belong to the environment; a registry reuses them so repeated
 * assignments (a loop counter, say) do not orphan the previous copy */
typedef struct EnvSlot { char *entry; } EnvSlot;
static EnvSlot *g_env_slots = NULL;
static size_t g_env_slots_n = 0, g_env_slots_cap = 0;

static char *env_slot_find(const char *name) {
    size_t nl = strlen(name);
    for (size_t i = 0; i < g_env_slots_n; i++)
        if (!strncmp(g_env_slots[i].entry, name, nl) && g_env_slots[i].entry[nl] == '=') return g_env_slots[i].entry;
    return NULL;
}

static void env_slot_add(char *entry) {
    if (g_env_slots_n == g_env_slots_cap) {
        g_env_slots_cap = g_env_slots_cap ? g_env_slots_cap * 2 : 16;
        EnvSlot *nv = (EnvSlot *)realloc(g_env_slots, g_env_slots_cap * sizeof(EnvSlot));
        if (!nv) { fputs("wish: out of memory\n", stderr); exit(2); }
        g_env_slots = nv;
    }
    g_env_slots[g_env_slots_n++].entry = entry;
}

int shell_setenv(const char *name, const char *value) {
    /* readonly names refuse every write, array references included (bash:
     * "r1: readonly variable") */
    char robase[128];
    wish_attr_base(name, robase, sizeof robase);
    if (wish_attr_is_ro(robase)) {
        fprintf(stderr, "wish: %s: readonly variable\n", robase);
        return 1;
    }
    /* array forms never touch the environment (bash keeps arrays out of env too):
     * a NAME[N] reference writes that element (creating the array when needed), a bare
     * name that already IS an array writes its element 0 */
    if (strchr(name, '[')) {
        /* NAME[N]=value: the subscript is arithmetic (digits, $i, i+1, a bare name —
         * bash evaluates assignment subscripts too, an unset name counting 0); a
         * negative subscript counts from the span, beyond it is the error */
        const char *lb = strchr(name, '[');
        const char *rb = strchr(lb, ']');
        size_t nl = (size_t)(lb - name);
        char base[128];
        if (rb && !rb[1] && nl > 0 && nl < sizeof base) {
            memcpy(base, name, nl); base[nl] = 0;
            size_t sl = (size_t)(rb - lb - 1);
            if (wish_is_name(base) && sl > 0 && sl < 32) {
                char sub[32];
                memcpy(sub, lb + 1, sl); sub[sl] = 0;
                long v = -1;
                int parsed = 0;
                if (sub[0] >= '0' && sub[0] <= '9') { v = strtol(sub, NULL, 10); parsed = 1; }
                else if (sub[0] == '-' && sub[1] >= '0' && sub[1] <= '9') { v = strtol(sub, NULL, 10); parsed = 1; }
                else {
                    char *a = wish_arith(sub);
                    if (a) { v = strtol(a, NULL, 10); free(a); parsed = 1; }
                }
                if (parsed && v < 0) {
                    long r = wish_array_resolve(base, v);
                    if (r < 0) { fprintf(stderr, "wish: %s[%s]: bad array subscript\n", base, sub); return 1; }
                    else wish_array_set_elem(base, r, value);
                } else if (v >= 0) {
                    wish_array_set_elem(base, v, value);
                }
            }
        }
        return 0;
    }
    char *intbuf = NULL;
    if (wish_attr_is_int(name)) { /* declare -i: the value re-evaluates arithmetically */
        intbuf = wish_arith(value);
        if (intbuf) value = intbuf;
    }
    if (wish_array_exists(name)) { wish_array_set_elem(name, 0, value); free(intbuf); return 0; }
#ifdef _WIN32
    _putenv_s(name, value);
#else
    char *old = env_slot_find(name);
    if (old) {
        size_t need = strlen(name) + strlen(value) + 2;
        if (strlen(old) + 1 >= need) { /* the value fits: rewrite in place, no orphan */
            sprintf(old, "%s=%s", name, value);
            free(intbuf);
            return 0;
        }
        /* putenv below orphans the old string: free it and remember the new one */
    }
    char *e = (char *)malloc(strlen(name) + strlen(value) + 2);
    if (!e) { fputs("wish: out of memory\n", stderr); exit(2); }
    sprintf(e, "%s=%s", name, value);
    putenv(e); /* the string belongs to the environment now */
    if (old) {
        for (size_t i = 0; i < g_env_slots_n; i++)
            if (g_env_slots[i].entry == old) { g_env_slots[i].entry = e; break; }
        free(old);
    } else {
        env_slot_add(e);
    }
#endif
    free(intbuf);
    return 0;
}

/* ------------------------------------------------------- the field builder --- */

typedef struct Fielder {
    Buf cur;     /* the field being built */
    int open;    /* a field has been started (even if empty: "" stays one argument) */
    int saw_at;  /* the word contained "$@" (its own emptiness does not create a field) */
    int split;   /* bare expansions split on IFS */
    Vec *out;    /* completed fields */
} Fielder;

static void fe_init(Fielder *f, Vec *out, int split) {
    buf_init(&f->cur);
    f->open = 0; f->saw_at = 0; f->split = split; f->out = out;
}

/* glue text into the current field without splitting */
static void fe_append(Fielder *f, const char *s) {
    if (!*s) { f->open = 1; return; }
    buf_puts(&f->cur, s);
    f->open = 1;
}

/* one expansion result: split on bash's default IFS when the fielder splits */
static void fe_split(Fielder *f, const char *s) {
    if (!f->split) { fe_append(f, s); return; }
    for (const char *p = s; *p;) {
        if (*p == ' ' || *p == '\t' || *p == '\n') {
            if (f->open && f->cur.len) { vec_push(f->out, buf_take(&f->cur)); buf_init(&f->cur); f->open = 0; }
            while (*p == ' ' || *p == '\t' || *p == '\n') p++;
            continue;
        }
        f->open = 1;
        buf_putc(&f->cur, *p++);
    }
}

/* each value becomes its own field, verbatim (the "$@" rule — used for "$@" and
 * "${arr[@]}" alike). The last element stays in cur so trailing word text glues onto
 * it — bash's "${a[@]} ${a[*]}" on one element is ONE field, not two. */
static void fe_each(Fielder *f, char *const *vals, size_t n) {
    f->saw_at = 1;
    int started = 0;
    for (size_t i = 0; i < n; i++) {
        if (!vals[i]) continue;
        if (started) {
            vec_push(f->out, buf_take(&f->cur));
            buf_init(&f->cur);
        }
        fe_append(f, vals[i]);
        started = 1;
    }
}

/* "$@": each argument becomes its own field, verbatim */
static void fe_at(Fielder *f) {
    int n = g_ctx.args ? g_ctx.nargs - 1 : 0;
    if (n < 0) n = 0;
    fe_each(f, g_ctx.args ? g_ctx.args + 1 : NULL, (size_t)n);
}

/* end of word: a quoted-but-empty word stays one empty argument ("$@"-less) */
static void fe_finish(Fielder *f, int quoted) {
    if (f->open && (f->cur.len || (quoted && !f->saw_at))) vec_push(f->out, buf_take(&f->cur));
    buf_free(&f->cur);
}

/* the walker's flush: pending run text lands in the fielder (splitting per quoting) */
static void walk_flush(Fielder *f, Buf *run, int from_dquote) {
    if (run->len) { if (from_dquote) fe_append(f, run->s); else fe_split(f, run->s); }
    else if (from_dquote) f->open = 1; /* "$x" with x unset: one empty argument */
    buf_free(run);
    buf_init(run);
}

/* the set values of an array reference: the non-NULL elements (borrowed pointers, valid
 * until the array changes), or the one scalar value when the name is not an array —
 * bash reads a scalar through [@]/[*]/[N] as its single value */
static int array_view(const char *name, char ***out) {
    int len = wish_array_len(name);
    if (len < 0) { /* not an array: the scalar value, if any */
        const char *v = shell_getenv(name);
        if (v && *v) {
            char **v2 = (char **)malloc(sizeof(char *));
            if (!v2) { fputs("wish: out of memory\n", stderr); exit(2); }
            v2[0] = (char *)v;
            *out = v2;
            return 1;
        }
        *out = NULL;
        return 0;
    }
    if (len == 0) { *out = NULL; return 0; }
    char **v = (char **)malloc((size_t)len * sizeof(char *));
    if (!v) { fputs("wish: out of memory\n", stderr); exit(2); }
    int n = 0;
    for (long i = 0; i < len; i++) {
        const char *e = wish_array_get_elem(name, i);
        if (e) v[n++] = (char *)e;
    }
    *out = v;
    return n;
}

/* ------------------------------------------------------- group scanning --- */

/* scans a $( ...) / ${ ... } / backtick group from *pp (pointing AT the opener) and returns
 * the malloc'd inner text; *pp lands just past the closer; NULL when unterminated. Quotes,
 * escapes, nested $( ) and ${ } are honoured (bare parens count too: arithmetic $((x+1)) ). */
static char *scan_group(const char **pp, char opener) {
    const char *p = *pp + 1; /* past the opener */
    Buf out; buf_init(&out);
    int depth = 1;
    char closer = (opener == '`') ? '`' : (opener == '{' ? '}' : ')');
    while (*p) {
        char c = *p;
        if (c == '\\' && p[1]) { buf_putc(&out, c); buf_putc(&out, p[1]); p += 2; continue; }
        if (c == '\'' || c == '"') {
            char q = c;
            buf_putc(&out, c); p++;
            while (*p && *p != q) {
                if (*p == '\\' && p[1]) { buf_putc(&out, *p); buf_putc(&out, p[1]); p += 2; continue; }
                buf_putc(&out, *p++);
            }
            if (*p) { buf_putc(&out, *p); p++; }
            continue;
        }
        if (c == '$' && (p[1] == '(' || p[1] == '{')) {
            buf_putc(&out, c);
            p++;
            char opener2 = *p;
            buf_putc(&out, opener2);
            char *inner = scan_group(&p, opener2);
            if (!inner) { buf_free(&out); return NULL; }
            buf_puts(&out, inner);
            buf_putc(&out, opener2 == '(' ? ')' : '}'); /* keep the group well-formed */
            free(inner);
            continue;
        }
        if (c == '(' || c == '{') depth++;
        if (c == closer) {
            depth--;
            if (!depth) { *pp = p + 1; return buf_take(&out); }
        }
        buf_putc(&out, c);
        p++;
    }
    buf_free(&out);
    return NULL;
}

/* ------------------------------------------------------- the $ walker --- */

static void expand_walk(Fielder *f, const char *s, int from_dquote);

/* reads the ${...} operator word: from the first character to the } that closes the ${,
 * honouring quotes and nested $( ) / ${ } groups */
static char *scan_word_to_brace(const char **pp) {
    const char *p = *pp;
    Buf out; buf_init(&out);
    int depth = 1; /* the ${ that opened this form */
    while (*p) {
        char c = *p;
        if (c == '\\' && p[1]) { buf_putc(&out, c); buf_putc(&out, p[1]); p += 2; continue; }
        if (c == '\'' || c == '"') {
            char q = c;
            buf_putc(&out, c); p++;
            while (*p && *p != q) {
                if (*p == '\\' && p[1]) { buf_putc(&out, *p); buf_putc(&out, p[1]); p += 2; continue; }
                buf_putc(&out, *p++);
            }
            if (*p) { buf_putc(&out, *p); p++; }
            continue;
        }
        if (c == '$' && (p[1] == '(' || p[1] == '{')) {
            buf_putc(&out, c);
            p++;
            char opener2 = *p;
            buf_putc(&out, opener2);
            char *inner = scan_group(&p, opener2);
            if (!inner) { buf_free(&out); return NULL; }
            buf_puts(&out, inner);
            buf_putc(&out, opener2 == '(' ? ')' : '}'); /* keep the group well-formed */
            free(inner);
            continue;
        }
        if (c == '{') depth++;
        if (c == '}') {
            depth--;
            if (!depth) { *pp = p + 1; return buf_take(&out); }
        }
        buf_putc(&out, c);
        p++;
    }
    buf_free(&out);
    return NULL;
}

/* the value of a raw word text (no splitting, with expansions): used for the :- := :+ :?
 * words and for pattern words */
char *expand_raw_value(const char *s) {
    Fielder f;
    Vec out; vec_init(&out);
    fe_init(&f, &out, 0);
    expand_walk(&f, s, 0);
    fe_finish(&f, 0);
    Buf joined; buf_init(&joined);
    for (size_t i = 0; i < out.n; i++) { if (i) buf_putc(&joined, ' '); buf_puts(&joined, out.v[i]); }
    vec_free(&out);
    return buf_take(&joined);
}

/* trims pat from the front (back=0) or the end (back=1); longest=1 is the ## / %% form */
static char *trim_pat(const char *value, const char *pat, int back, int longest) {
    size_t n = strlen(value);
    for (size_t take = longest ? n : 0;; longest ? take-- : take++) {
        if (take > n) break;
        if (!back) { /* prefix: probe is value[0..take) */
            char probe[4096];
            if (take < sizeof probe) {
                memcpy(probe, value, take); probe[take] = 0;
                if (glob_match(pat, probe)) return wish_strdup(value + take);
            }
        } else { /* suffix: the last take chars match; the result is the head before them */
            if (glob_match(pat, value + (n - take))) {
                char *r = (char *)malloc(n - take + 1);
                if (!r) { fputs("wish: out of memory\n", stderr); exit(2); }
                memcpy(r, value, n - take); r[n - take] = 0;
                return r;
            }
        }
        if (!longest && take == n) break;
        if (longest && take == 0) break;
    }
    return wish_strdup(value);
}

/* the value of a special name inside braces: ?, $, !, @, *, digits */
static char *special_value(const char *nm) {
    Buf b; buf_init(&b);
    if (!strcmp(nm, "?")) { char n[32]; snprintf(n, sizeof n, "%d", g_ctx.last_status); buf_puts(&b, n); }
    else if (!strcmp(nm, "$")) { char n[32]; snprintf(n, sizeof n, "%lu", g_ctx.pid); buf_puts(&b, n); }
    else if (!strcmp(nm, "!")) { char n[32]; snprintf(n, sizeof n, "%lu", g_ctx.last_bg); buf_puts(&b, n); }
    else if (!strcmp(nm, "@") || !strcmp(nm, "*")) {
        for (int i = 1; g_ctx.args && i < g_ctx.nargs; i++) {
            if (i > 1) buf_putc(&b, ' ');
            buf_puts(&b, g_ctx.args[i]);
        }
    }
    else if (*nm >= '0' && *nm <= '9') {
        long idx = strtol(nm, NULL, 10);
        if (g_ctx.args && idx >= 0 && idx < (long)g_ctx.nargs) buf_puts(&b, g_ctx.args[idx]);
    }
    return buf_take(&b);
}

/* reads an array subscript inside ${...}: pp points AT '['; the raw text to ']' is
 * expanded (@ and * stay special, anything else goes through arithmetic like bash);
 * NULL return means the scan failed. *pp lands past ']'. */
static char *scan_subscript(const char **pp) {
    const char *p = *pp + 1; /* past [ */
    Buf raw; buf_init(&raw);
    while (*p && *p != ']') {
        if (*p == '\\' && p[1]) { buf_putc(&raw, *p); buf_putc(&raw, p[1]); p += 2; continue; }
        if (*p == '$' && (p[1] == '(' || p[1] == '{')) {
            /* nested expansions ride the usual group scanner; scan_group consumes
             * through the closer, so the raw text keeps $ opener inner closer */
            p++;
            char opener2 = *p;
            char *inner = scan_group(&p, opener2);
            if (!inner) { buf_free(&raw); return NULL; }
            buf_putc(&raw, '$');
            buf_putc(&raw, opener2);
            buf_puts(&raw, inner);
            buf_putc(&raw, opener2 == '(' ? ')' : '}');
            free(inner);
            continue;
        }
        buf_putc(&raw, *p++);
    }
    if (*p != ']') { buf_free(&raw); return NULL; }
    p++;
    *pp = p;
    return buf_take(&raw);
}

/* scans a slice offset/length word up to ':' or '}', nested-expansion aware */
static char *scan_slice_word(const char **pp) {
    const char *p = *pp;
    Buf raw; buf_init(&raw);
    while (*p && *p != ':' && *p != '}') {
        if (*p == '\\' && p[1]) { buf_putc(&raw, *p); buf_putc(&raw, p[1]); p += 2; continue; }
        if (*p == '$' && (p[1] == '(' || p[1] == '{')) {
            p++;
            char opener2 = *p;
            char *inner = scan_group(&p, opener2);
            if (!inner) { buf_free(&raw); return NULL; }
            buf_putc(&raw, '$');
            buf_putc(&raw, opener2);
            buf_puts(&raw, inner);
            buf_putc(&raw, opener2 == '(' ? ')' : '}');
            free(inner);
            continue;
        }
        buf_putc(&raw, *p++);
    }
    if (!*p) { buf_free(&raw); return NULL; }
    *pp = p;
    return buf_take(&raw);
}

/* bash evaluates a slice offset/length word arithmetically after $-expansion */
static int slice_number(const char *raw, long *val) {
    if (!raw || !*raw) return 0;
    char *x = expand_raw_value(raw);
    if (!x) return 0;
    int ok = 0;
    char *a = wish_arith(x);
    if (a) { *val = strtol(a, NULL, 10); free(a); ok = 1; }
    free(x);
    return ok;
}

/* ${NAME:off[:len]} substring extraction, bash 5.2 probed: a negative offset counts
 * from the end (beyond the length → empty, no error), a negative length takes the
 * text up to |len| from the end (the end before the start is just empty, an end
 * below 0 is the "substring expression < 0" error). Emitted into out. The value
 * core is shared with the array-element forms (${a[0]:o:l}). */
static void emit_substring_value(Buf *out, const char *value, long off, int have_len, long len) {
    long vl = value ? (long)strlen(value) : 0;
    long start = off < 0 ? vl + off : off;
    long end = start;
    if (start >= 0 && start <= vl) {
        if (have_len) {
            if (len < 0) {
                end = vl + len;
                if (end < 0) {
                    /* bash 5.2 probed: an end below 0 aborts the command (rc 1) — but
                     * only when the parameter is SET; an unset name is the quiet empty */
                    if (value) {
                        wish_expand_fail("%ld: substring expression < 0", len);
                        return;
                    }
                    end = start;
                } else if (end < start) end = start;
            } else {
                end = start + len;
                if (end > vl) end = vl;
            }
        } else {
            end = vl;
        }
        if (end > start) buf_putn(out, value + start, (size_t)(end - start));
    }
}

static void emit_substring(Buf *out, const char *nm, long off, int have_len, long len) {
    emit_substring_value(out, shell_getenv(nm), off, have_len, len);
}

/* the $@ view of a value list: "${@...}" in dquote is one field per element, bare
 * (or ${*...}) joins with spaces and splits per quoting — bash's "$@" rule */
static void emit_at_view(Fielder *f, Buf *out, int at, int from_dquote, char **vals, size_t n) {
    if (from_dquote && at) {
        walk_flush(f, out, from_dquote);
        fe_each(f, vals, n);
    } else {
        for (size_t i = 0; i < n; i++) {
            if (i) buf_putc(out, ' ');
            buf_puts(out, vals[i]);
        }
        f->saw_at = 1;
    }
}

/* ${@:off[:len]} / ${*:off[:len]} — positional-parameter slices (r34). The walk is
 * [$0, $1, .. $N] RAW, so offset 0 starts at $0 (bash probed: "${@:0}" is the script
 * name plus every argument), a negative offset counts from that span, beyond the span
 * is empty and quiet, and a negative length aborts the command (rc 1). "${@:o:l}" in
 * double quotes emits one field per element (bash's "$@" rule); otherwise the values
 * join with spaces and split per quoting, like $*. */
static void emit_positional_slice(Fielder *f, Buf *out, int at, int from_dquote,
                                  long off, int have_len, long len) {
    long span = g_ctx.args ? (long)g_ctx.nargs : 0; /* args[0] is $0: the span counts it */
    long start = off < 0 ? span + off : off;
    if (start < 0) start = span; /* a negative offset beyond the span is empty (bash probed) */
    /* the same read-only-when-readable rule as the array slices (bash probed) */
    if (have_len && len < 0 && start < span) {
        wish_expand_fail("%ld: substring expression < 0", len);
        return;
    }
    Vec vals; vec_init(&vals); /* owned copies */
    long printed = 0;
    for (long k = start; k < span && (!have_len || printed < len); k++) {
        if (g_ctx.args && g_ctx.args[k]) vec_push(&vals, wish_strdup(g_ctx.args[k]));
        printed++; /* raw walk: positions occupy even when empty, like array holes */
    }
    if (from_dquote && at) {
        walk_flush(f, out, from_dquote);
        fe_each(f, vals.v, vals.n);
    } else {
        for (size_t i = 0; i < vals.n; i++) {
            if (i) buf_putc(out, ' ');
            buf_puts(out, vals.v[i]);
        }
        f->saw_at = 1;
    }
    vec_free(&vals);
}

/* ${arr[@]:off[:len]} / ${arr[*]:off[:len]} — the slice walks RAW indices from the
 * start (holes print nothing but still occupy the walk, bash probed), a negative
 * offset counts from the span (one greater than the highest set index), a negative
 * length ABORTS the command since r34 (bash's rc 1), and a scalar name slices as a
 * string (bash's ${s[*]:1:2} rule). */
static void emit_array_slice(Fielder *f, Buf *out, const char *nm, int at, int from_dquote,
                             long off, int have_len, long len) {
    if (!wish_array_exists(nm)) { /* a scalar slices as a string */
        emit_substring(out, nm, off, have_len, len);
        if (!at || !from_dquote) f->saw_at = 1;
        return;
    }
    long span = wish_array_span(nm);
    if (span < 0) span = 0;
    long start = off < 0 ? span + off : off;
    if (start < 0) return; /* a negative offset beyond the span is empty (bash probed) */
    /* bash 5.2 probed: the negative-length abort only fires when the slice would READ
     * something — a start at or past the span is the quiet empty, whatever the length */
    if (have_len && len < 0 && start < span) {
        wish_expand_fail("%ld: substring expression < 0", len);
        return;
    }
    Vec vals; vec_init(&vals); /* owned copies */
    long printed = 0;
    for (long k = start; k < span && (!have_len || printed < len); k++) {
        const char *e = wish_array_get_elem(nm, k);
        if (!e) continue; /* a hole prints nothing but still occupies the raw walk */
        vec_push(&vals, wish_strdup(e));
        printed++;
    }
    if (from_dquote && at) {
        /* "${arr[@]:o:l}": one field per element, empty elements included */
        walk_flush(f, out, from_dquote);
        fe_each(f, vals.v, vals.n);
    } else {
        for (size_t i = 0; i < vals.n; i++) { /* joined with spaces, then split/glued per quoting */
            if (i) buf_putc(out, ' ');
            buf_puts(out, vals.v[i]);
        }
        f->saw_at = 1;
    }
    vec_free(&vals);
}

/* ${NAME...} — pp points AT '{'; the substitution lands in *out; pp lands past '}'.
 * f/from_dquote let "${arr[@]}" emit one field per element (bash's "$@" rule). */
static void expand_brace(Fielder *f, Buf *out, const char **pp, int from_dquote) {
    const char *p = *pp + 1; /* past { */
    int had_colon = 0; /* ':' glued to an operator: bash's null-or-unset trigger (the bare
                        * forms trigger on UNSET only, bash's ${x-w} / ${x?w} rules) */
    if (*p == '#') { /* ${#NAME} — the length (also ${#@} / ${#*}) */
        p++;
        Buf name; buf_init(&name);
        while (name_char(*p) || *p == '@' || *p == '*' || *p == '?' || *p == '!') buf_putc(&name, *p++);
        char *nm = buf_take(&name);
        int count = -1;
        if (!strcmp(nm, "@") || !strcmp(nm, "*")) {
            /* ${#@} / ${#*} is $# — the COUNT of the positional parameters (bash
             * probed: set -- "" x gives 2), not the length of the $* join */
            count = g_ctx.nargs > 1 ? g_ctx.nargs - 1 : 0;
        } else if (*p == '[') { /* ${#arr[N]} or ${#arr[@]} */
            char *sub = scan_subscript(&p);
            if (!sub) { free(nm); fputs("wish: unterminated array subscript\n", stderr); while (*p && *p != '}') p++; if (*p) p++; *pp = p; return; }
            if (!strcmp(sub, "@") || !strcmp(sub, "*")) {
                count = wish_array_count(nm);
                if (count < 0) { /* a scalar name reads as one element, bash's rule */
                    const char *v = shell_getenv(nm);
                    count = v ? 1 : 0;
                }
            } else { /* the subscript is arithmetic: digits, $i, i+1, a bare name — bash's rule */
                long idx = -2;
                int parsed = 0;
                const char *d = sub;
                if (*d >= '0' && *d <= '9') {
                    idx = strtol(d, NULL, 10);
                    parsed = 1;
                } else if (*d) {
                    char *a = wish_arith(sub);
                    if (a) { idx = strtol(a, NULL, 10); free(a); parsed = 1; }
                }
                if (parsed && idx < 0) {
                    /* a negative subscript counts from the span (bash 5.2 probed) */
                    long r = wish_array_resolve(nm, idx);
                    if (r < 0) fprintf(stderr, "wish: %s: bad array subscript\n", nm);
                    else idx = r;
                }
                const char *e = idx >= 0 ? wish_array_get_elem(nm, idx) : NULL;
                if (e) count = (int)strlen(e);
                else {
                    const char *v = shell_getenv(nm); /* a scalar answers at index 0 only */
                    if (idx == 0 && !wish_array_exists(nm) && v) count = (int)strlen(v);
                    else count = 0;
                }
            }
            free(sub);
        }
        else if (!strcmp(nm, "@") || !strcmp(nm, "*")) count = g_ctx.args ? g_ctx.nargs - 1 : 0;
        else if (nm[0] >= '0' && nm[0] <= '9') {
            long idx = strtol(nm, NULL, 10);
            if (g_ctx.args && idx >= 0 && idx < (long)g_ctx.nargs && g_ctx.args[idx]) count = (int)strlen(g_ctx.args[idx]);
        } else {
            const char *v = shell_getenv(nm);
            count = v ? (int)strlen(v) : 0;
        }
        free(nm);
        if (*p == '}') {
            char n[32];
            snprintf(n, sizeof n, "%d", count < 0 ? 0 : count);
            buf_puts(out, n);
            *pp = p + 1;
            return;
        }
        fputs("wish: unsupported ${#...} form\n", stderr);
        while (*p && *p != '}') p++;
        if (*p) p++;
        *pp = p;
        return;
    }
    Buf name; buf_init(&name);
    /* the specials (@ * ? ! $) count only as the WHOLE name (bash's ${?} ${@} ${!});
     * after a real name a '?' is the ${x?msg} operator, not part of the name (r34) */
    while (name_char(*p) || (!name.len && (*p == '@' || *p == '*' || *p == '?' || *p == '!' || *p == '$')))
        buf_putc(&name, *p++);
    char *nm = buf_take(&name);
    if (!nm[0]) { /* a lone ${ : literal */
        free(nm);
        buf_puts(out, "${");
        *pp = *pp + 1;
        return;
    }
    if ((!strcmp(nm, "@") || !strcmp(nm, "*")) && *p == ':') { /* positional-parameter forms (r34) */
        int at = (nm[0] == '@');
        if (!(p[1] == '-' || p[1] == '=' || p[1] == '+' || p[1] == '?')) {
            /* ${@:o[:l]} — the positional slice. A ':' glued straight onto -/=/+/?
             * is bash's operator instead (the r33 lesson: "${a[@]:-1}" is never a
             * negative offset), so only the unglued colon reaches here. */
            p++;
            char *oraw = scan_slice_word(&p);
            long off = 0, len = 0;
            int have_len = 0;
            if (!oraw || !slice_number(oraw, &off)) {
                wish_expand_fail("%s: substring expression < 0", nm);
                free(oraw); free(nm);
                while (*p && *p != '}') p++;
                if (*p) p++;
                *pp = p;
                return;
            }
            free(oraw);
            if (*p == ':') {
                p++;
                char *lraw = scan_slice_word(&p);
                if (!lraw || !slice_number(lraw, &len)) {
                    wish_expand_fail("%s: substring expression < 0", nm);
                    free(lraw); free(nm);
                    while (*p && *p != '}') p++;
                    if (*p) p++;
                    *pp = p;
                    return;
                }
                free(lraw);
                have_len = 1;
            }
            emit_positional_slice(f, out, at, from_dquote, off, have_len, len);
            free(nm);
            if (*p == '}') { *pp = p + 1; return; }
            fputs("wish: unsupported ${...} form\n", stderr);
            while (*p && *p != '}') p++;
            if (*p) p++;
            *pp = p;
            return;
        }
        if (p[1] == '-' || p[1] == '+' || p[1] == '=' || p[1] == '?') {
            /* ${@:-w} ${@:+w} ${@:=w} ${@:?w} run on the $* view, bash probed: the
             * value when positionals exist, the operator word when they do not */
            char op = p[1];
            p += 2;
            char *raw = scan_word_to_brace(&p); /* consumes the closing } */
            if (!raw) { free(nm); fputs("wish: unterminated ${\n", stderr); *pp = p; return; }
            char *w = expand_raw_value(raw); /* the operator word expands too */
            free(raw);
            Vec vals; vec_init(&vals); /* owned copies of $1.. */
            for (int i = 1; g_ctx.args && i < g_ctx.nargs; i++)
                if (g_ctx.args[i]) vec_push(&vals, wish_strdup(g_ctx.args[i]));
            int nonempty = 0;
            for (size_t i = 0; i < vals.n; i++) if (vals.v[i] && vals.v[i][0]) { nonempty = 1; break; }
            const char *atname = at ? "$@" : "$*";
            if (op == '-') {
                if (nonempty) emit_at_view(f, out, at, from_dquote, vals.v, vals.n);
                else buf_puts(out, w); /* no positionals: the default word, glued */
            } else if (op == '+') {
                if (nonempty) buf_puts(out, w);
                else if (from_dquote && at) { /* null "$@" keeps bash's one empty field */
                    walk_flush(f, out, from_dquote);
                    fe_each(f, vals.v, vals.n);
                }
            } else if (op == '=') {
                if (nonempty) emit_at_view(f, out, at, from_dquote, vals.v, vals.n);
                else wish_expand_fail("%s: cannot assign in this way", atname); /* bash probed */
            } else { /* '?' */
                if (nonempty) emit_at_view(f, out, at, from_dquote, vals.v, vals.n);
                else {
                    wish_expand_fail("%s: %s", at ? "@" : "*", *w ? w : "parameter null or not set");
                    g_script_exit = 1; /* the ? rule ends a script, like bash */
                }
            }
            vec_free(&vals);
            free(w);
            free(nm);
            *pp = p;
            return;
        }
    }
    if (*p == '[') { /* ${arr[...]} — an array reference, with :off[:len] slicing */
        char *sub = scan_subscript(&p);
        if (!sub) { free(nm); fputs("wish: unterminated array subscript\n", stderr); while (*p && *p != '}') p++; if (*p) p++; *pp = p; return; }
        if (*p == '}' || *p == ':') {
            long off = 0, len = 0, have_slice = 0, have_len = 0;
            int at_or_star = !strcmp(sub, "@") || !strcmp(sub, "*");
            int op_glued = (*p == ':' && (p[1] == '-' || p[1] == '=' || p[1] == '+' || p[1] == '?'));
            if (*p == ':' && at_or_star && !op_glued) { /* ${arr[@]:off[:len]} — the slice forms.
                 * A ':' glued onto an operator is bash's ${arr[@]:-w} instead (the r33
                 * lesson: "${a[@]:-1}" is the default operator, never a negative offset) */
                p++;
                char *oraw = scan_slice_word(&p);
                if (!oraw || !slice_number(oraw, &off)) {
                    wish_expand_fail("%s: substring expression < 0", nm);
                    free(oraw); free(sub); free(nm);
                    while (*p && *p != '}') p++;
                    if (*p) p++;
                    *pp = p;
                    return;
                }
                free(oraw);
                if (*p == ':') {
                    p++;
                    char *lraw = scan_slice_word(&p);
                    if (!lraw || !slice_number(lraw, &len)) {
                        wish_expand_fail("%s: substring expression < 0", nm);
                        free(lraw); free(sub); free(nm);
                        while (*p && *p != '}') p++;
                        if (*p) p++;
                        *pp = p;
                        return;
                    }
                    free(lraw);
                    have_len = 1;
                }
                have_slice = 1;
            }
            if (!at_or_star && *p == ':') { /* the ':' belongs to the element forms below */
                have_slice = 0;
            }
            if (at_or_star) {
                if (have_slice) {
                    emit_array_slice(f, out, nm, sub[0] == '@', from_dquote, off, (int)have_len, len);
                } else if (op_glued && (p[1] == '-' || p[1] == '+' || p[1] == '=' || p[1] == '?')) {
                    /* ${arr[@]:-w} and friends: the operator sees the array's $@ view
                     * (bash probed: "x y" for a=(x y)); an unset name falls back to the
                     * scalar rules (${a[@]:-w} IS ${a:-w} there); on an EMPTY array the
                     * '=' and '?' forms are bash's own errors, probed on 5.2 */
                    char op = p[1];
                    p += 2;
                    char *raw = scan_word_to_brace(&p); /* consumes the closing } */
                    if (!raw) { free(sub); free(nm); fputs("wish: unterminated ${\n", stderr); *pp = p; return; }
                    char *w = expand_raw_value(raw);
                    free(raw);
                    if (!wish_array_exists(nm)) { /* the scalar operator rules */
                        const char *value = shell_getenv(nm);
                        int set = value && *value;
                        int unset = (value == NULL);
                        if (op == '-') buf_puts(out, (had_colon ? set : !unset) ? value : w);
                        else if (op == '+') { if (had_colon ? set : !unset) buf_puts(out, w); }
                        else if (op == '=') {
                            if (had_colon ? !set : unset) { shell_setenv(nm, w); buf_puts(out, w); }
                            else buf_puts(out, value);
                        } else {
                            if (had_colon ? !set : unset) {
                                wish_expand_fail("%s: %s", nm, *w ? w : "parameter null or not set");
                                g_script_exit = 1;
                            } else buf_puts(out, value);
                        }
                        free(w);
                        free(sub);
                        free(nm);
                        *pp = p;
                        return;
                    }
                    char **vals = NULL;
                    int nvals = array_view(nm, &vals);
                    int nonempty = 0;
                    for (int i = 0; i < nvals; i++) if (vals[i] && vals[i][0]) { nonempty = 1; break; }
                    int atsub = (sub[0] == '@');
                    if (op == '-') {
                        if (nonempty) emit_at_view(f, out, atsub, from_dquote, vals, (size_t)nvals);
                        else buf_puts(out, w);
                    } else if (op == '+') {
                        if (nonempty) buf_puts(out, w);
                        else if (from_dquote && atsub) { /* null "${a[@]}" keeps the empty field */
                            walk_flush(f, out, from_dquote);
                            fe_each(f, vals, (size_t)nvals);
                        }
                    } else if (op == '=') {
                        if (nonempty) emit_at_view(f, out, atsub, from_dquote, vals, (size_t)nvals);
                        else wish_expand_fail("%s[@]: bad array subscript", nm); /* bash probed */
                    } else { /* '?' */
                        if (nonempty) emit_at_view(f, out, atsub, from_dquote, vals, (size_t)nvals);
                        else {
                            wish_expand_fail("%s[@]: %s", nm, *w ? w : "parameter null or not set");
                            g_script_exit = 1; /* the ? rule ends a script, like bash */
                        }
                    }
                    free(vals);
                    free(w);
                    free(sub);
                    free(nm);
                    *pp = p;
                    return;
                } else {
                    char **vals = NULL;
                    int nvals = array_view(nm, &vals);
                    if (from_dquote && sub[0] == '@') {
                        /* "${arr[@]}": one field per element, empty elements included */
                        walk_flush(f, out, from_dquote);
                        fe_each(f, vals, (size_t)nvals);
                    } else {
                        for (int i = 0; i < nvals; i++) { /* joined with spaces, then split/glued per quoting */
                            if (i) buf_putc(out, ' ');
                            buf_puts(out, vals[i]);
                        }
                        f->saw_at = 1;
                    }
                    free(vals);
                }
            } else {
                long idx = -2;
                int parsed = 0;
                const char *d = sub;
                if (*d >= '0' && *d <= '9') {
                    idx = strtol(d, NULL, 10); /* the fast path */
                    parsed = 1;
                } else if (*d) {
                    /* the subscript is arithmetic: $i, i+1, a bare name — bash's rule */
                    char *a = wish_arith(sub);
                    if (a) { idx = strtol(a, NULL, 10); free(a); parsed = 1; }
                }
                if (parsed && idx < 0) {
                    /* a negative subscript counts from the span (bash 5.2 probed);
                     * beyond it is bash's "bad array subscript" error */
                    long r = wish_array_resolve(nm, idx);
                    if (r < 0) fprintf(stderr, "wish: %s: bad array subscript\n", nm);
                    else idx = r;
                }
                if (*p == ':') {
                    /* ${a[N]:-w} and ${a[N]:o[:l]} run on the ELEMENT value (bash
                     * probed); := :+: ? on an element stay honest rejections */
                    p++;
                    const char *ev = NULL;
                    if (idx >= 0) ev = wish_array_get_elem(nm, idx);
                    else if (idx == 0 && !wish_array_exists(nm)) ev = shell_getenv(nm);
                    if (*p == '-' || *p == '=' || *p == '+' || *p == '?') {
                        if (*p != '-') {
                            free(sub);
                            free(nm);
                            fputs("wish: unsupported ${arr[...]} form\n", stderr);
                            while (*p && *p != '}') p++;
                            if (*p) p++;
                            *pp = p;
                            return;
                        }
                        p++;
                        char *raw = scan_word_to_brace(&p); /* consumes the closing } */
                        if (!raw) { free(sub); free(nm); fputs("wish: unterminated ${\n", stderr); *pp = p; return; }
                        char *w = expand_raw_value(raw);
                        free(raw);
                        if (ev && *ev) buf_puts(out, ev);
                        else buf_puts(out, w);
                        free(w);
                        free(sub);
                        free(nm);
                        *pp = p;
                        return;
                    } else {
                        char *oraw = scan_slice_word(&p);
                        long off = 0, len = 0;
                        int have_len = 0;
                        if (!oraw || !slice_number(oraw, &off)) {
                            wish_expand_fail("%s: substring expression < 0", nm);
                            free(oraw); free(sub); free(nm);
                            while (*p && *p != '}') p++;
                            if (*p) p++;
                            *pp = p;
                            return;
                        }
                        free(oraw);
                        if (*p == ':') {
                            p++;
                            char *lraw = scan_slice_word(&p);
                            if (!lraw || !slice_number(lraw, &len)) {
                                wish_expand_fail("%s: substring expression < 0", nm);
                                free(lraw); free(sub); free(nm);
                                while (*p && *p != '}') p++;
                                if (*p) p++;
                                *pp = p;
                                return;
                            }
                            free(lraw);
                            have_len = 1;
                        }
                        emit_substring_value(out, ev, off, have_len, len);
                    }
                    free(sub);
                    free(nm);
                    if (*p == '}') { *pp = p + 1; return; }
                    fputs("wish: unsupported ${arr[...]} form\n", stderr);
                    while (*p && *p != '}') p++;
                    if (*p) p++;
                    *pp = p;
                    return;
                }
                if (idx >= 0) {
                    const char *e = wish_array_get_elem(nm, idx);
                    if (e) buf_puts(out, e);
                    else if (idx == 0 && !wish_array_exists(nm)) { /* a scalar answers at index 0 only */
                        const char *v = shell_getenv(nm);
                        if (v) buf_puts(out, v);
                    }
                } else if (!parsed && *sub) {
                    fprintf(stderr, "wish: %s[%s]: bad array subscript\n", nm, sub);
                }
            }
            free(sub);
            free(nm);
            if (*p == '}') { *pp = p + 1; return; }
            fputs("wish: unsupported ${arr[...]} form\n", stderr);
            while (*p && *p != '}') p++;
            if (*p) p++;
            *pp = p;
            return;
        }
        free(sub);
        free(nm);
        fputs("wish: unsupported ${arr[...]} form\n", stderr);
        while (*p && *p != '}') p++;
        if (*p) p++;
        *pp = p;
        return;
    }
    if (*p == '}') { /* plain ${NAME} — specials (? $ ! @ * digits) resolve in-process */
        if (nm[0] == '?' || nm[0] == '$' || nm[0] == '!' || (nm[0] >= '0' && nm[0] <= '9') || !strcmp(nm, "@") || !strcmp(nm, "*")) {
            char *v = special_value(nm);
            buf_puts(out, v);
            free(v);
        } else {
            const char *v = shell_getenv(nm);
            if (v) buf_puts(out, v);
        }
        free(nm);
        *pp = p + 1;
        return;
    }
    /* operator forms */
    char op = 0;
    int longest = 0;
    if (*p == ':') {
        p++;
        if (*p == '-' || *p == '=' || *p == '+' || *p == '?') { op = *p++; had_colon = 1; }
        else { /* ${NAME:off[:len]} — substring extraction, bash-probed */
            char *oraw = scan_slice_word(&p);
            long off = 0, len = 0;
            int have_len = 0;
            if (!oraw || !slice_number(oraw, &off)) {
                wish_expand_fail("%s: substring expression < 0", nm);
                free(oraw); free(nm);
                while (*p && *p != '}') p++;
                if (*p) p++;
                *pp = p;
                return;
            }
            free(oraw);
            if (*p == ':') {
                p++;
                char *lraw = scan_slice_word(&p);
                if (!lraw || !slice_number(lraw, &len)) {
                    wish_expand_fail("%s: substring expression < 0", nm);
                    free(lraw); free(nm);
                    while (*p && *p != '}') p++;
                    if (*p) p++;
                    *pp = p;
                    return;
                }
                free(lraw);
                have_len = 1;
            }
            if (*p != '}') {
                free(nm);
                fputs("wish: unsupported ${...} form\n", stderr);
                while (*p && *p != '}') p++;
                if (*p) p++;
                *pp = p;
                return;
            }
            emit_substring(out, nm, off, have_len, len);
            free(nm);
            *pp = p + 1;
            return;
        }
    } else if (*p == '?' || *p == '-' || *p == '=' || *p == '+') {
        op = *p++; /* the bare ${x?w} / ${x-w} / ${x=w} / ${x+w} forms (no colon) */
    } else if (*p == '#' || *p == '%') {
        op = *p;
        p++;
        if (*p == op) { longest = 1; p++; }
    } else {
        free(nm);
        fputs("wish: unsupported ${...} form\n", stderr);
        while (*p && *p != '}') p++;
        if (*p) p++;
        *pp = p;
        return;
    }
    char *raw = scan_word_to_brace(&p);
    if (!raw) { free(nm); fputs("wish: unterminated ${\n", stderr); *pp = p; return; }
    char *w = expand_raw_value(raw); /* the operator word expands too */
    free(raw);
    const char *value = shell_getenv(nm);
    int set = value && *value;   /* set AND non-null */
    int unset = (value == NULL); /* the bare forms trigger on unset only */
    switch (op) {
        case '-': buf_puts(out, (had_colon ? set : !unset) ? value : w); break;
        case '=':
            if (had_colon ? !set : unset) { shell_setenv(nm, w); buf_puts(out, w); }
            else buf_puts(out, value);
            break;
        case '+': if (had_colon ? set : !unset) buf_puts(out, w); break;
        case '?':
            if (had_colon ? !set : unset) {
                /* r34: the abort — bash prints "name: msg", skips the command with rc 1
                 * and ENDS a non-interactive script (probed: script rc 1, nothing after) */
                wish_expand_fail("%s: %s", nm, *w ? w : "parameter null or not set");
                g_script_exit = 1;
            } else buf_puts(out, value);
            break;
        case '#': case '%': {
            char *empty = wish_strdup("");
            char *v0 = set ? wish_strdup(value) : empty;
            char *r = trim_pat(v0, w, op == '%', longest);
            buf_puts(out, r);
            free(r); free(v0); free(empty);
            break;
        }
    }
    free(w);
    free(nm);
    *pp = p;
}

/* the walker: expands one part's text into the fielder.
 * from_dquote: results glue (double quotes never split); bare results split on IFS. */
static void expand_walk(Fielder *f, const char *s, int from_dquote) {
    Buf run; buf_init(&run);
#define WALK_FLUSH() walk_flush(f, &run, from_dquote)
    for (const char *p = s; *p;) {
        if (*p != '$' && *p != '`') { buf_putc(&run, *p++); continue; }
        if (*p == '`') { /* backtick command substitution */
            const char *q = p;
            char *inner = scan_group(&q, '`');
            if (!inner) { fputs("wish: unterminated ` command\n", stderr); buf_putc(&run, *p++); continue; }
            char *cap = wish_capture(inner);
            free(inner);
            if (cap) { buf_puts(&run, cap); free(cap); }
            p = q;
            continue;
        }
        p++; /* past $ */
        if (*p == '@') { /* $@ */
            WALK_FLUSH();
            if (from_dquote) fe_at(f);
            else { /* bare $@ joins like $* and splits */
                Buf j; buf_init(&j);
                for (int i = 1; g_ctx.args && i < g_ctx.nargs; i++) { if (i > 1) buf_putc(&j, ' '); buf_puts(&j, g_ctx.args[i]); }
                char *js = buf_take(&j);
                fe_split(f, js);
                free(js);
                f->saw_at = 1;
            }
            p++;
            continue;
        }
        if (*p == '*') { /* $*: the arguments joined with spaces */
            for (int i = 1; g_ctx.args && i < g_ctx.nargs; i++) {
                if (i > 1) buf_putc(&run, ' ');
                buf_puts(&run, g_ctx.args[i]);
            }
            p++;
            continue;
        }
        if (*p == '$') { /* $$ */
            char n[32];
            snprintf(n, sizeof n, "%lu", g_ctx.pid);
            buf_puts(&run, n);
            p++;
            continue;
        }
        if (*p == '?') { /* $? */
            char n[32];
            snprintf(n, sizeof n, "%d", g_ctx.last_status);
            buf_puts(&run, n);
            p++;
            continue;
        }
        if (*p == '!') { /* $! */
            char n[32];
            snprintf(n, sizeof n, "%lu", g_ctx.last_bg);
            buf_puts(&run, n);
            p++;
            continue;
        }
        if (*p == '#') { /* $# */
            char n[32];
            snprintf(n, sizeof n, "%d", g_ctx.args ? g_ctx.nargs - 1 : 0);
            buf_puts(&run, n);
            p++;
            continue;
        }
        if (*p == '{') { /* ${...} */
            expand_brace(f, &run, &p, from_dquote);
            continue;
        }
        if (*p == '(') { /* $( command substitution ) or $(( arithmetic )) */
            int is_arith = (p[1] == '(');
            const char *q = p;
            char *inner = scan_group(&q, '(');
            if (!inner) { fputs("wish: unterminated $(\n", stderr); buf_putc(&run, '$'); p++; continue; }
            if (is_arith) {
                /* scan_group returns "(expr)": strip the outer parens */
                size_t n = strlen(inner);
                char *expr = wish_strdup(n >= 2 ? inner + 1 : inner);
                if (n >= 2) expr[n - 2] = 0;
                char *val = wish_arith(expr);
                free(expr);
                if (val) { buf_puts(&run, val); free(val); }
            } else {
                char *cap = wish_capture(inner);
                if (cap) { buf_puts(&run, cap); free(cap); }
            }
            free(inner);
            p = q;
            continue;
        }
        if (*p >= '0' && *p <= '9') { /* positional parameters $0..$9 */
            int i = *p - '0';
            if (g_ctx.args && i < g_ctx.nargs) buf_puts(&run, g_ctx.args[i]);
            p++;
            continue;
        }
        if (name_start(*p)) { /* $NAME */
            Buf name; buf_init(&name);
            while (name_char(*p)) buf_putc(&name, *p++);
            char *n = buf_take(&name);
            const char *v = shell_getenv(n);
            if (v) buf_puts(&run, v);
            free(n);
            continue;
        }
        buf_putc(&run, '$'); /* a lone $: literal */
    }
    WALK_FLUSH();
#undef WALK_FLUSH
    buf_free(&run);
}

/* ------------------------------------------------------- word entries --- */

/* expands a leading ~ on a part text into HOME (USERPROFILE first on Windows); returns a
 * malloc'd replacement text or NULL when no tilde applies */
static char *tilde_part(const char *text) {
    if (text[0] != '~' || (text[1] && text[1] != '/')) return NULL;
    const char *home = shell_getenv("HOME");
#ifdef _WIN32
    if (!home || !*home) home = shell_getenv("USERPROFILE");
#else
    (void)0;
#endif
    if (!home || !*home) return NULL;
    Buf b; buf_init(&b);
    buf_puts(&b, home);
    buf_puts(&b, text + 1);
    return buf_take(&b);
}

/* bash field algorithm: one word becomes zero or more fields */
void expand_word_fields(const Word *w, Vec *fields) {
    Fielder f;
    fe_init(&f, fields, 1);
    if (!w) { fe_finish(&f, 0); return; }
    int first = 1;
    for (Part *p = w->head; p; p = p->next, first = 0) {
        const char *text = p->text;
        char *til = NULL;
        if (first && !(p->flags & P_LITERAL) && !(p->flags & P_DQUOTE)) {
            til = tilde_part(text);
            if (til) text = til;
        }
        if (p->flags & P_LITERAL) fe_append(&f, text);
        else expand_walk(&f, text, (p->flags & P_DQUOTE) ? 1 : 0);
        free(til);
    }
    fe_finish(&f, w->quoted);
}

/* one word into exactly one string (redirection targets: never split, tilde applies) */
char *expand_word(const Word *w) {
    Vec fields; vec_init(&fields);
    Fielder f;
    fe_init(&f, &fields, 0);
    if (w) {
        int first = 1;
        for (Part *p = w->head; p; p = p->next, first = 0) {
            const char *text = p->text;
            char *til = NULL;
            if (first && !(p->flags & (P_LITERAL | P_DQUOTE))) {
                til = tilde_part(text);
                if (til) text = til;
            }
            if (p->flags & P_LITERAL) fe_append(&f, text);
            else expand_walk(&f, text, 0);
            free(til);
        }
    }
    fe_finish(&f, w ? w->quoted : 0);
    Buf joined; buf_init(&joined);
    for (size_t i = 0; i < fields.n; i++) { if (i) buf_putc(&joined, ' '); buf_puts(&joined, fields.v[i]); }
    vec_free(&fields);
    return buf_take(&joined);
}

/* ------------------------------------------------ positional parameters --- */

static char **g_args_owned = NULL;
static int g_args_n = 0; /* the number of slots including $0 */

void ctx_set_args(char *const *args, int n) {
    for (int i = 0; i < g_args_n; i++) free(g_args_owned[i]);
    char **nv = (char **)calloc((size_t)n + 1, sizeof(char *));
    if (!nv) { fputs("wish: out of memory\n", stderr); exit(2); }
    for (int i = 0; i < n; i++) nv[i] = wish_strdup(args[i]);
    free(g_args_owned);
    g_args_owned = nv;
    g_args_n = n;
    g_ctx.args = nv;
    g_ctx.nargs = n;
}

void ctx_shift(int n) {
    if (n <= 0 || g_args_n <= 1) return;
    if (n > g_args_n - 1) n = g_args_n - 1;
    for (int i = 1; i <= n; i++) free(g_args_owned[i]);
    int rest = g_args_n - 1 - n;
    memmove(&g_args_owned[1], &g_args_owned[1 + n], (size_t)rest * sizeof(char *));
    for (int i = 1 + rest; i < g_args_n; i++) g_args_owned[i] = NULL;
    g_args_n -= n;
    g_ctx.nargs = g_args_n;
}
