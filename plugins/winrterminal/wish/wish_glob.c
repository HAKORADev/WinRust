/* wish_glob.c — wildcard expansion. glob_match is a pure pattern matcher (* ? [abc] [!abc]
 * [a-z]); glob_expand walks the directory of the pattern's folder part and returns the sorted
 * matches, or NULL when nothing matched (the caller then keeps the literal pattern). */
#include "wish.h"

#include <ctype.h>
/* ---------------------------------------------------------------- pure matcher --- */

static int match_class(const char **pp, const char **sp) {
    /* [ ... ] with optional leading ! and ranges; returns 1 when **sp matches the class */
    const char *p = *pp + 1; /* past '[' */
    int negate = 0;
    if (*p == '!' || *p == '^') { negate = 1; p++; }
    int matched = 0;
    char c = **sp;
    int first = 1;
    while (*p && (first || *p != ']')) {
        first = 0;
        if (*p == '\\' && p[1]) p++;
        char lo = *p;
        if (!lo) break;
        if (p[1] == '-' && p[2] && p[2] != ']') {
            char hi = p[2];
            if ((unsigned char)c >= (unsigned char)lo && (unsigned char)c <= (unsigned char)hi) matched = 1;
            p += 3;
            continue;
        }
        if (c == lo) matched = 1;
        p++;
    }
    if (*p == ']') {
        *pp = p + 1;
        *sp = *sp + 1;
        return negate ? !matched : matched;
    }
    return -1; /* no closing ]: treat '[' literally */
}

int glob_match(const char *pat, const char *str) {
    const char *p = pat, *s = str;
    const char *star_p = NULL, *star_s = NULL;
    while (*s) {
        int matched = 0;
        if (*p == '*') { star_p = ++p; star_s = s; continue; }
        if (*p == '?') {
            matched = 1;
            p++;
        } else if (*p == '[') {
            const char *np = p, *ns = s;
            int r = match_class(&np, &ns);
            if (r > 0) { p = np; s = ns; continue; }
            /* r == 0: no match; r < 0: no closing ] so '[' compares literally */
            matched = (r < 0 && *p == *s);
            p++;
        } else if (*p == '\\' && p[1]) {
            matched = (p[1] == *s);
            p += 2;
        } else {
            matched = (*p == *s);
            p++;
        }
        if (matched) { s++; continue; }
        if (star_p) { p = star_p; s = ++star_s; continue; }
        return 0;
    }
    while (*p == '*') p++;
    return *p == 0;
}

/* ------------------------------------------------------- filesystem enumeration --- */

#ifdef _WIN32

/* the branch's own headers: FindFirstFileW's WIN32_FIND_DATAW lives in windows.h, and nothing
 * else in this translation unit pulls it in (the host POSIX replica below never compiles this,
 * so only a real Windows compile can catch a missing include here) */
#include <windows.h>

static wchar_t *dir_plus_pattern_w(const char *dir, const char *pat) {
    Buf b; buf_init(&b);
    if (*dir) { buf_puts(&b, dir); if (dir[strlen(dir) - 1] != '/' && dir[strlen(dir) - 1] != '\\') buf_putc(&b, '\\'); }
    buf_puts(&b, pat);
    wchar_t *w = wish_utf16(buf_take(&b));
    return w;
}

char **glob_expand(const char *pat) {
    if (!strpbrk(pat, "*?[")) return NULL;
    /* split dir/pattern at the last separator */
    const char *slash = NULL;
    for (const char *p = pat; *p; p++) if (*p == '/' || *p == '\\') slash = p;
    char *dir = NULL;
    const char *base;
    if (slash) {
        size_t n = (size_t)(slash - pat) + 1;
        dir = (char *)malloc(n + 1);
        if (!dir) { fputs("wish: out of memory\n", stderr); exit(2); }
        memcpy(dir, pat, n);
        dir[n] = 0;
        base = slash + 1;
    } else base = pat;
    if (!strpbrk(base, "*?[")) { free(dir); return NULL; }

    wchar_t *wpat = dir_plus_pattern_w(dir ? dir : ".", base);
    free(dir);
    if (!wpat) return NULL;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpat, &fd);
    free(wpat);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    Vec v; vec_init(&v);
    do {
        if (fd.cFileName[0] == '.' && base[0] != '.') continue; /* dotfiles only match a leading dot */
        char *name = wish_utf8(fd.cFileName);
        if (!name) continue;
        Buf full; buf_init(&full);
        if (slash) {
            size_t n = (size_t)(slash - pat) + 1;
            buf_putn(&full, pat, n);
        }
        buf_puts(&full, name);
        free(name);
        vec_push(&v, buf_take(&full));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (v.n == 0) { vec_free(&v); return NULL; }
    vec_sort(&v);
    vec_push(&v, NULL);
    return v.v;
}

#else /* POSIX replica path */

#include <dirent.h>
#include <sys/stat.h>

char **glob_expand(const char *pat) {
    if (!strpbrk(pat, "*?[")) return NULL;
    const char *slash = NULL;
    for (const char *p = pat; *p; p++) if (*p == '/') slash = p;
    char *dir = NULL;
    const char *base;
    if (slash) {
        size_t n = (size_t)(slash - pat) + 1;
        dir = (char *)malloc(n + 1);
        if (!dir) { fputs("wish: out of memory\n", stderr); exit(2); }
        memcpy(dir, pat, n);
        dir[n] = 0;
        base = slash + 1;
    } else base = pat;
    if (!strpbrk(base, "*?[")) { free(dir); return NULL; }

    DIR *d = opendir(dir && *dir ? dir : ".");
    free(dir);
    if (!d) return NULL;

    Vec v; vec_init(&v);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' && base[0] != '.') continue;
        if (!glob_match(base, e->d_name)) continue;
        Buf full; buf_init(&full);
        if (slash) {
            size_t n = (size_t)(slash - pat) + 1;
            buf_putn(&full, pat, n);
        }
        buf_puts(&full, e->d_name);
        vec_push(&v, buf_take(&full));
    }
    closedir(d);
    if (v.n == 0) { vec_free(&v); return NULL; }
    vec_sort(&v);
    vec_push(&v, NULL);
    return v.v;
}

#endif
