/* wish_ctrl.c — the compound-command layer (round 29). Sits in front of the line executor:
 *
 *   run_text(text)  →  scan_next_command()  →  exec_chunk()
 *
 * scan_next_command walks raw text with quote/heredoc awareness and returns the next complete
 * command (compound constructs span lines; heredoc bodies are collected); exec_chunk either
 * dispatches a compound construct (if/for/while/until/case/function/{/(/(() or runs the chunk
 * as a plain line through lex/parse/exec. Everything bash-shaped that is not a pipeline lives
 * here: functions with local frames, break/continue/return unwinding, set -e, arithmetic,
 * [[ ]], and the test [ printf read source eval shift local break continue return builtins.
 * Pure C, no platform code. */
#include "wish.h"

#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h> /* GetFileAttributesW: the test -f/-d/-e/-s/-w checks */
#else
#include <unistd.h> /* access(), for the test -r/-w/-x checks */
#endif


/* -------------------------------------------------------------- shell state --- */

int g_errexit = 0;
int g_fatal = 0;
int g_cond_depth = 0;
int g_break_depth = 0;
int g_continue_depth = 0;
int g_return_flag = 0;
int g_return_status = 0;
int g_func_depth = 0;

/* variable reads honour local frames before the process environment */
typedef struct FrameVar { char *name; char *value; struct FrameVar *next; } FrameVar;
typedef struct Frame { struct Frame *next; FrameVar *vars; } Frame;
static Frame *g_frames = NULL;

/* =========================================================== arrays === */
/* Bash-flavoured arrays: a shell-side table, never in the child environment (bash keeps
 * arrays out of env too). Dense storage with unset holes: a cleared element reads empty
 * and is skipped by [@]/[*] and not counted by ${#arr[@]} (bash's sparse look without
 * the arbitrary-index bookkeeping — an honest, documented subset). */

typedef struct ArrayVar {
    char *name;
    Vec elems; /* char* slots, NULL = an unset hole */
    struct ArrayVar *next;
} ArrayVar;
static ArrayVar *g_arrays = NULL;

/* snapshotted tables for subshell isolation; nesting works because each snapshot takes
 * the live list away and rollback puts it back */
typedef struct ArraySnap { ArrayVar *list; struct ArraySnap *next; } ArraySnap;
static ArraySnap *g_array_snaps = NULL;

static void array_env_remove(const char *name) {
    /* converting a scalar to an array (bash: only one of the two exists per name) */
#ifdef _WIN32
    SetEnvironmentVariableA(name, NULL);
#else
    unsetenv(name);
#endif
}

static ArrayVar *array_find(const char *name) {
    for (ArrayVar *a = g_arrays; a; a = a->next)
        if (!strcmp(a->name, name)) return a;
    return NULL;
}

static ArrayVar *array_get_or_create(const char *name) {
    ArrayVar *a = array_find(name);
    if (a) return a;
    a = (ArrayVar *)calloc(1, sizeof(ArrayVar));
    if (!a) { fputs("wish: out of memory\n", stderr); exit(2); }
    a->name = wish_strdup(name);
    vec_init(&a->elems);
    a->next = g_arrays;
    g_arrays = a;
    array_env_remove(name); /* the scalar copy must not leak to children any more */
    return a;
}

/* parses "base[N]" (digits, a negative index resolves at the call site) from s; 0 ok
 * with the base and index out, -1 when the form is not an array reference at all,
 * -2 when it looks like one but is malformed */
static int array_parse_ref(const char *s, char *base, size_t basen, long *idx) {
    const char *lb = strchr(s, '[');
    if (!lb) return -1;
    size_t nl = (size_t)(lb - s);
    if (nl == 0 || nl >= basen) return -2;
    memcpy(base, s, nl); base[nl] = 0;
    if (!wish_is_name(base)) return -2;
    if (lb[1] == ']') return -2; /* empty subscript */
    char *end = NULL;
    long v = strtol(lb + 1, &end, 10);
    if (!end || *end != ']' || end[1]) return -2;
    /* a negative index is legal: it resolves against the span at the call site */
    *idx = v;
    return 0;
}

/* the read hook shell_getenv uses: a bare array name reads element 0, a NAME[N] form
 * reads that element; NULL when the name is not an array reference that resolves */
static const char *array_lookup(const char *name) {
    char base[128];
    long idx = 0;
    int r = array_parse_ref(name, base, sizeof base, &idx);
    if (r == 0) {
        if (idx < 0) {
            idx = wish_array_resolve(base, idx);
            if (idx < 0) return NULL;
        }
        return wish_array_get_elem(base, idx);
    }
    if (r == -1) { /* plain name: element 0 of an array, if it is one */
        ArrayVar *a = array_find(name);
        if (!a) return NULL;
        for (size_t i = 0; i < a->elems.n; i++)
            if (a->elems.v[i]) return a->elems.v[i];
        return NULL;
    }
    return NULL; /* malformed: not an array concern */
}

int wish_array_exists(const char *name) {
    return array_find(name) != NULL;
}

int wish_array_count(const char *name) {
    ArrayVar *a = array_find(name);
    if (!a) return -1;
    int n = 0;
    for (size_t i = 0; i < a->elems.n; i++)
        if (a->elems.v[i]) n++;
    return n;
}

int wish_array_len(const char *name) {
    ArrayVar *a = array_find(name);
    if (!a) return -1;
    return (int)a->elems.n;
}

/* bash's span for slices and negative subscripts: one greater than the maximum
 * specified (highest SET) index — unset holes at the top lower it (bash 5.2 probed:
 * (a b c d) unset a[3] makes ${a[@]: -1} address index 2). -1 when not an array. */
long wish_array_span(const char *name) {
    ArrayVar *a = array_find(name);
    if (!a) return -1;
    for (size_t i = a->elems.n; i > 0; i--)
        if (a->elems.v[i - 1]) return (long)i;
    return 0;
}

/* a negative subscript counts from the span (bash: "one greater than the maximum
 * specified parameter"); -1 when |idx| exceeds it — the caller decides whether that
 * is the silent-empty slice case or bash's "bad array subscript" error */
long wish_array_resolve(const char *name, long idx) {
    if (idx >= 0) return idx;
    long span = wish_array_span(name);
    if (span < 0) return -1;
    long r = span + idx;
    return r >= 0 ? r : -1;
}

/* ------- declare attributes: integer (-i) and readonly (-r), bash probed -------
 * -i re-evaluates every assigned value arithmetically (declare -i n=3+4 → 7, then
 * plain n=5+1 → 6); -r refuses writes and unset ("readonly variable"). Only what the
 * r32+ table can honestly support: no export/trace/local-attr tracking. */
typedef struct AttrVar {
    char *name;
    int isint;
    int isro;
    struct AttrVar *next;
} AttrVar;
static AttrVar *g_attrs = NULL;

static AttrVar *attr_find(const char *name) {
    for (AttrVar *a = g_attrs; a; a = a->next)
        if (!strcmp(a->name, name)) return a;
    return NULL;
}

static AttrVar *attr_get_or_create(const char *name) {
    AttrVar *a = attr_find(name);
    if (a) return a;
    a = (AttrVar *)calloc(1, sizeof(AttrVar));
    if (!a) { fputs("wish: out of memory\n", stderr); exit(2); }
    a->name = wish_strdup(name);
    a->next = g_attrs;
    g_attrs = a;
    return a;
}

void wish_attr_set_int(const char *name) { attr_get_or_create(name)->isint = 1; }
void wish_attr_set_ro(const char *name) { attr_get_or_create(name)->isro = 1; }
int wish_attr_is_int(const char *name) { AttrVar *a = attr_find(name); return a && a->isint; }
int wish_attr_is_ro(const char *name) { AttrVar *a = attr_find(name); return a && a->isro; }
void wish_attr_drop(const char *name) {
    for (AttrVar **pv = &g_attrs; *pv; pv = &(*pv)->next) {
        if (!strcmp((*pv)->name, name)) {
            AttrVar *a = *pv;
            *pv = a->next;
            free(a->name);
            free(a);
            return;
        }
    }
}

/* the base name of a reference: "arr[3]" → "arr", anything else unchanged */
void wish_attr_base(const char *name, char *base, size_t basen) {
    const char *lb = strchr(name, '[');
    size_t nl = lb ? (size_t)(lb - name) : strlen(name);
    if (nl >= basen) nl = basen - 1;
    memcpy(base, name, nl);
    base[nl] = 0;
}

void wish_array_replace(const char *name, char *const *elems, int n) {
    ArrayVar *a = array_get_or_create(name);
    vec_free(&a->elems); /* frees the old strings and the container */
    vec_init(&a->elems);
    for (int i = 0; i < n; i++)
        vec_push(&a->elems, elems ? wish_strdup(elems[i]) : NULL);
}

void wish_array_append(const char *name, char *const *elems, int n) {
    ArrayVar *a = array_get_or_create(name);
    for (int i = 0; i < n; i++)
        vec_push(&a->elems, elems ? wish_strdup(elems[i]) : NULL);
}

void wish_array_set_elem(const char *name, long idx, const char *value) {
    if (idx < 0) return;
    ArrayVar *a = array_get_or_create(name);
    while ((long)a->elems.n <= idx) vec_push(&a->elems, NULL); /* unset holes */
    free(a->elems.v[idx]);
    a->elems.v[idx] = wish_strdup(value ? value : "");
}

const char *wish_array_get_elem(const char *name, long idx) {
    if (idx < 0) return NULL;
    ArrayVar *a = array_find(name);
    if (!a || (size_t)idx >= a->elems.n) return NULL;
    return a->elems.v[idx];
}

void wish_array_unset(const char *name) {
    for (ArrayVar **pv = &g_arrays; *pv; pv = &(*pv)->next) {
        if (!strcmp((*pv)->name, name)) {
            ArrayVar *a = *pv;
            *pv = a->next;
            vec_free(&a->elems); /* frees the element strings and the container */
            free(a->name);
            free(a);
            return;
        }
    }
}

void wish_array_clear_elem(const char *name, long idx) {
    if (idx < 0) return;
    ArrayVar *a = array_find(name);
    if (!a || (size_t)idx >= a->elems.n) return;
    free(a->elems.v[idx]);
    a->elems.v[idx] = NULL;
}

void wish_array_snapshot(void) {
    ArraySnap *s = (ArraySnap *)calloc(1, sizeof(ArraySnap));
    if (!s) { fputs("wish: out of memory\n", stderr); exit(2); }
    s->list = g_arrays;
    s->next = g_array_snaps;
    g_array_snaps = s;
    g_arrays = NULL; /* the subshell starts from a fresh table */
}

void wish_array_rollback(void) {
    ArraySnap *s = g_array_snaps;
    if (!s) return;
    g_array_snaps = s->next;
    while (g_arrays) { /* free everything the subshell built */
        ArrayVar *a = g_arrays;
        g_arrays = a->next;
        vec_free(&a->elems);
        free(a->name);
        free(a);
    }
    g_arrays = s->list;
    free(s);
}

const char *shell_getenv(const char *name) {
    for (Frame *fr = g_frames; fr; fr = fr->next)
        for (FrameVar *v = fr->vars; v; v = v->next)
            if (!strcmp(v->name, name)) return v->value;
    /* arrays shadow the environment: a bare array name reads its element 0 (bash's
     * ${arr} == ${arr[0]}), a NAME[N] form reads that element */
    const char *av = array_lookup(name);
    if (av) return av;
    return getenv(name);
}

void frame_push(void) {
    Frame *fr = (Frame *)calloc(1, sizeof(Frame));
    if (!fr) { fputs("wish: out of memory\n", stderr); exit(2); }
    fr->next = g_frames;
    g_frames = fr;
}

void frame_pop(void) {
    Frame *fr = g_frames;
    if (!fr) return;
    g_frames = fr->next;
    for (FrameVar *v = fr->vars; v;) { FrameVar *n = v->next; free(v->name); free(v->value); free(v); v = n; }
    free(fr);
}

/* local NAME[=value]: records the name in the current frame; 0 ok, 1 outside a function */
int frame_local(const char *assignment) {
    if (!g_frames) return 1;
    const char *eq = strchr(assignment, '=');
    size_t n = eq ? (size_t)(eq - assignment) : strlen(assignment);
    FrameVar *v = (FrameVar *)calloc(1, sizeof(FrameVar));
    if (!v) { fputs("wish: out of memory\n", stderr); exit(2); }
    v->name = (char *)malloc(n + 1);
    if (!v->name) { fputs("wish: out of memory\n", stderr); exit(2); }
    memcpy(v->name, assignment, n);
    v->name[n] = 0;
    v->value = wish_strdup(eq ? eq + 1 : "");
    FrameVar **pv = &g_frames->vars;
    while (*pv) { /* a later local of the same name replaces the earlier record */
        if (!strcmp((*pv)->name, v->name)) {
            v->next = (*pv)->next;
            free((*pv)->name); free((*pv)->value); free(*pv);
            *pv = v;
            return 0;
        }
        pv = &(*pv)->next;
    }
    v->next = g_frames->vars;
    g_frames->vars = v;
    return 0;
}

int frame_unset(const char *name) {
    for (Frame *fr = g_frames; fr; fr = fr->next)
        for (FrameVar **pv = &fr->vars; *pv; pv = &(*pv)->next)
            if (!strcmp((*pv)->name, name)) {
                FrameVar *v = *pv;
                *pv = v->next;
                free(v->name); free(v->value); free(v);
                return 1;
            }
    return 0;
}

/* ------------------------------------------------------- shell functions --- */

typedef struct Func { char *name; char *body; struct Func *next; } Func;
static Func *g_funcs = NULL;

void func_add(const char *name, char *body) {
    for (Func *f = g_funcs; f; f = f->next)
        if (!strcmp(f->name, name)) { free(f->body); f->body = body; return; }
    Func *f = (Func *)calloc(1, sizeof(Func));
    if (!f) { fputs("wish: out of memory\n", stderr); exit(2); }
    f->name = wish_strdup(name);
    f->body = body;
    f->next = g_funcs;
    g_funcs = f;
}

const char *func_body(const char *name) {
    for (Func *f = g_funcs; f; f = f->next)
        if (!strcmp(f->name, name)) return f->body;
    return NULL;
}

static int run_text_x(const char *text, Vec *pre_heredocs);

/* calls a shell function with the given argv (argv[0] is the function name; $0 stays) */
int run_function(const char *name, char *const *callargs) {
    /* save the positional parameters */
    char **save = (char **)calloc((size_t)g_ctx.nargs + 1, sizeof(char *));
    if (!save) { fputs("wish: out of memory\n", stderr); exit(2); }
    for (int i = 0; i < g_ctx.nargs; i++) save[i] = wish_strdup(g_ctx.args[i]);
    int nsave = g_ctx.nargs;
    /* $0 stays, $1.. become the call arguments */
    Vec nv; vec_init(&nv);
    vec_push(&nv, wish_strdup(nsave > 0 ? save[0] : "wish"));
    for (int i = 1; callargs && callargs[i]; i++) vec_push(&nv, wish_strdup(callargs[i]));
    vec_push(&nv, NULL);
    ctx_set_args(nv.v, (int)nv.n - 1); /* ctx_set_args copies: the vec owns its strings */
    vec_free(&nv);

    frame_push();
    g_func_depth++;
    g_return_flag = 0;
    const char *body = func_body(name);
    int st = body ? run_text_x(body, NULL) : 1;
    g_func_depth--;
    frame_pop();
    g_return_flag = 0;

    ctx_set_args(save, nsave);
    for (int i = 0; i < nsave; i++) free(save[i]);
    free(save);
    return st;
}

/* ============================================== the completeness scanner === */

enum { K_NONE = 0, K_IF, K_FI, K_FOR, K_WHILE, K_UNTIL, K_DO, K_DONE, K_CASE, K_ESAC,
       K_THEN, K_ELSE, K_ELIF, K_FUNCTION, K_OPEN_BRACE, K_CLOSE_BRACE };

/* one shell keyword, or 0; recognizes only bare identifier words */
static int keyword_of(const char *s, size_t *len) {
    static const struct { const char *w; int k; } kw[] = {
        { "if", K_IF }, { "fi", K_FI }, { "for", K_FOR }, { "while", K_WHILE },
        { "until", K_UNTIL }, { "do", K_DO }, { "done", K_DONE }, { "case", K_CASE },
        { "esac", K_ESAC }, { "then", K_THEN }, { "else", K_ELSE }, { "elif", K_ELIF },
        { "function", K_FUNCTION },
    };
    size_t n = 0;
    while (isalnum((unsigned char)s[n]) || s[n] == '_') n++;
    if (!n) return K_NONE;
    for (size_t i = 0; i < sizeof kw / sizeof kw[0]; i++) {
        size_t wl = strlen(kw[i].w);
        if (n == wl && !strncmp(s, kw[i].w, wl)) { *len = n; return kw[i].k; }
    }
    *len = n;
    return K_NONE;
}

/* advances past a $( ... ) / ${ ... } / backtick group; returns 1 when unterminated.
 * Accepts the cursor at the '$' of $( / ${ as well as directly at ( { ` . */
static int skip_group(const char **pp) {
    const char *p = *pp;
    if (*p == '$') {
        p++;
        if (*p != '(' && *p != '{') { *pp = p; return 0; } /* a plain $variable */
    }
    char opener = *p;
    char closer = (opener == '`') ? '`' : (opener == '{' ? '}' : ')');
    int depth = 1;
    p++;
    while (*p) {
        char c = *p;
        if (c == '\\' && p[1]) { p += 2; continue; }
        if (c == '\'' || c == '"') {
            char q = c;
            p++;
            while (*p && *p != q) { if (*p == '\\' && p[1]) p++; else p++; }
            if (!*p) { *pp = p; return 1; }
            p++;
            continue;
        }
        if ((c == '$' && (p[1] == '(' || p[1] == '{')) || c == '`') {
            const char *save = p;
            if (skip_group(&p)) { p = save; *pp = p; return 1; }
            continue;
        }
        if (c == '(' || c == '{') depth++;
        if (c == closer) {
            depth--;
            if (!depth) { p++; *pp = p; return 0; }
        }
        p++;
    }
    *pp = p;
    return 1;
}

typedef struct Heredoc { char *delim; int strip; } Heredoc;

#define MAX_DEPTH 64

/* how many bytes of s form the next complete command. Returns 0 (complete, *end set, heredoc
 * bodies appended to *bodies), 1 (more input is needed), -1 (error, message printed).
 * One chunk is one logical command: a newline ends it, but && || | keep it open across
 * newlines (bash's continuation rule), and ; chains stay inside the one chunk for the parser. */
int scan_next_command(const char *s, size_t *end, Vec *bodies) {
    const char *p = s;
    int kinds[MAX_DEPTH];
    int dp = 0;
    int cmdpos = 1;       /* keywords matter at command positions */
    int saw_heredoc = 0;
    int cont = 0;         /* an open && || | lets the command cross the newline */
    Heredoc pend[16];
    int npend = 0;
    int in_case_body = 0; /* pattern parens are case syntax, not groups */

    for (; *p;) {
        char c = *p;
        if (c == '\\' && p[1]) {
            if (p[1] == '\n' && !p[2]) { *end = (size_t)(p - s); return 1; } /* continuation */
            p += 2;
            continue;
        }
        if (c == '\'') {
            const char *q = strchr(p + 1, '\'');
            if (!q) { *end = (size_t)(p - s); return 1; } /* keep reading across lines */
            p = q + 1;
            continue;
        }
        if (c == '"') {
            p++;
            while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
            if (!*p) { *end = (size_t)(p - s); return 1; }
            p++;
            continue;
        }
        if (c == '#') { /* a comment to the end of the line */
            while (*p && *p != '\n') p++;
            continue;
        }
        if (c == '`' || (c == '$' && (p[1] == '(' || p[1] == '{'))) {
            const char *save = p;
            if (skip_group(&p)) { *end = (size_t)(save - s); return 1; }
            continue;
        }
        if (c == '(' && !in_case_body) { /* a bare ( groups a command list */
            if (dp >= MAX_DEPTH) { fputs("wish: compound nesting too deep\n", stderr); return -1; }
            kinds[dp++] = K_NONE;
            cmdpos = 0;
            p++;
            continue;
        }
        if (c == ')' && !in_case_body) {
            if (dp > 0) dp--;
            cmdpos = 1;
            p++;
            continue;
        }
        if (c == ';' || c == '&' || c == '|' || c == '\n') {
            if (c == '\n' && saw_heredoc) {
                /* collect the pending heredoc bodies after this line */
                p++;
                int failed = 0;
                for (int h = 0; h < npend && !failed; h++) {
                    Buf body; buf_init(&body);
                    int found = 0;
                    for (;;) {
                        const char *eol = strchr(p, '\n');
                        size_t linelen = eol ? (size_t)(eol - p) : strlen(p);
                        Buf line; buf_init(&line);
                        buf_putn(&line, p, linelen);
                        const char *cmp = line.s;
                        if (pend[h].strip) while (*cmp == '\t') cmp++;
                        if (!strcmp(cmp, pend[h].delim)) {
                            found = 1;
                            buf_free(&line);
                            p += linelen + (eol ? 1 : 0);
                            break;
                        }
                        buf_putc(&line, '\n');
                        buf_puts(&body, line.s);
                        buf_free(&line);
                        if (!eol) { p += linelen; break; }
                        p = eol + 1;
                    }
                    free(pend[h].delim);
                    if (!found) { buf_free(&body); failed = 1; break; }
                    vec_push(bodies, buf_take(&body));
                }
                npend = 0;
                saw_heredoc = 0;
                if (failed) { *end = (size_t)(p - s); return 1; } /* the terminator has not arrived */
                cmdpos = 1;
                if (cont) { cont = 0; continue; } /* the open operator swallows the newline */
                if (dp == 0) { *end = (size_t)(p - s); return 0; }
                continue;
            }
            if (c == '\n') {
                if (cont) { cont = 0; cmdpos = 1; p++; continue; } /* a && \n b continues */
                if (dp == 0) { *end = (size_t)(p + 1 - s); return 0; }
                cmdpos = 1;
                p++;
                continue;
            }
            size_t oplen = ((c == '&' || c == '|') && p[1] == c) ? 2 : 1;
            if (dp == 0) {
                if (c == '|' || c == '&') { cont = 1; cmdpos = 1; p += oplen; continue; }
                /* ';' chains stay inside the chunk; the parser sequences them */
                p += oplen;
                cmdpos = 1;
                continue;
            }
            cmdpos = 1;
            p += oplen;
            continue;
        }
        if (c == '<' && p[1] == '<') { /* a heredoc delimiter follows */
            const char *q = p + 2;
            int strip = 0;
            if (*q == '-') { strip = 1; q++; }
            while (*q == ' ' || *q == '\t') q++;
            Buf d; buf_init(&d);
            if (*q == '\'' || *q == '"') {
                char cl = *q++;
                while (*q && *q != cl) buf_putc(&d, *q++);
                if (*q) q++;
            } else {
                while (*q && !strchr(" \t\n;&|<>()", *q)) buf_putc(&d, *q++);
            }
            if (!d.len || npend >= 16) { buf_free(&d); fputs("wish: bad heredoc\n", stderr); return -1; }
            pend[npend].delim = buf_take(&d);
            pend[npend].strip = strip;
            npend++;
            saw_heredoc = 1;
            cmdpos = 0;
            p = q;
            continue;
        }
        if (isalpha((unsigned char)c) || c == '_' || c == '{' || c == '}') {
            const char *w = p;
            size_t wlen = 0;
            int kind = K_NONE;
            if (c == '{' || c == '}') {
                wlen = 1;
                int standalone = (w == s || strchr(" \t\n;&|", w[-1])) &&
                                 (w[1] == 0 || w[1] == ' ' || w[1] == '\t' || w[1] == '\n' || w[1] == ';');
                if (standalone) kind = (c == '{') ? K_OPEN_BRACE : K_CLOSE_BRACE;
                else { p++; cont = 0; continue; } /* a glued brace is plain content */
            } else {
                kind = keyword_of(p, &wlen);
                if (!kind) { /* a plain word */
                    while (isalnum((unsigned char)p[wlen]) || p[wlen] == '_') wlen++;
                    p += wlen;
                    cmdpos = 0;
                    cont = 0; /* real content follows any open && || | */
                    continue;
                }
            }
            int is_closer = (kind == K_FI || kind == K_DONE || kind == K_ESAC || kind == K_CLOSE_BRACE ||
                             kind == K_ELSE || kind == K_ELIF || kind == K_DO);
            cont = 0; /* real content follows any open && || | */
            if (!cmdpos && !is_closer) { p += wlen; cmdpos = 0; continue; }
            switch (kind) {
                case K_IF: case K_FOR: case K_WHILE: case K_UNTIL: case K_CASE: case K_OPEN_BRACE: case K_FUNCTION:
                    if (dp >= MAX_DEPTH) { fputs("wish: compound nesting too deep\n", stderr); return -1; }
                    kinds[dp++] = kind;
                    cmdpos = 1;
                    if (kind == K_CASE) in_case_body = 1;
                    if (kind == K_FUNCTION) { /* skip name and optional () */
                        const char *q = p + wlen;
                        while (*q == ' ' || *q == '\t') q++;
                        while (isalnum((unsigned char)*q) || *q == '_') q++;
                        while (*q == ' ' || *q == '\t') q++;
                        if (*q == '(' && q[1] == ')') q += 2;
                        wlen = (size_t)(q - p);
                    }
                    p += wlen;
                    continue;
                case K_FI: case K_DONE: case K_ESAC: case K_CLOSE_BRACE:
                    if (dp > 0) {
                        dp--;
                        if (dp < MAX_DEPTH && kinds[dp] == K_CASE) in_case_body = 0;
                    }
                    cmdpos = 1;
                    p += wlen;
                    continue;
                case K_THEN: case K_ELSE: case K_ELIF: case K_DO:
                    cmdpos = 1;
                    p += wlen;
                    continue;
            }
            p += wlen;
            continue;
        }
        if (c == ' ' || c == '\t') { p++; continue; } /* blanks keep the command position */
        cont = 0;
        cmdpos = 0;
        p++;
    }
    if (dp > 0 || saw_heredoc || cont) { *end = (size_t)(p - s); return 1; }
    *end = (size_t)(p - s);
    return 0;
}

/* =============================================== the compound dispatcher === */

/* finds the first of words[] at nesting depth 0 outside quotes, groups and comments */
static const char *find_any(const char *s, const char *const *words, int *which) {
    int nd = 0;
    for (const char *p = s; *p;) {
        char c = *p;
        if (c == '\\' && p[1]) { p += 2; continue; }
        if (c == '\'') { const char *q = strchr(p + 1, '\''); if (!q) return NULL; p = q + 1; continue; }
        if (c == '"') {
            p++;
            while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
            if (!*p) return NULL;
            p++;
            continue;
        }
        if (c == '#') { while (*p && *p != '\n') p++; continue; }
        if (c == '`' || (c == '$' && (p[1] == '(' || p[1] == '{'))) {
            if (skip_group(&p)) return NULL;
            continue;
        }
        if (isalpha((unsigned char)c) || c == '_') {
            const char *w = p;
            while (isalnum((unsigned char)*p) || *p == '_') p++;
            size_t wl = (size_t)(p - w);
            if (nd == 0) {
                for (int i = 0; words[i]; i++)
                    if (wl == strlen(words[i]) && !strncmp(w, words[i], wl)) { if (which) *which = i; return w; }
            }
            static const char *const openers[] = { "if", "case", "for", "while", "until", NULL };
            for (int i = 0; openers[i]; i++)
                if (wl == strlen(openers[i]) && !strncmp(w, openers[i], wl)) { nd++; break; }
            if (wl == 2 && !strncmp(w, "fi", 2) && nd > 0) nd--;
            if (wl == 4 && !strncmp(w, "esac", 4) && nd > 0) nd--;
            if (wl == 4 && !strncmp(w, "done", 4) && nd > 0) nd--;
            continue;
        }
        if (c == '{') nd++;
        if (c == '}' && nd > 0) nd--;
        p++;
    }
    return NULL;
}

/* text between two positions with the separators and blanks trimmed */
static char *slice_trim(const char *a, const char *b) {
    while (b > a && strchr(" \t\n;", b[-1])) b--;
    while (a < b && strchr(" \t\n;", *a)) a++;
    Buf r; buf_init(&r);
    buf_putn(&r, a, (size_t)(b - a));
    return buf_take(&r);
}

/* ------------------------------------------------------------ if/elif/else --- */

static int run_if(const char *text, const char **endp) {
    const char *p = text + 2; /* past "if" */
    int which = -1;
    const char *then = find_any(p, (const char *[]){ "then", NULL }, &which);
    (void)which;
    if (!then) { fputs("wish: if without then\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    const char *rest = then + 4;
    int status = 0;
    int fired = 0;
    char *cond = slice_trim(p, then);
    for (;;) {
        int bwhich = -1;
        const char *boundary = find_any(rest, (const char *[]){ "elif", "else", "fi", NULL }, &bwhich);
        if (!boundary) { free(cond); fputs("wish: if without fi\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
        if (!fired) {
            g_cond_depth++;
            int cs = run_text_x(cond, NULL);
            g_cond_depth--;
            if (g_fatal || g_quit) { free(cond); if (endp) *endp = boundary; return cs; }
            if (cs == 0) {
                fired = 1;
                char *body = slice_trim(rest, boundary);
                status = run_text_x(body, NULL);
                free(body);
            }
        }
        if (bwhich == 0) { /* elif */
            const char *elthen = find_any(boundary + 4, (const char *[]){ "then", NULL }, &which);
            if (!elthen) { free(cond); fputs("wish: elif without then\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
            free(cond);
            cond = slice_trim(boundary + 4, elthen);
            rest = elthen + 4;
            continue;
        }
        if (bwhich == 1) { /* else */
            int fw = -1;
            const char *fiw = find_any(boundary + 4, (const char *[]){ "fi", NULL }, &fw);
            if (!fiw) { free(cond); fputs("wish: if without fi\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
            if (!fired) {
                char *body = slice_trim(boundary + 4, fiw);
                status = run_text_x(body, NULL);
                free(body);
            }
            if (endp) *endp = fiw + 2;
            break;
        }
        /* straight to fi */
        if (endp) *endp = boundary + 2;
        break;
    }
    free(cond);
    return status;
}

/* expands one raw word into its values (fields, then globs on unquoted words) */
static void word_values(const char *wtext, Vec *out) {
    Tok *t = lex_line(wtext);
    if (!t) return;
    for (Tok *tk = t; tk && tk->kind != TK_EOF; tk = tk->next) {
        if (tk->kind != TK_WORD || !tk->word) continue;
        Vec fields; vec_init(&fields);
        expand_word_fields(tk->word, &fields);
        for (size_t i = 0; i < fields.n; i++) {
            if (!tk->word->quoted) {
                char **g = glob_expand(fields.v[i]);
                if (g) {
                    for (int k = 0; g[k]; k++) vec_push(out, g[k]);
                    free(g);
                    free(fields.v[i]);
                    fields.v[i] = NULL;
                    continue;
                }
            }
            vec_push(out, fields.v[i]); /* ownership moves to out */
            fields.v[i] = NULL;
        }
        vec_free(&fields);
    }
    lex_free(t);
}

static int run_for(const char *text, const char **endp) {
    const char *p = text + 3; /* past "for" */
    while (*p == ' ' || *p == '\t') p++;
    Buf name; buf_init(&name);
    while (isalnum((unsigned char)*p) || *p == '_') buf_putc(&name, *p++);
    char *var = buf_take(&name);
    while (*p == ' ' || *p == '\t') p++;
    Vec values; vec_init(&values);
    int has_in = (!strncmp(p, "in", 2) && (p[2] == ' ' || p[2] == '\t' || p[2] == ';' || p[2] == '\n' || !p[2]));
    if (has_in) {
        p += 2;
        int w = -1;
        const char *dow = find_any(p, (const char *[]){ "do", NULL }, &w);
        if (!dow) { vec_free(&values); free(var); fputs("wish: for without do\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
        char *list = slice_trim(p, dow);
        const char *w2 = list;
        while (*w2) {
            while (*w2 == ' ' || *w2 == '\t' || *w2 == '\n') w2++;
            if (!*w2) break;
            const char *ws = w2;
            while (*w2 && *w2 != ' ' && *w2 != '\t' && *w2 != '\n') w2++;
            Buf one; buf_init(&one);
            buf_putn(&one, ws, (size_t)(w2 - ws));
            word_values(one.s, &values);
            buf_free(&one);
        }
        free(list);
        p = dow;
    }
    int w3 = -1;
    const char *dow = find_any(p, (const char *[]){ "do", NULL }, &w3);
    if (!dow) { vec_free(&values); free(var); fputs("wish: for without do\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    int w4 = -1;
    const char *donew = find_any(dow + 2, (const char *[]){ "done", NULL }, &w4);
    if (!donew) { vec_free(&values); free(var); fputs("wish: for without done\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    char *body = slice_trim(dow + 2, donew);
    if (endp) *endp = donew + 4;
    int status = 0;
    if (!has_in) { /* no "in": iterate the positional parameters */
        for (int i = 1; g_ctx.args && i < g_ctx.nargs; i++) vec_push(&values, wish_strdup(g_ctx.args[i]));
    }
    for (size_t i = 0; i < values.n; i++) {
        shell_setenv(var, values.v[i]);
        status = run_text_x(body, NULL);
        if (g_break_depth) { g_break_depth--; break; }
        if (g_continue_depth) { g_continue_depth--; continue; }
        if (g_fatal || g_quit || g_return_flag) break;
    }
    free(body);
    vec_free(&values);
    free(var);
    return status;
}

static int run_while(const char *text, const char **endp, int until) {
    const char *p = text + (until ? 5 : 5);
    int w = -1;
    const char *dow = find_any(p, (const char *[]){ "do", NULL }, &w);
    if (!dow) { fputs(until ? "wish: until without do\n" : "wish: while without do\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    int w2 = -1;
    const char *donew = find_any(dow + 2, (const char *[]){ "done", NULL }, &w2);
    if (!donew) { fputs("wish: loop without done\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    char *cond = slice_trim(p, dow);
    char *body = slice_trim(dow + 2, donew);
    if (endp) *endp = donew + 4;
    int status = 0;
    for (;;) {
        g_cond_depth++;
        int cs = run_text_x(cond, NULL);
        g_cond_depth--;
        if (g_fatal || g_quit) { status = cs; break; }
        int go = until ? (cs != 0) : (cs == 0);
        if (!go) break;
        status = run_text_x(body, NULL);
        if (g_break_depth) { g_break_depth--; break; }
        if (g_continue_depth) { g_continue_depth--; continue; }
        if (g_fatal || g_quit || g_return_flag) break;
    }
    free(body);
    free(cond);
    return status;
}

/* ------------------------------------------------------------------- case --- */

/* a case word or pattern: lexes the raw text and expands the word (quote removal, $ vars,
 * no field splitting) — bash's case-word rules */
static char *case_expand_word(const char *raw) {
    Tok *t = lex_line(raw);
    char *out = NULL;
    if (t && t->kind == TK_WORD && t->word) out = expand_word(t->word);
    lex_free(t);
    return out ? out : wish_strdup("");
}

static int run_case(const char *text, const char **endp) {
    const char *p = text + 4; /* past "case" */
    int w = -1;
    const char *inw = find_any(p, (const char *[]){ "in", NULL }, &w);
    if (!inw) { fputs("wish: case without in\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    char *wraw = slice_trim(p, inw);
    char *value = case_expand_word(wraw); /* the case word expands with quote removal */
    free(wraw);
    if (wish_expand_failed) { free(value); if (endp) *endp = text + strlen(text); return 1; } /* r34 */
    int w2 = -1;
    const char *esacw = find_any(inw + 2, (const char *[]){ "esac", NULL }, &w2);
    if (!esacw) { free(value); fputs("wish: case without esac\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    if (endp) *endp = esacw + 4;

    int status = 0;
    int matched = 0;
    const char *c = inw + 2;
    while (c < esacw) {
        while (c < esacw && (*c == ' ' || *c == '\t' || *c == '\n')) c++;
        if (c >= esacw) break;
        /* the pattern list runs to its closing ) (bash's optional leading ( is skipped) */
        const char *q0 = c;
        while (q0 < esacw && (*q0 == ' ' || *q0 == '\t' || *q0 == '\n')) q0++;
        if (q0 < esacw && *q0 == '(') q0++;
        const char *paren = NULL;
        for (const char *q = q0; q < esacw; q++) {
            if (*q == '\\' && q[1]) { q++; continue; }
            if (*q == '\'' || *q == '"') {
                char cl = *q;
                q++;
                while (q < esacw && *q != cl) { if (*q == '\\' && q[1]) q++; q++; }
                continue;
            }
            if (*q == ')') { paren = q; break; }
        }
        if (!paren) break;
        char *patraw = slice_trim(c, paren);
        /* the body runs to the next ;; at brace depth 0, or esac */
        const char *body_start = paren + 1;
        const char *dsemi = NULL;
        int nd = 0;
        for (const char *q = body_start; q < esacw; q++) {
            if (*q == '\\' && q[1]) { q++; continue; }
            if (*q == '\'' || *q == '"') {
                char cl = *q;
                q++;
                while (q < esacw && *q != cl) { if (*q == '\\' && q[1]) q++; q++; }
                continue;
            }
            if (*q == '`' || (*q == '$' && (q[1] == '(' || q[1] == '{'))) {
                const char *save = q;
                if (skip_group(&q)) { q = save; break; }
                q--;
                continue;
            }
            if (*q == '{') nd++;
            if (*q == '}') nd--;
            if (nd == 0 && q[0] == ';' && q[1] == ';') { dsemi = q; break; }
        }
        const char *body_end = dsemi ? dsemi : esacw;
        if (!matched) {
            /* the alternatives split on | outside quotes; each expands and matches */
            const char *wp = patraw;
            while (*wp && !matched) {
                const char *alt_start = wp;
                const char *alt_end = NULL;
                for (; *wp; wp++) {
                    if (*wp == '\\' && wp[1]) { wp++; continue; }
                    if (*wp == '\'' || *wp == '"') {
                        char cl = *wp++;
                        while (*wp && *wp != cl) { if (*wp == '\\' && wp[1]) wp++; wp++; }
                        continue;
                    }
                    if (*wp == '|') { alt_end = wp; break; }
                }
                if (!alt_end) alt_end = wp;
                Buf one; buf_init(&one);
                buf_putn(&one, alt_start, (size_t)(alt_end - alt_start));
                char *pat = case_expand_word(one.s);
                buf_free(&one);
                if (wish_expand_failed) { free(pat); status = 1; break; } /* r34 */
                if (!strcmp(pat, value) || glob_match(pat, value)) matched = 1;
                free(pat);
                if (*wp) wp++; /* step past the | */
            }
            if (matched) {
                char *body = slice_trim(body_start, body_end);
                status = run_text_x(body, NULL);
                free(body);
            }
        }
        free(patraw);
        c = dsemi ? dsemi + 2 : esacw;
    }
    free(value);
    return status;
}

/* ------------------------------------------------------- function / braces --- */

/* name() { body } or function name { body } — 1 when text opens a definition */
static int looks_like_function_def(const char *text) {
    const char *p = text;
    while (*p == ' ' || *p == '\t') p++;
    if (!strncmp(p, "function", 8) && (p[8] == ' ' || p[8] == '\t' || p[8] == '\n')) {
        p += 8;
        while (*p == ' ' || *p == '\t') p++;
        while (isalnum((unsigned char)*p) || *p == '_') p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '(' && p[1] == ')') p += 2;
        while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        return *p == '{';
    }
    if (!(isalpha((unsigned char)*p) || *p == '_')) return 0;
    while (isalnum((unsigned char)*p) || *p == '_') p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '(' || p[1] != ')') return 0;
    p += 2;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    return *p == '{';
}

static int define_function(const char *text, const char **endp) {
    const char *p = text;
    while (*p == ' ' || *p == '\t') p++;
    if (!strncmp(p, "function", 8)) { p += 8; while (*p == ' ' || *p == '\t') p++; }
    const char *namep = p;
    while (isalnum((unsigned char)*p) || *p == '_') p++;
    Buf name; buf_init(&name);
    buf_putn(&name, namep, (size_t)(p - namep));
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '(' && p[1] == ')') p += 2;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    if (*p != '{') { buf_free(&name); fputs("wish: function needs { }\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    const char *b = p + 1;
    const char *end = NULL;
    int nd = 1;
    for (const char *q = b; *q; q++) {
        if (*q == '\\' && q[1]) { q++; continue; }
        if (*q == '\'') { const char *e = strchr(q + 1, '\''); if (!e) break; q = e; continue; }
        if (*q == '"') {
            q++;
            while (*q && *q != '"') { if (*q == '\\' && q[1]) q++; q++; }
            continue;
        }
        if (*q == '`' || (*q == '$' && (q[1] == '(' || q[1] == '{'))) {
            if (skip_group(&q)) break;
            continue;
        }
        if (*q == '{') nd++;
        if (*q == '}') { nd--; if (!nd) { end = q; break; } }
    }
    if (!end) { buf_free(&name); fputs("wish: unterminated function body\n", stderr); if (endp) *endp = text + strlen(text); return 2; }
    char *body = slice_trim(b, end);
    func_add(name.s, body); /* func_add copies the name and takes the body */
    buf_free(&name);
    if (endp) *endp = end + 1;
    return 0;
}

/* ================================================== exec_chunk + run_text === */

/* the first compound opener (if/for/while/until/case/function/{/(/(( that begins a command
 * (after ; && || | or at the very start), outside quotes and groups; NULL when the chunk is
 * one plain command list. Lets `cd d && for f in *; do ...; done` work as one line. */
static const char *find_compound_start(const char *s) {
    static const char *const kws[] = { "if", "for", "while", "until", "case", "function", NULL };
    int nd = 0;
    int cmdpos = 1;
    for (const char *p = s; *p;) {
        char c = *p;
        if (c == '\\' && p[1]) { p += 2; continue; }
        if (c == '\'') { const char *q = strchr(p + 1, '\''); if (!q) return NULL; p = q + 1; continue; }
        if (c == '"') {
            p++;
            while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
            if (!*p) return NULL;
            p++;
            continue;
        }
        if (c == '#') { while (*p && *p != '\n') p++; continue; }
        if (c == '`' || (c == '$' && (p[1] == '(' || p[1] == '{'))) {
            if (skip_group(&p)) return NULL;
            continue;
        }
        if (c == '(' || c == '{') {
            if (cmdpos && nd == 0) {
                if (c == '(' && p[1] == '(') { /* (( arithmetic is a compound too */ }
                else if (c == '(') { /* a subshell grouping */ }
                else { p++; cmdpos = 0; continue; } /* a { is handled by the dispatcher at 0 */
                return p;
            }
            nd++;
            cmdpos = 0;
            p++;
            continue;
        }
        if (c == ')' || c == '}') { if (nd > 0) nd--; cmdpos = 0; p++; continue; }
        if (c == ';' || c == '&' || c == '|' || c == '\n') {
            size_t oplen = ((c == '&' || c == '|') && p[1] == c) ? 2 : 1;
            cmdpos = 1;
            p += oplen;
            continue;
        }
        if (isalpha((unsigned char)c) || c == '_') {
            const char *w = p;
            while (isalnum((unsigned char)*p) || *p == '_') p++;
            size_t wl = (size_t)(p - w);
            if (cmdpos && nd == 0) {
                for (int i = 0; kws[i]; i++)
                    if (wl == strlen(kws[i]) && !strncmp(w, kws[i], wl)) return w;
                /* a name() { function definition is a compound opener too, so one after
                 * other commands on the line still defines (bash's rule) */
                if (looks_like_function_def(w)) return w;
            }
            cmdpos = 0;
            continue;
        }
        if (c == ' ' || c == '\t') { p++; continue; }
        cmdpos = 0;
        p++;
    }
    return NULL;
}

/* runs the tail of a chunk after its head already executed; the head's last connector
 * decides whether the tail runs at all (bash's && || ; chain rules) */
static int run_after_head(const char *tail, int status, int op_and, int op_or) {
    if (op_and && status != 0) return status;
    if (op_or && status == 0) return status;
    return run_text_x(tail, NULL);
}

static const char *find_group_end(const char *p, char open, char close) {
    int nd = 0;
    for (; *p; p++) {
        if (*p == '\\' && p[1]) { p++; continue; }
        if (*p == '\'') { const char *e = strchr(p + 1, '\''); if (!e) return NULL; p = e; continue; }
        if (*p == '"') {
            p++;
            while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
            if (!*p) return NULL;
            continue;
        }
        if (*p == '`' || (*p == '$' && (p[1] == '(' || p[1] == '{'))) {
            if (skip_group(&p)) return NULL;
            p--;
            continue;
        }
        if (*p == open) nd++;
        if (*p == close) { nd--; if (!nd) return p; }
    }
    return NULL;
}

/* heredoc bodies land on the R_HEREDOC redirects of a parsed line, in order */
static void attach_heredocs(Seg *segs, Vec *bodies) {
    if (!bodies) return;
    size_t take = 0;
    for (Seg *s = segs; s; s = s->next)
        for (Cmd *c = s->cmds; c; c = c->pipe_next)
            for (Redirect *r = c->redirs; r; r = r->next)
                if (r->kind == R_HEREDOC && take < bodies->n) {
                    r->hd_body = bodies->v[take];
                    bodies->v[take] = NULL; /* the redirect owns it now */
                    take++;
                }
}

/* runs a trailing connector ( && ... / || ... / ; ... ) with the construct's status seeded
 * through a true/false stub, so the shell's own connector logic decides */
static int run_tail(const char *tail, int status) {
    if (!*tail) return status;
    Buf t; buf_init(&t);
    buf_puts(&t, status ? "false" : "true");
    buf_puts(&t, tail);
    int st = run_text_x(t.s, NULL);
    buf_free(&t);
    return st;
}

static int exec_chunk(const char *cmd, Vec *pre) {
    const char *p = cmd;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == ';') p++;
    if (!*p) return 0;

    const char *end = NULL;
    int status = 0;
    int compound = 0;

    if (!strncmp(p, "if", 2) && !(isalnum((unsigned char)p[2]) || p[2] == '_')) {
        status = run_if(p, &end);
        compound = 1;
    } else if (!strncmp(p, "for", 3) && !(isalnum((unsigned char)p[3]) || p[3] == '_')) {
        status = run_for(p, &end);
        compound = 1;
    } else if ((!strncmp(p, "while", 5) || !strncmp(p, "until", 5)) &&
               !(isalnum((unsigned char)p[5]) || p[5] == '_')) {
        status = run_while(p, &end, p[0] == 'u');
        compound = 1;
    } else if (!strncmp(p, "case", 4) && !(isalnum((unsigned char)p[4]) || p[4] == '_')) {
        status = run_case(p, &end);
        compound = 1;
    } else if (looks_like_function_def(p)) {
        int st_def = define_function(p, &end);
        return run_tail(end ? end : p, st_def);
    } else if (p[0] == '{') {
        const char *q = find_group_end(p, '{', '}');
        if (!q) { fputs("wish: { without }\n", stderr); return 2; }
        char *body = slice_trim(p + 1, q);
        status = run_text_x(body, pre);
        free(body);
        end = q + 1;
        compound = 1;
    } else if (p[0] == '(' && p[1] == '(') {
        /* (( arithmetic )) — checked before the ( grouping; the group scan starts INSIDE the
         * outer paren so q lands on the first ) of the closing pair */
        const char *q = find_group_end(p + 1, '(', ')');
        if (!q) { fputs("wish: (( without ))\n", stderr); return 2; }
        char *expr = slice_trim(p + 2, q);
        long long val = 0;
        int rc = wish_arith_ll(expr, &val);
        free(expr);
        if (rc) return 1;
        /* q lands on the first ) of the closing pair; the tail starts past BOTH, and the
         * rest of the line still runs (bash's rule) */
        return run_tail(q + 2, val != 0 ? 0 : 1);
    } else if (p[0] == '(') {
        const char *q = find_group_end(p, '(', ')');
        if (!q) { fputs("wish: ( without )\n", stderr); return 2; }
        char *body = slice_trim(p + 1, q);
        status = run_isolated(body);
        free(body);
        end = q + 1;
        compound = 1;
    }
    if (compound) return run_tail(end ? end : p, status);

    /* a compound opener mid-chunk (after && || ;): run the head, gate the compound tail */
    const char *cpos = find_compound_start(p);
    if (cpos && cpos > p) {
        Buf head; buf_init(&head);
        buf_putn(&head, p, (size_t)(cpos - p));
        /* the head's trailing connector decides the tail's fate */
        const char *hb = head.s + head.len;
        while (hb > head.s && strchr(" \t\n", hb[-1])) hb--;
        int op_and = 0, op_or = 0;
        if (hb > head.s && hb[-1] == '&') { op_and = 1; hb--; if (hb > head.s && hb[-1] == '&') hb--; }
        else if (hb > head.s && hb[-1] == '|') { op_or = 1; hb--; if (hb > head.s && hb[-1] == '|') hb--; }
        else if (hb > head.s && hb[-1] == ';') hb--;
        while (hb > head.s && strchr(" \t\n", hb[-1])) hb--;
        Buf hcmd; buf_init(&hcmd);
        buf_putn(&hcmd, head.s, (size_t)(hb - head.s));
        buf_free(&head);
        Tok *t2 = lex_line(hcmd.s);
        buf_free(&hcmd);
        if (!t2) return 2;
        Seg *segs2 = parse_line(t2);
        if (!segs2) { lex_free(t2); return 0; }
        int st2 = exec_line(segs2, g_interactive);
        seg_free(segs2);
        lex_free(t2);
        return run_after_head(cpos, st2, op_and, op_or);
    }

    /* a plain command: fold backslash continuations, then cut at the first newline (the
     * heredoc bodies ride in the chunk and attach below; they never reach the lexer) */
    Buf folded; buf_init(&folded);
    for (const char *q = p; *q; q++) {
        if (*q == '\\' && q[1] == '\n') { q++; continue; }
        if (*q == '\n') break;
        buf_putc(&folded, *q);
    }
    char *folded_s = buf_take(&folded);
    Tok *t = lex_line(folded_s);
    if (!t) { free(folded_s); return 2; }
    Seg *segs = parse_line(t);
    if (!segs) { lex_free(t); free(folded_s); return 0; } /* the parser printed its message */
    attach_heredocs(segs, pre);
    int st = exec_line(segs, g_interactive);
    seg_free(segs);
    lex_free(t);
    free(folded_s);
    return st;
}

/* run_text with optional pre-collected heredoc bodies (inherited from an enclosing chunk) */
static int run_text_x(const char *text, Vec *pre) {
    int status = 0;
    const char *p = text;
    while (*p) {
        if (g_fatal || g_quit || g_return_flag || g_break_depth || g_continue_depth ||
            (!g_interactive && wish_script_exit_pending())) break; /* ${x?m} ends a script */
        Vec heredocs; vec_init(&heredocs);
        size_t end;
        int r = scan_next_command(p, &end, &heredocs);
        if (r != 0) {
            fprintf(stderr, "wish: unexpected end of input\n");
            vec_free(&heredocs);
            return 2;
        }
        Buf chunk; buf_init(&chunk);
        buf_putn(&chunk, p, end);
        Vec *use = (pre && pre->n) ? pre : &heredocs;
        status = exec_chunk(chunk.s, use);
        vec_free(&heredocs);
        buf_free(&chunk);
        p += end;
    }
    return status;
}

int run_text(const char *text) {
    return run_text_x(text, NULL);
}

/* ============================================================== arithmetic === */

static const char *ap;
static int ap_err;

static void ap_skip(void) { while (*ap == ' ' || *ap == '\t' || *ap == '\n') ap++; }

static long long ap_primary(void);
static long long ap_bin(int level);

/* reads a bare variable name or $name; positional parameters ($1..) count too */
static long long ap_variable(void) {
    Buf name; buf_init(&name);
    if (*ap == '$') ap++;
    while (isalnum((unsigned char)*ap) || *ap == '_') buf_putc(&name, *ap++);
    char *n = buf_take(&name);
    long long v = 0;
    int alldigit = n[0] && strspn(n, "0123456789") == strlen(n);
    if (alldigit) {
        long idx = strtol(n, NULL, 10);
        if (g_ctx.args && idx >= 0 && idx < (long)g_ctx.nargs && g_ctx.args[idx]) v = strtoll(g_ctx.args[idx], NULL, 0);
    } else if (*ap == '[') {
        /* arr[N] inside arithmetic: the subscript is arithmetic itself (bash's rule) */
        ap++; /* past [ */
        long long idx = ap_bin(0);
        if (!ap_err && *ap == ']') {
            ap++;
            const char *e = wish_array_get_elem(n, idx);
            if (e && *e) v = strtoll(e, NULL, 0);
        } else if (!ap_err) {
            fputs("wish: ] missing in array subscript\n", stderr);
            ap_err = 1;
        }
    } else {
        const char *val = shell_getenv(n);
        if (val && *val) v = strtoll(val, NULL, 0); /* 0 base: 0x hex and 0 octal like bash */
    }
    free(n);
    return v;
}

static long long ap_power(void) {
    long long v = ap_primary();
    ap_skip();
    if (ap[0] == '*' && ap[1] == '*') {
        ap += 2;
        long long e = ap_power(); /* right associative */
        long long r = 1;
        int neg = e < 0;
        unsigned long long k = neg ? (unsigned long long)(-e) : (unsigned long long)e;
        for (unsigned long long i = 0; i < k; i++) r *= v;
        if (neg && v != 1 && v != -1) r = 0; /* bash: negative exponents give 0 (except +-1) */
        return r;
    }
    return v;
}

static long long ap_unary(void) {
    ap_skip();
    if (*ap == '-') { ap++; return -ap_unary(); }
    if (*ap == '+') { ap++; return ap_unary(); }
    if (*ap == '!') { ap++; return !ap_unary(); }
    if (*ap == '~') { ap++; return ~ap_unary(); }
    return ap_power();
}

static long long ap_bin(int level);

/* precedence is handled by the level parameter of ap_bin below */

static long long ap_bin(int level) {
    if (level == 10) return ap_unary();
    long long left = ap_bin(level + 1);
    for (;;) {
        ap_skip();
        long long right;
        if (level == 0 && ap[0] == '|' && ap[1] == '|') {
            ap += 2;
            right = ap_bin(1);
            left = (left || right);
        } else if (level == 1 && ap[0] == '&' && ap[1] == '&') {
            ap += 2;
            right = ap_bin(2);
            left = (left && right);
        } else if (level == 2 && ap[0] == '|' && ap[1] != '|' && ap[1] != '=') {
            ap++;
            right = ap_bin(3);
            left = left | right;
        } else if (level == 3 && ap[0] == '^') {
            ap++;
            right = ap_bin(4);
            left = left ^ right;
        } else if (level == 4 && ap[0] == '&' && ap[1] != '&' && ap[1] != '=') {
            ap++;
            right = ap_bin(5);
            left = left & right;
        } else if (level == 5 && (ap[0] == '=' || ap[0] == '!') && ap[1] == '=') {
            int eq = (ap[0] == '=');
            ap += 2;
            right = ap_bin(6);
            left = eq ? (left == right) : (left != right);
        } else if (level == 6 && (ap[0] == '<' || ap[0] == '>') && ap[1] != '<' && ap[1] != '>' && ap[1] != '=') {
            int lt = (ap[0] == '<');
            ap++;
            right = ap_bin(7);
            left = lt ? (left < right) : (left > right);
        } else if (level == 6 && (ap[0] == '<' || ap[0] == '>') && ap[1] == '=') {
            int le = (ap[0] == '<');
            ap += 2;
            right = ap_bin(7);
            left = le ? (left <= right) : (left >= right);
        } else if (level == 7 && ((ap[0] == '<' && ap[1] == '<') || (ap[0] == '>' && ap[1] == '>'))) {
            int shl = (ap[0] == '<');
            ap += 2;
            right = ap_bin(8);
            left = shl ? (right < 64 ? left << right : 0) : (right < 64 ? left >> right : 0);
        } else if (level == 8 && (ap[0] == '+' || ap[0] == '-') && !ap[1]) {
            int add = (ap[0] == '+');
            ap++;
            right = ap_bin(9);
            left = add ? left + right : left - right;
        } else if (level == 8 && (ap[0] == '+' || ap[0] == '-')) {
            int add = (ap[0] == '+');
            ap++;
            right = ap_bin(9);
            left = add ? left + right : left - right;
        } else if (level == 9 && (ap[0] == '*' || ap[0] == '/' || ap[0] == '%') && ap[1] != '*') {
            int op = ap[0];
            ap++;
            right = ap_bin(10);
            if ((op == '/' || op == '%') && right == 0) {
                fputs("wish: division by zero in arithmetic\n", stderr);
                ap_err = 1;
                return 0;
            }
            left = (op == '*') ? left * right : (op == '/') ? left / right : left % right;
        } else if (level == 9 && (ap[0] == '*' && ap[1] == '*')) {
            ap += 2;
            right = ap_power();
            long long r = 1;
            int neg = right < 0;
            unsigned long long k = neg ? (unsigned long long)(-right) : (unsigned long long)right;
            for (unsigned long long i = 0; i < k; i++) r *= left;
            if (neg && left != 1 && left != -1) r = 0;
            left = r;
        } else break;
        if (ap_err) return 0;
    }
    return left;
}

static long long ap_primary(void) {
    ap_skip();
    if (*ap == '(') {
        ap++;
        long long v = ap_bin(0);
        ap_skip();
        if (*ap == ')') ap++;
        else { fputs("wish: ( without ) in arithmetic\n", stderr); ap_err = 1; }
        return v;
    }
    if (isdigit((unsigned char)*ap) || (*ap == '0' && (ap[1] == 'x' || ap[1] == 'X'))) {
        return strtoll(ap, (char **)&ap, 0);
    }
    if (isalpha((unsigned char)*ap) || *ap == '_' || *ap == '$') return ap_variable();
    if (!*ap) {
        /* an operand is MISSING here ("x+", "(1+"): bash 5.2 calls it a syntax error
         * and the r34 slice words must refuse it too — the old silent 0 hid it */
        fputs("wish: unexpected end of arithmetic\n", stderr);
        ap_err = 1;
        return 0;
    }
    fputs("wish: bad character in arithmetic\n", stderr);
    ap_err = 1;
    return 0;
}

/* the assignment forms (name=... name+=...) at the top level */
int wish_arith_ll(const char *expr, long long *out) {
    ap = expr;
    ap_err = 0;
    ap_skip();
    /* detect NAME= or NAME+= at the very front */
    const char *q = ap;
    if (*q == '$') q++;
    if (isalpha((unsigned char)*q) || *q == '_') {
        while (isalnum((unsigned char)*q) || *q == '_') q++;
        const char *name_end = q; /* the name ends before any blanks */
        /* an array element target: NAME[SUB] rides the same assignment forms; the
         * subscript (itself arithmetic) stays in the ref string for shell_setenv */
        char ref[192];
        int has_ref = 0;
        if (*q == '[') {
            const char *lb = q;
            int bd = 0;
            const char *r = q;
            for (; *r; r++) {
                if (*r == '[') bd++;
                else if (*r == ']') { bd--; if (!bd) break; }
            }
            if (*r == ']' && (size_t)(r + 1 - lb) < sizeof ref) {
                const char *nstart = ap;
                if (*nstart == '$') nstart++;
                size_t nl2 = (size_t)(name_end - nstart);
                size_t rl = (size_t)(r + 1 - lb);
                if (nl2 + rl < sizeof ref) {
                    memcpy(ref, nstart, nl2);
                    memcpy(ref + nl2, lb, rl);
                    ref[nl2 + rl] = 0;
                    has_ref = 1;
                    q = r + 1;
                }
            }
        }
        const char *target = has_ref ? ref : NULL; /* NULL: the plain name below */
        while (*q == ' ' || *q == '\t') q++; /* bash tolerates blanks around the operator */
        if (*q == '=' && q[1] != '=') {
            Buf name; buf_init(&name);
            const char *n0 = ap;
            if (*n0 == '$') n0++;
            buf_putn(&name, n0, (size_t)(name_end - n0));
            char *nm = buf_take(&name);
            ap = q + 1;
            long long v = ap_bin(0);
            ap_skip();
            if (!ap_err && !*ap) {
                char n[32];
                snprintf(n, sizeof n, "%lld", v);
                if (target) shell_setenv(target, n);
                else shell_setenv(nm, n);
                free(nm);
                *out = v;
                return 0;
            }
            free(nm);
            if (!ap_err) fputs("wish: junk after arithmetic assignment\n", stderr);
            return 1;
        }
        if ((*q == '+' || *q == '-' || *q == '*' || *q == '/' || *q == '%') && q[1] == '=' && q[0] != '*') {
            /* += -= /= %= */
            Buf name; buf_init(&name);
            const char *n0 = ap;
            if (*n0 == '$') n0++;
            buf_putn(&name, n0, (size_t)(name_end - n0));
            char *nm = buf_take(&name);
            char op = *q;
            ap = q + 2;
            long long rhs = ap_bin(0);
            ap_skip();
            if (ap_err || *ap) { free(nm); if (!ap_err) fputs("wish: junk after arithmetic assignment\n", stderr); return 1; }
            long long old = 0;
            const char *ov = target ? shell_getenv(target) : shell_getenv(nm);
            if (ov && *ov) old = strtoll(ov, NULL, 0);
            long long v = 0;
            if (op == '+') v = old + rhs;
            else if (op == '-') v = old - rhs;
            else if (op == '/') { if (!rhs) { fputs("wish: division by zero in arithmetic\n", stderr); free(nm); return 1; } v = old / rhs; }
            else if (op == '%') { if (!rhs) { fputs("wish: division by zero in arithmetic\n", stderr); free(nm); return 1; } v = old % rhs; }
            char n[32];
            snprintf(n, sizeof n, "%lld", v);
            if (target) shell_setenv(target, n);
            else shell_setenv(nm, n);
            free(nm);
            *out = v;
            return 0;
        }
        if (*q == '*' && q[1] == '*' && q[2] == '=') { /* **= : honest unsupported */
            fputs("wish: **= is not supported\n", stderr);
            return 1;
        }
    }
    long long v = ap_bin(0);
    ap_skip();
    if (ap_err || *ap) {
        if (!ap_err) fputs("wish: junk in arithmetic\n", stderr);
        return 1;
    }
    *out = v;
    return 0;
}

char *wish_arith(const char *expr) {
    long long v = 0;
    if (wish_arith_ll(expr, &v)) return NULL;
    char n[32];
    snprintf(n, sizeof n, "%lld", v);
    return wish_strdup(n);
}

/* ============================================================== [[ ]] test === */

typedef struct TestItem { char *text; int quoted; } TestItem;
#define TMAX 128

typedef struct Tp { TestItem *it; int n, pos; int dbl; int err; } Tp;

static int tp_is_word(Tp *t, const char *w) {
    return t->pos < t->n && !strcmp(t->it[t->pos].text, w);
}

static int tp_or(Tp *t);
static int tp_and(Tp *t);
static int tp_expr(Tp *t);

static int tp_truth(int v) { return v ? 1 : 0; }

static int tp_file_test(const char *op, const char *path) {
    int want = op[1]; /* f d e s r w x z n */
#ifdef _WIN32
    wchar_t *w = wish_utf16(path);
    if (!w) return 0;
    DWORD a = GetFileAttributesW(w);
    free(w);
    int exists = a != INVALID_FILE_ATTRIBUTES;
    switch (want) {
        case 'e': return tp_truth(exists);
        case 'd': return tp_truth(exists && (a & FILE_ATTRIBUTE_DIRECTORY));
        case 'f': return tp_truth(exists && !(a & FILE_ATTRIBUTE_DIRECTORY));
        case 's': {
            if (!exists) return 0;
            struct _stat64 st;
            wchar_t *w2 = wish_utf16(path);
            int r = _wstat64(w2, &st);
            free(w2);
            return tp_truth(r == 0 && st.st_size > 0);
        }
        case 'r': return tp_truth(exists);
        case 'w': return tp_truth(exists && !(a & FILE_ATTRIBUTE_READONLY));
        case 'x': return tp_truth(exists);
    }
    return 0;
#else
    switch (want) {
        case 'e': return tp_truth(access(path, F_OK) == 0);
        case 'f': { struct stat st; return tp_truth(stat(path, &st) == 0 && S_ISREG(st.st_mode)); }
        case 'd': { struct stat st; return tp_truth(stat(path, &st) == 0 && S_ISDIR(st.st_mode)); }
        case 's': { struct stat st; return tp_truth(stat(path, &st) == 0 && st.st_size > 0); }
        case 'r': return tp_truth(access(path, R_OK) == 0);
        case 'w': return tp_truth(access(path, W_OK) == 0);
        case 'x': return tp_truth(access(path, X_OK) == 0);
    }
    return 0;
#endif
}

static int tp_unary_val(Tp *t, const char *op, const char *val) {
    switch (op[1]) {
        case 'f': case 'd': case 'e': case 's': case 'r': case 'w': case 'x':
            return tp_truth(tp_file_test(op, val));
        case 'z': return tp_truth(!*val);
        case 'n': return tp_truth(*val != 0);
    }
    fprintf(stderr, "wish: %s: unsupported unary operator\n", op);
    t->err = 1;
    return 2;
}

static int tp_arith_cmp(const char *op, const char *a, const char *b) {
    long long x = strtoll(a, NULL, 0), y = strtoll(b, NULL, 0);
    if (!strcmp(op, "-eq")) return x == y;
    if (!strcmp(op, "-ne")) return x != y;
    if (!strcmp(op, "-lt")) return x < y;
    if (!strcmp(op, "-le")) return x <= y;
    if (!strcmp(op, "-gt")) return x > y;
    if (!strcmp(op, "-ge")) return x >= y;
    return 0;
}

static int tp_primary(Tp *t) {
    if (t->err) return 2;
    if (t->pos >= t->n) { fputs("wish: test: expression expected\n", stderr); t->err = 1; return 2; }
    TestItem *cur = &t->it[t->pos];
    if (!strcmp(cur->text, "(")) {
        t->pos++;
        int v = tp_or(t);
        if (t->err) return 2;
        if (!tp_is_word(t, ")")) { fputs("wish: test: ( without )\n", stderr); t->err = 1; return 2; }
        t->pos++;
        return v;
    }
    if (!strcmp(cur->text, "!")) {
        t->pos++;
        return !tp_primary(t);
    }
    if (cur->text[0] == '-' && cur->text[1] && !cur->text[2] && strchr("fdesrwxzn", cur->text[1])) {
        t->pos++;
        if (t->pos >= t->n) { fprintf(stderr, "wish: %s needs an argument\n", cur->text); t->err = 1; return 2; }
        char *val = t->it[t->pos].text;
        t->pos++;
        return tp_unary_val(t, cur->text, val);
    }
    /* a bare word; check for a binary operator */
    t->pos++;
    if (t->pos < t->n) {
        const char *op = t->it[t->pos].text;
        int is_bin = !strcmp(op, "=") || !strcmp(op, "==") || !strcmp(op, "!=") ||
                     !strcmp(op, "<") || !strcmp(op, ">") ||
                     !strcmp(op, "-eq") || !strcmp(op, "-ne") || !strcmp(op, "-lt") ||
                     !strcmp(op, "-le") || !strcmp(op, "-gt") || !strcmp(op, "-ge");
        if (!is_bin && t->dbl) is_bin = !strcmp(op, "-nt") || !strcmp(op, "-ot") || !strcmp(op, "-ef") || !strcmp(op, "=~");
        if (is_bin) {
            if (!strcmp(op, "=~") || !strcmp(op, "-nt") || !strcmp(op, "-ot") || !strcmp(op, "-ef")) {
                fprintf(stderr, "wish: %s is not supported in %s\n", op, t->dbl ? "[[ ]]" : "test");
                t->err = 1;
                return 2;
            }
            t->pos++;
            if (t->pos >= t->n) { fprintf(stderr, "wish: %s needs a right side\n", op); t->err = 1; return 2; }
            const char *rhs = t->it[t->pos].text;
            t->pos++;
            if (!strcmp(op, "-eq") || !strcmp(op, "-ne") || !strcmp(op, "-lt") ||
                !strcmp(op, "-le") || !strcmp(op, "-gt") || !strcmp(op, "-ge"))
                return tp_truth(tp_arith_cmp(op, cur->text, rhs));
            if (!strcmp(op, "=") || !strcmp(op, "==")) {
                if (t->dbl && !t->it[t->pos - 1].quoted) return tp_truth(glob_match(rhs, cur->text));
                return tp_truth(!strcmp(cur->text, rhs));
            }
            if (!strcmp(op, "!=")) {
                if (t->dbl && !t->it[t->pos - 1].quoted) return tp_truth(!glob_match(rhs, cur->text));
                return tp_truth(strcmp(cur->text, rhs) != 0);
            }
            int c = strcmp(cur->text, rhs);
            return tp_truth(op[0] == '<' ? c < 0 : c > 0);
        }
    }
    return tp_truth(*cur->text != 0);
}

static int tp_and(Tp *t) {
    int v = tp_primary(t);
    while (!t->err && (tp_is_word(t, "-a") || tp_is_word(t, "&&"))) {
        t->pos++;
        int r = tp_primary(t);
        v = v && r;
    }
    return v;
}

static int tp_or(Tp *t) {
    int v = tp_and(t);
    while (!t->err && (tp_is_word(t, "-o") || tp_is_word(t, "||"))) {
        t->pos++;
        int r = tp_and(t);
        v = v || r;
    }
    return v;
}

static int tp_expr(Tp *t) {
    int v = tp_or(t);
    if (!t->err && t->pos < t->n) {
        fprintf(stderr, "wish: test: unexpected %s\n", t->it[t->pos].text);
        t->err = 1;
        return 2;
    }
    return v;
}

/* [[ ... ]] over the raw word chain (words[0] is "[[") */
int dbl_bracket_eval(const Word *words) {
    TestItem items[TMAX];
    int n = 0;
    int closed = 0;
    for (const Word *w = words->next; w; w = w->next) {
        if (n >= TMAX - 1) { fputs("wish: [[ ]] too long\n", stderr); return 2; }
        char *tx = expand_word(w);
        if (!strcmp(tx, "]]")) { free(tx); closed = 1; break; }
        items[n].text = tx;
        items[n].quoted = w->quoted;
        n++;
    }
    if (!closed) { fputs("wish: [[ without ]]\n", stderr); for (int i = 0; i < n; i++) free(items[i].text); return 2; }
    Tp t = { items, n, 0, 1, 0 };
    int v = tp_expr(&t);
    int rc = t.err ? 2 : (v ? 0 : 1);
    for (int i = 0; i < n; i++) free(items[i].text);
    return rc;
}

/* the test / [ builtin over an expanded argv */
int wish_test_argv(char **argv) {
    TestItem items[TMAX];
    int n = 0;
    int is_bracket = !strcmp(argv[0], "[");
    int argc = 0;
    while (argv[argc]) argc++;
    int start = 1, stop = argc;
    if (is_bracket) {
        if (argc < 2 || strcmp(argv[argc - 1], "]")) {
            fputs("wish: [: missing `]'\n", stderr);
            return 2;
        }
        stop = argc - 1;
    }
    for (int i = start; i < stop && n < TMAX - 1; i++) {
        items[n].text = argv[i];
        items[n].quoted = 0;
        n++;
    }
    if (n == 0) return 1; /* [ ] is false */
    Tp t = { items, n, 0, 0, 0 };
    int v = tp_expr(&t);
    return t.err ? 2 : (v ? 0 : 1);
}

/* ================================================================== printf === */

/* processes backslash escapes; returns 1 when \c stopped the output */
static int printf_escapes(const char *s, size_t maxlen, int c_stops) {
    size_t done = 0;
    for (const char *p = s; *p && done < maxlen; p++) {
        if (*p != '\\') { putchar(*p); done++; continue; }
        p++;
        switch (*p) {
            case 'a': putchar('\a'); done++; break;
            case 'b': putchar('\b'); done++; break;
            case 'e': putchar('\033'); done++; break;
            case 'f': putchar('\f'); done++; break;
            case 'n': putchar('\n'); done++; break;
            case 'r': putchar('\r'); done++; break;
            case 't': putchar('\t'); done++; break;
            case 'v': putchar('\v'); done++; break;
            case '\\': putchar('\\'); done++; break;
            case '0': { /* \0nnn octal */
                int v = 0, k = 0;
                while (k < 3 && p[1] >= '0' && p[1] <= '7') { v = v * 8 + (p[1] - '0'); p++; k++; }
                putchar((char)v); done++; break;
            }
            case 'x': { /* \xHH hex */
                int v = 0, k = 0;
                while (k < 2 && isxdigit((unsigned char)p[1])) {
                    int d = isdigit((unsigned char)p[1]) ? p[1] - '0' : (tolower((unsigned char)p[1]) - 'a' + 10);
                    v = v * 16 + d; p++; k++;
                }
                putchar((char)v); done++; break;
            }
            case 'c':
                if (c_stops) return 1;
                putchar('c'); done++; break;
            case 0: putchar('\\'); done++; p--; break;
            default: putchar('\\'); putchar(*p); done += 2; break;
        }
    }
    return 0;
}

int wish_printf_argv(char **argv) {
    const char *fmt = argv[1] ? argv[1] : "";
    char **args = argv + 2;
    int ai = 0;
    int stopped = 0;
    for (const char *f = fmt; *f && !stopped;) {
        if (*f == '\\') {
            /* copy one escape sequence into a tiny buffer and let the shared escaper emit it */
            char tmp[8];
            size_t used = 0;
            const char *pf = f;
            tmp[used++] = *pf++;
            if (*pf == '0' || *pf == 'x') {
                tmp[used++] = *pf++;
                while (used < 6 && ((tmp[1] == '0' && *pf >= '0' && *pf <= '7') ||
                                    (tmp[1] == 'x' && isxdigit((unsigned char)*pf))))
                    tmp[used++] = *pf++;
            } else if (*pf) tmp[used++] = *pf++;
            tmp[used] = 0;
            if (printf_escapes(tmp, 4096, 1)) stopped = 1;
            f = pf;
            continue;
        }
        if (*f != '%') { putchar(*f++); continue; }
        f++;
        int left = 0, zero = 0, plus = 0, space = 0;
        while (*f == '-' || *f == '0' || *f == '+' || *f == ' ' || *f == '#') {
            if (*f == '-') left = 1;
            if (*f == '0') zero = 1;
            if (*f == '+') plus = 1;
            if (*f == ' ') space = 1;
            f++;
        }
        int width = 0;
        while (isdigit((unsigned char)*f)) width = width * 10 + (*f++ - '0');
        int prec = -1;
        if (*f == '.') { f++; prec = 0; while (isdigit((unsigned char)*f)) prec = prec * 10 + (*f++ - '0'); }
        char conv = *f ? *f++ : '%';
        if (conv == '%') { putchar('%'); continue; }
        const char *arg = args[ai] ? args[ai] : "";
        if (conv != 'b') ai++; /* %b reuses the arg too; bash counts it */
        if (conv == 'b') {
            if (printf_escapes(arg, 4096, 1)) stopped = 1;
            continue;
        }
        if (conv == 's') {
            char spec[32];
            snprintf(spec, sizeof spec, "%%%s%s%s%s.%d%s",
                     left ? "-" : "", zero ? "0" : "", plus ? "+" : (space ? " " : ""),
                     "", prec >= 0 ? prec : 0, left ? "s" : "s");
            /* simple and honest: width and precision via a manual pad */
            char buf[4096];
            if (prec >= 0) snprintf(buf, sizeof buf, "%.*s", prec, arg);
            else snprintf(buf, sizeof buf, "%s", arg);
            int len = (int)strlen(buf);
            if (left) { fputs(buf, stdout); for (int i = len; i < width; i++) putchar(' '); }
            else { for (int i = len; i < width; i++) putchar(' '); fputs(buf, stdout); }
            continue;
        }
        if (strchr("diuoxXc", conv)) {
            long long v = 0;
            if (conv == 'c') v = arg[0];
            else v = strtoll(arg, NULL, 0);
            char buf[64];
            if (conv == 'd' || conv == 'i') snprintf(buf, sizeof buf, "%lld", v);
            else if (conv == 'u') snprintf(buf, sizeof buf, "%llu", (unsigned long long)v);
            else if (conv == 'o') snprintf(buf, sizeof buf, "%llo", (unsigned long long)v);
            else if (conv == 'x') snprintf(buf, sizeof buf, "%llx", (unsigned long long)v);
            else if (conv == 'X') snprintf(buf, sizeof buf, "%llX", (unsigned long long)v);
            else snprintf(buf, sizeof buf, "%c", (int)v);
            int len = (int)strlen(buf);
            if (left) { fputs(buf, stdout); for (int i = len; i < width; i++) putchar(' '); }
            else {
                char pad = zero && !plus && !space ? '0' : ' ';
                int sign = (buf[0] == '-');
                for (int i = len; i < width; i++) putchar(pad);
                fputs(buf, stdout);
                (void)sign;
            }
            continue;
        }
        fprintf(stderr, "wish: printf: %%%c: unsupported conversion\n", conv);
        return 1;
    }
    /* bash's printf loops the format over the remaining arguments */
    while (args[ai] && !stopped) {
        for (const char *f = fmt; *f && !stopped;) {
            if (*f == '%') {
                f++;
                while (*f == '-' || *f == '0' || *f == '+' || *f == ' ' || *f == '#') f++;
                while (isdigit((unsigned char)*f)) f++;
                if (*f == '.') { f++; while (isdigit((unsigned char)*f)) f++; }
                char conv = *f ? *f++ : '%';
                if (conv == '%') continue;
                const char *arg = args[ai];
                if (conv == 'b') { if (printf_escapes(arg, 4096, 1)) stopped = 1; continue; }
                if (conv == 's') { fputs(arg, stdout); continue; }
                if (strchr("di", conv)) { printf("%lld", strtoll(arg, NULL, 0)); continue; }
                if (conv == 'u') { printf("%llu", (unsigned long long)strtoll(arg, NULL, 0)); continue; }
                if (conv == 'o') { printf("%llo", (unsigned long long)strtoll(arg, NULL, 0)); continue; }
                if (conv == 'x') { printf("%llx", (unsigned long long)strtoll(arg, NULL, 0)); continue; }
                if (conv == 'X') { printf("%llX", (unsigned long long)strtoll(arg, NULL, 0)); continue; }
                if (conv == 'c') { putchar(arg[0]); continue; }
            }
            if (*f == '\\') {
                char tmp[8];
                size_t used = 0;
                const char *pf = f;
                tmp[used++] = *pf++;
                if (*pf == '0' || *pf == 'x') {
                    tmp[used++] = *pf++;
                    while (used < 5 && ((tmp[1] == '0' && *pf >= '0' && *pf <= '7') ||
                                        (tmp[1] == 'x' && isxdigit((unsigned char)*pf))))
                        tmp[used++] = *pf++;
                } else if (*pf) tmp[used++] = *pf++;
                tmp[used] = 0;
                if (printf_escapes(tmp, 4096, 1)) stopped = 1;
                f = pf;
                continue;
            }
            putchar(*f++);
        }
        ai++;
    }
    return 0;
}

/* ==================================================================== read === */

int wish_read_argv(char **argv) {
    int raw = 0;
    int i = 1;
    while (argv[i] && argv[i][0] == '-' && argv[i][1]) {
        if (!strcmp(argv[i], "-r")) raw = 1;
        else { fprintf(stderr, "wish: read: %s: unsupported option\n", argv[i]); return 2; }
        i++;
    }
    if (!argv[i]) { fputs("wish: read: a variable name is required\n", stderr); return 2; }
    char **vars = argv + i;

    Buf line; buf_init(&line);
    char chunk[4096];
    int complete_line = 0;
    for (;;) {
        if (!fgets(chunk, sizeof chunk, stdin)) {
            if (!line.len) { buf_free(&line); return 1; } /* EOF with no data */
            break;
        }
        size_t n = strlen(chunk);
        int ended = n && chunk[n - 1] == '\n';
        if (ended) chunk[--n] = 0;
        if (!raw && n && chunk[n - 1] == '\\') { /* continuation */
            chunk[--n] = 0;
            buf_puts(&line, chunk);
            continue;
        }
        buf_puts(&line, chunk);
        complete_line = ended;
        break;
    }
    char *text = buf_take(&line);

    /* split into fields; the last variable takes the remainder with its spacing */
    const char *p = text;
    int vi = 0;
    while (vars[vi + 1]) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *ws = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        Buf one; buf_init(&one);
        buf_putn(&one, ws, (size_t)(p - ws));
        shell_setenv(vars[vi], one.s);
        buf_free(&one);
        vi++;
    }
    while (*p == ' ' || *p == '\t') p++;
    shell_setenv(vars[vi], p);
    free(text);
    return complete_line ? 0 : 1; /* bash: read returns 1 when the line had no newline */
}

/* ================================================================ builtins === */

int bi_shift(char **argv) {
    int n = 1;
    if (argv[1]) {
        char *e = NULL;
        long v = strtol(argv[1], &e, 10);
        if (!e || *e || v < 0) { fprintf(stderr, "wish: shift: %s: not a number\n", argv[1]); return 2; }
        n = (int)v;
    }
    ctx_shift(n);
    return 0;
}

int bi_eval(char **argv) {
    Buf line; buf_init(&line);
    for (int i = 1; argv[i]; i++) {
        if (i > 1) buf_putc(&line, ' ');
        buf_puts(&line, argv[i]);
    }
    char *text = buf_take(&line);
    int st = run_text_x(text, NULL);
    free(text);
    return st;
}

int bi_source(char **argv) {
    if (!argv[1]) { fputs("wish: source: a file name is required\n", stderr); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "wish: %s: cannot open the file\n", argv[1]); return 1; }
    Buf text; buf_init(&text);
    char chunk[16384];
    size_t r;
    while ((r = fread(chunk, 1, sizeof chunk, f)) > 0) buf_putn(&text, chunk, r);
    fclose(f);
    char *body = buf_take(&text);

    /* positional parameters: $0 stays, $1.. are the source arguments; return works here */
    char **save = (char **)calloc((size_t)g_ctx.nargs + 1, sizeof(char *));
    if (!save) { fputs("wish: out of memory\n", stderr); exit(2); }
    for (int k = 0; k < g_ctx.nargs; k++) save[k] = wish_strdup(g_ctx.args[k]);
    int nsave = g_ctx.nargs;
    Vec nv; vec_init(&nv);
    vec_push(&nv, wish_strdup(nsave > 0 ? save[0] : "wish"));
    for (int k = 2; argv[k]; k++) vec_push(&nv, wish_strdup(argv[k]));
    vec_push(&nv, NULL);
    ctx_set_args(nv.v, (int)nv.n - 1); /* ctx_set_args copies: the vec owns its strings */
    vec_free(&nv);

    g_func_depth++; /* a source counts as a returnable frame, like bash */
    frame_push();
    g_return_flag = 0;
    int st = run_text_x(body, NULL);
    g_func_depth--;
    frame_pop();
    g_return_flag = 0;

    ctx_set_args(save, nsave);
    for (int k = 0; k < nsave; k++) free(save[k]);
    free(save);
    free(body);
    return st;
}

int bi_local(char **argv) {
    if (!g_func_depth) {
        fputs("wish: local: can only be used in a function or sourced script\n", stderr);
        return 1;
    }
    int bad = 0;
    for (int i = 1; argv[i]; i++) {
        /* only plain NAME / NAME=value locals: an array compound form is not a local
         * (bash would need declare -a; honest rejection keeps junk out of the frame) */
        const char *eq = strchr(argv[i], '=');
        size_t nl = eq ? (size_t)(eq - argv[i]) : strlen(argv[i]);
        int ok = nl > 0 && nl < 128;
        if (ok) {
            char nm[128];
            memcpy(nm, argv[i], nl); nm[nl] = 0;
            ok = wish_is_name(nm);
        }
        if (!ok) {
            fprintf(stderr, "wish: local: %s: not a valid variable name\n", argv[i]);
            bad = 1;
            continue;
        }
        if (frame_local(argv[i])) bad = 1;
    }
    return bad ? 1 : 0;
}

/* declare/typeset: -a arrays (with a =( ) initializer or a scalar becoming element 0),
 * plain scalar assigns, -i integer (values re-evaluate arithmetically on every assign),
 * -r readonly, -x plain environment assignment, -p prints the variable. Inside a
 * function a scalar declare is frame-local like bash's; arrays and the attribute marks
 * are global (honest subset). */
int bi_declare(char **argv) {
    int aflag = 0, iflag = 0, rflag = 0, xflag = 0, pflag = 0;
    int i = 1;
    for (; argv[i]; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (!strcmp(a, "--")) { i++; break; }
        for (const char *f = a + 1; *f; f++) {
            if (*f == 'a') aflag = 1;
            else if (*f == 'i') iflag = 1;
            else if (*f == 'r') rflag = 1;
            else if (*f == 'x') xflag = 1;
            else if (*f == 'p') pflag = 1;
            else { fprintf(stderr, "wish: declare: unsupported flag -%c\n", *f); return 1; }
        }
    }
    if (!argv[i]) return 0; /* bash lists every variable; wish no-ops on a bare declare */
    int rc = 0;
    for (; argv[i]; i++) {
        const char *s = argv[i];
        size_t nl = 0;
        while (s[nl] && ((s[nl] >= 'a' && s[nl] <= 'z') || (s[nl] >= 'A' && s[nl] <= 'Z') ||
                         (s[nl] >= '0' && s[nl] <= '9') || s[nl] == '_')) nl++;
        char name[128];
        int nameok = nl > 0 && nl < sizeof name && !(s[0] >= '0' && s[0] <= '9');
        if (nameok) {
            memcpy(name, s, nl); name[nl] = 0;
        }
        if (!nameok) {
            fprintf(stderr, "wish: declare: %s: not a valid identifier\n", s);
            rc = 1;
            continue;
        }
        /* the initializer: "name=(...)"; the '(' may sit right after the name or after '=' */
        const char *lp = s[nl] == '(' ? s + nl : (s[nl] == '=' && s[nl + 1] == '(') ? s + nl + 1 : NULL;
        if (lp) {
            const char *first = lp + 1; /* the initializer content inside this word */
            Vec elems; vec_init(&elems);
            int malformed = 0;
            if (s[nl] == '=' && s[nl + 1] != '(') malformed = 1;
            if (!malformed) {
                size_t fl = strlen(first);
                if (fl && first[fl - 1] == ')') {
                    /* the whole initializer is this one word: "name=(x y)" or "name=()" */
                    if (fl > 1) {
                        char *inner = wish_strdup(first);
                        inner[fl - 1] = 0;
                        for (char *tok = strtok(inner, " \t"); tok; tok = strtok(NULL, " \t"))
                            vec_push(&elems, wish_strdup(tok));
                        free(inner);
                    }
                } else {
                    /* the list spans words: this word's content, then the words up to
                     * the one ending with a bare ')' (the r32 assignment shape) */
                    int j = i, closed = 0;
                    while (argv[j]) {
                        const char *w = argv[j];
                        if (j == i) w = first;
                        size_t wl = strlen(w);
                        if (wl && w[wl - 1] == ')') {
                            if (wl > 1 || j > i) {
                                char *tmp = wish_strdup(w);
                                tmp[wl - 1] = 0;
                                if (*tmp || j > i) vec_push(&elems, tmp);
                                else free(tmp);
                            }
                            closed = 1;
                            j++;
                            break;
                        }
                        if (*w) vec_push(&elems, wish_strdup(w));
                        j++;
                    }
                    if (!closed) malformed = 1;
                    i = j - 1;
                }
            }
            if (malformed) {
                fputs("wish: declare: expected ) to close the array assignment\n", stderr);
                rc = 1;
            } else {
                wish_array_replace(name, elems.v, (int)elems.n);
            }
            vec_free(&elems);
            continue;
        }
        if (s[nl] == '=') {
            const char *val = s + nl + 1;
            if (aflag) { /* -a name=value: the scalar becomes element 0 (bash probed) */
                char *one[] = { (char *)val };
                wish_array_replace(name, one, 1);
            } else if (iflag) {
                /* -i evaluates the initial value too (declare -i n=3+4 → 7) */
                char *a = wish_arith(val);
                int r = shell_setenv(name, a ? a : val);
                free(a);
                if (r) rc = 1;
            } else if (g_func_depth && !xflag) {
                /* bash: a scalar declare inside a function is local */
                if (frame_local(argv[i])) rc = 1;
            } else {
                if (shell_setenv(name, val)) rc = 1;
            }
            /* the marks land AFTER the assignment: declare -r x=v must be able to
             * set x (the readonly check in shell_setenv would refuse it otherwise) */
            if (rflag) wish_attr_set_ro(name);
            if (iflag) wish_attr_set_int(name);
            continue;
        }
        if (pflag) {
            if (wish_array_exists(name)) {
                long span = wish_array_span(name);
                printf("declare -a %s=(", name);
                int first = 1;
                for (long k = 0; k < span; k++) {
                    const char *e = wish_array_get_elem(name, k);
                    if (!e) continue; /* holes keep their index in the printout */
                    printf(first ? "[%ld]=\"%s\"" : " [%ld]=\"%s\"", k, e);
                    first = 0;
                }
                puts(")");
            } else {
                const char *v = shell_getenv(name);
                if (!v) { fprintf(stderr, "wish: declare: %s: not found\n", name); rc = 1; continue; }
                char flags[8];
                int fn = 0;
                if (wish_attr_is_int(name)) flags[fn++] = 'i';
                if (wish_attr_is_ro(name)) flags[fn++] = 'r';
                flags[fn] = 0;
                if (fn) printf("declare -%s %s=\"%s\"\n", flags, name, v);
                else printf("declare -- %s=\"%s\"\n", name, v);
            }
            continue;
        }
        /* a bare name: -a converts/preserves the array, -i/-r mark the attribute */
        if (aflag) {
            if (!wish_array_exists(name)) {
                const char *v = shell_getenv(name);
                if (v) { char *one[] = { (char *)v }; wish_array_replace(name, one, 1); }
                else wish_array_replace(name, NULL, 0);
            }
        }
        if (iflag) wish_attr_set_int(name);
        if (rflag) wish_attr_set_ro(name);
    }
    return rc;
}

int bi_break(char **argv, int is_continue) {
    if (!argv[1]) {
        if (is_continue) g_continue_depth = 1;
        else g_break_depth = 1;
        return 0;
    }
    char *e = NULL;
    long v = strtol(argv[1], &e, 10);
    if (!e || *e || v < 1) v = 1;
    if (v > 64) v = 64;
    if (is_continue) g_continue_depth = (int)v;
    else g_break_depth = (int)v;
    return 0;
}

int bi_return(char **argv) {
    int v = g_ctx.last_status;
    if (argv[1]) {
        char *e = NULL;
        v = (int)strtol(argv[1], &e, 10);
        if (!e || *e) { fprintf(stderr, "wish: return: %s: not a number\n", argv[1]); return 2; }
    }
    if (!g_func_depth) {
        fputs("wish: return: can only `return' from a function or sourced script\n", stderr);
        return 1;
    }
    g_return_flag = 1;
    g_return_status = v;
    return v;
}
