/* wish_expand.c — $variable expansion inside word parts. Literal parts (single quotes, escapes)
 * pass through untouched; expandable parts (bare and double-quoted text) understand:
 *   $NAME  ${NAME}  $?  $$  $0..$9  $*   and a lone $ stays literal.
 * Missing variables expand to nothing (bash's default). v1 does not split words on IFS: one
 * word expands to exactly one argument. Pure C, no platform code. */
#include "wish.h"

WishCtx g_ctx = { 0, NULL, 0, 0 };

static int name_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int name_char(char c) { return name_start(c) || (c >= '0' && c <= '9'); }

static void expand_run(Buf *out, const char *s) {
    for (const char *p = s; *p;) {
        if (*p != '$') { buf_putc(out, *p++); continue; }
        p++;
        if (*p == '$') { /* $$ */
            char n[32];
            snprintf(n, sizeof n, "%lu", g_ctx.pid);
            buf_puts(out, n);
            p++;
            continue;
        }
        if (*p == '?') { /* $? */
            char n[32];
            snprintf(n, sizeof n, "%d", g_ctx.last_status);
            buf_puts(out, n);
            p++;
            continue;
        }
        if (*p == '{') { /* ${NAME} */
            const char *e = strchr(p + 1, '}');
            if (e) {
                size_t n = (size_t)(e - (p + 1));
                char name[128];
                if (n > 0 && n < sizeof name) {
                    memcpy(name, p + 1, n);
                    name[n] = 0;
                    const char *v = getenv(name);
                    if (v) buf_puts(out, v);
                }
                p = e + 1;
                continue;
            }
            buf_putc(out, '$'); /* unterminated ${ : literal */
            continue;
        }
        if (*p >= '0' && *p <= '9') { /* positional parameters $0..$9 */
            int i = *p - '0';
            if (g_ctx.args && i < g_ctx.nargs) buf_puts(out, g_ctx.args[i]);
            p++;
            continue;
        }
        if (*p == '*') { /* $*: the arguments joined with spaces */
            if (g_ctx.args) {
                for (int i = 1; i < g_ctx.nargs; i++) {
                    if (i > 1) buf_putc(out, ' ');
                    buf_puts(out, g_ctx.args[i]);
                }
            }
            p++;
            continue;
        }
        if (name_start(*p)) { /* $NAME */
            Buf name; buf_init(&name);
            while (name_char(*p)) buf_putc(&name, *p++);
            char *n = buf_take(&name);
            const char *v = getenv(n);
            if (v) buf_puts(out, v);
            free(n);
            continue;
        }
        buf_putc(out, '$'); /* a lone $: literal */
    }
}

char *expand_word(const Word *w) {
    Buf out; buf_init(&out);
    if (!w) return buf_take(&out);
    for (Part *p = w->head; p; p = p->next) {
        if (p->flags & P_LITERAL) buf_puts(&out, p->text);
        else expand_run(&out, p->text);
    }
    return buf_take(&out);
}
