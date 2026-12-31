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

WishCtx g_ctx = { 0, NULL, 0, 0, 0 };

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

void shell_setenv(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    char *old = env_slot_find(name);
    if (old) {
        size_t need = strlen(name) + strlen(value) + 2;
        if (strlen(old) + 1 >= need) { /* the value fits: rewrite in place, no orphan */
            sprintf(old, "%s=%s", name, value);
            return;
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

/* "$@": each argument becomes its own field, verbatim */
static void fe_at(Fielder *f) {
    f->saw_at = 1;
    for (int i = 1; g_ctx.args && i < g_ctx.nargs; i++) {
        fe_append(f, g_ctx.args[i]);
        if (f->cur.len || f->open) vec_push(f->out, buf_take(&f->cur));
        buf_init(&f->cur);
        f->open = 0;
    }
}

/* end of word: a quoted-but-empty word stays one empty argument ("$@"-less) */
static void fe_finish(Fielder *f, int quoted) {
    if (f->open && (f->cur.len || (quoted && !f->saw_at))) vec_push(f->out, buf_take(&f->cur));
    buf_free(&f->cur);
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

/* ${NAME...} — pp points AT '{'; the substitution lands in *out; pp lands past '}' */
static void expand_brace(Buf *out, const char **pp) {
    const char *p = *pp + 1; /* past { */
    if (*p == '#') { /* ${#NAME} — the length (also ${#@} / ${#*}) */
        p++;
        Buf name; buf_init(&name);
        while (name_char(*p) || *p == '@' || *p == '*' || *p == '?' || *p == '!') buf_putc(&name, *p++);
        char *nm = buf_take(&name);
        int count = -1;
        if (!strcmp(nm, "@") || !strcmp(nm, "*")) count = g_ctx.args ? g_ctx.nargs - 1 : 0;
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
            snprintf(n, sizeof n, "%d", count);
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
    while (name_char(*p) || *p == '@' || *p == '*' || *p == '?' || *p == '!' || *p == '$') buf_putc(&name, *p++);
    char *nm = buf_take(&name);
    if (!nm[0]) { /* a lone ${ : literal */
        free(nm);
        buf_puts(out, "${");
        *pp = *pp + 1;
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
        if (*p == '-' || *p == '=' || *p == '+' || *p == '?') { op = *p++; }
        else { free(nm); fputs("wish: unsupported ${...} form\n", stderr); while (*p && *p != '}') p++; if (*p) p++; *pp = p; return; }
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
    int set = value && *value;
    switch (op) {
        case '-': buf_puts(out, set ? value : w); break;
        case '=':
            if (!set) { shell_setenv(nm, w); buf_puts(out, w); }
            else buf_puts(out, value);
            break;
        case '+': if (set) buf_puts(out, w); break;
        case '?':
            if (!set) fprintf(stderr, "wish: %s: %s\n", nm, *w ? w : "parameter null or not set");
            else buf_puts(out, value);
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
#define WALK_FLUSH() do { \
        if (run.len) { if (from_dquote) fe_append(f, run.s); else fe_split(f, run.s); } \
        else if (from_dquote) f->open = 1; /* "$x" with x unset: one empty argument */ \
        buf_free(&run); buf_init(&run); \
    } while (0)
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
            expand_brace(&run, &p);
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
