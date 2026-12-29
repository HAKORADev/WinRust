/* wish_util.c — growable buffers and vectors, small string helpers. Pure C, no platform code. */
#include "wish.h"

#ifndef _WIN32
#include <strings.h> /* strcasecmp */
#endif

void buf_init(Buf *b) { b->s = NULL; b->len = 0; b->cap = 0; }

void buf_free(Buf *b) { free(b->s); buf_init(b); }

static void buf_grow(Buf *b, size_t need) {
    if (b->len + need + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 32;
    while (cap < b->len + need + 1) cap *= 2;
    char *s = (char *)realloc(b->s, cap);
    if (!s) { fputs("wish: out of memory\n", stderr); exit(2); }
    b->s = s; b->cap = cap;
}

void buf_putn(Buf *b, const char *s, size_t n) {
    buf_grow(b, n);
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

void buf_putc(Buf *b, char c) { buf_putn(b, &c, 1); }

void buf_puts(Buf *b, const char *s) { buf_putn(b, s, strlen(s)); }

char *buf_take(Buf *b) {
    if (!b->s) { char *e = (char *)malloc(1); if (e) e[0] = 0; return e; }
    char *s = b->s;
    buf_init(b);
    return s;
}

void vec_init(Vec *v) { v->v = NULL; v->n = 0; v->cap = 0; }

void vec_free(Vec *v) {
    for (size_t i = 0; i < v->n; i++) free(v->v[i]);
    free(v->v);
    vec_init(v);
}

void vec_push(Vec *v, char *s) {
    if (v->n + 1 > v->cap) {
        size_t cap = v->cap ? v->cap * 2 : 16;
        char **nv = (char **)realloc(v->v, cap * sizeof(char *));
        if (!nv) { fputs("wish: out of memory\n", stderr); exit(2); }
        v->v = nv; v->cap = cap;
    }
    v->v[v->n++] = s;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(const char **)a, *(const char **)b); }

void vec_sort(Vec *v) { if (v->n > 1) qsort(v->v, v->n, sizeof(char *), cmp_str); }

int wish_strcasecmp(const char *a, const char *b) {
#ifdef _WIN32
    return _stricmp(a, b);
#else
    return strcasecmp(a, b);
#endif
}

char *wish_strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (!d) { fputs("wish: out of memory\n", stderr); exit(2); }
    memcpy(d, s, n);
    return d;
}

/* Removes terminal cursor-key escape sequences (ESC [ … letter) that cooked POSIX input
 * echoes into the buffer; harmless elsewhere. */
void wish_strip_escapes(char *line) {
    char *r = line, *w = line;
    while (*r) {
        if (r[0] == 0x1b && r[1] == '[') {
            r += 2;
            while (*r && (*r < 0x40 || *r > 0x7e)) r++; /* skip the parameter bytes */
            if (*r) r++;                                 /* the final byte */
            continue;
        }
        if (r[0] == 0x1b && r[1] == 'O') { r += 2; if (*r) r++; continue; }
        *w++ = *r++;
    }
    *w = 0;
}
