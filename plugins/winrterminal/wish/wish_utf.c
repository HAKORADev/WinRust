/* wish_utf.c — hand-rolled UTF-8 <-> UTF-16 conversion. No Windows APIs, so the same source
 * builds and is unit-tested on the host; the Windows path needs it for every wide call
 * (CreateProcessW, FindFirstFileW, ...) and the POSIX replica simply never calls it.
 *
 * Strict both ways: overlongs, encoded surrogates, past U+10FFFF, truncated sequences and
 * stray continuations are rejected (NULL) rather than mangled; UTF-16 side handles surrogate
 * pairs and refuses lone ones. */
#include "wish.h"

/* Decodes one UTF-8 code point; returns it and sets *used to the bytes consumed, or returns
 * 0 with *used == 0 when the input is invalid or truncated. */
static unsigned long utf8_decode(const char *s, size_t len, size_t *used) {
    *used = 0;
    if (!len) return 0;
    const unsigned char *p = (const unsigned char *)s;
    unsigned char c = p[0];
    if (c < 0x80) { *used = 1; return c; }
    unsigned long cp, lo, hi;
    size_t need;
    if (c >= 0xC2 && c <= 0xDF) { cp = c & 0x1Fu; need = 1; lo = 0x80; hi = 0x7FF; }
    else if (c >= 0xE0 && c <= 0xEF) { cp = c & 0x0Fu; need = 2; lo = 0x800; hi = 0xFFFF; }
    else if (c >= 0xF0 && c <= 0xF4) { cp = c & 0x07u; need = 3; lo = 0x10000; hi = 0x10FFFF; }
    else return 0; /* 0x80..0xC1 (stray continuation / overlong) and 0xF5..0xFF */
    if (len < need + 1) return 0;
    for (size_t k = 1; k <= need; k++) {
        if ((p[k] & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (p[k] & 0x3Fu);
    }
    if (cp < lo || cp > hi) return 0; /* overlong or beyond Unicode */
    if (cp >= 0xD800 && cp <= 0xDFFF) return 0; /* surrogate codes are not characters */
    *used = need + 1;
    return cp;
}

/* Encodes cp (valid by construction) and bumps *n; the caller's buffer is sized for the worst case. */
static void utf8_encode(unsigned long cp, char *out, size_t *n) {
    if (cp < 0x80) {
        out[(*n)++] = (char)cp;
    } else if (cp < 0x800) {
        out[(*n)++] = (char)(0xC0 | (cp >> 6));
        out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out[(*n)++] = (char)(0xE0 | (cp >> 12));
        out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        out[(*n)++] = (char)(0xF0 | (cp >> 18));
        out[(*n)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    }
}

wchar_t *wish_utf16(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    /* worst case: one code unit per byte (every multi-byte char consumes >= 2 bytes) */
    wchar_t *out = (wchar_t *)malloc((len + 1) * sizeof(wchar_t));
    if (!out) return NULL;
    size_t n = 0;
    for (size_t i = 0; i < len; ) {
        size_t used = 0;
        unsigned long cp = utf8_decode(s + i, len - i, &used);
        if (!used) { free(out); return NULL; }
        i += used;
        if (cp < 0x10000) {
            out[n++] = (wchar_t)cp;
        } else {
            cp -= 0x10000;
            out[n++] = (wchar_t)(0xD800 | (cp >> 10));
            out[n++] = (wchar_t)(0xDC00 | (cp & 0x3FF));
        }
    }
    out[n] = 0;
    return out;
}

char *wish_utf8(const wchar_t *w) {
    if (!w) return NULL;
    size_t len = 0;
    while (w[len]) len++;
    char *out = (char *)malloc(len * 4 + 1); /* worst case: four UTF-8 bytes per unit */
    if (!out) return NULL;
    size_t n = 0;
    for (size_t i = 0; i < len; ) {
        unsigned long cp = (unsigned long)(unsigned int)w[i];
        i++;
        if (cp >= 0xD800 && cp <= 0xDBFF) { /* high surrogate: the low one must follow */
            if (i >= len) { free(out); return NULL; }
            unsigned long lo = (unsigned long)(unsigned int)w[i];
            if (lo < 0xDC00 || lo > 0xDFFF) { free(out); return NULL; }
            i++;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) { /* lone low surrogate */
            free(out);
            return NULL;
        }
        utf8_encode(cp, out, &n);
    }
    out[n] = 0;
    return out;
}
