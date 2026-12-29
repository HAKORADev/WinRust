/* wish_lex.c — the lexer: a line becomes a token chain. Words carry their quoting as a list of
 * parts so the parser stays free of string surgery and the expander knows what to expand.
 * Operators: | || && ; & < > >> 2> 2>> &> 2>&1 (the "2" forms only open a word, bash's rule).
 * Pure C, no platform code. */
#include "wish.h"

/* ------------------------------------------------------------------- words --- */

Word *word_new(void) {
    Word *w = (Word *)calloc(1, sizeof(Word));
    if (!w) { fputs("wish: out of memory\n", stderr); exit(2); }
    return w;
}

void word_free(Word *w) {
    if (!w) return;
    Part *p = w->head;
    while (p) { Part *n = p->next; free(p->text); free(p); p = n; }
    free(w);
}

/* A word builder: characters land in a run (part) of one quoting mode; a mode change or the
 * end of the word flushes the run. Escaped characters force a literal run. */
typedef struct WBuild {
    Word *w;
    Buf run;
    int open;    /* a run is being built */
    int literal; /* the open run is literal (no $ expansion) */
} WBuild;

static void wb_flush(WBuild *b) {
    if (!b->open) return;
    Part *p = (Part *)calloc(1, sizeof(Part));
    if (!p) { fputs("wish: out of memory\n", stderr); exit(2); }
    p->text = buf_take(&b->run);
    p->flags = b->literal ? P_LITERAL : 0;
    if (b->w->tail) b->w->tail->next = p; else b->w->head = p;
    b->w->tail = p;
    b->open = 0;
}

static void wb_char(WBuild *b, char c, int literal) {
    if (!b->open || (literal && !b->literal)) {
        wb_flush(b);
        buf_init(&b->run);
        b->open = 1;
        b->literal = literal;
    }
    buf_putc(&b->run, c);
}

void word_add(Word *w, const char *text, int flags) {
    Buf b; buf_init(&b);
    buf_puts(&b, text);
    Part *p = (Part *)calloc(1, sizeof(Part));
    if (!p) { fputs("wish: out of memory\n", stderr); exit(2); }
    p->text = buf_take(&b);
    p->flags = flags;
    if (w->tail) w->tail->next = p; else w->head = p;
    w->tail = p;
}

/* ------------------------------------------------------------------- tokens --- */

static Tok *tok_new(int kind) {
    Tok *t = (Tok *)calloc(1, sizeof(Tok));
    if (!t) { fputs("wish: out of memory\n", stderr); exit(2); }
    t->kind = kind;
    return t;
}

void lex_free(Tok *t) {
    while (t) { Tok *n = t->next; word_free(t->word); free(t); t = n; }
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static Tok *finish_word(Tok *tail, Word **cur) {
    if (!*cur) return tail;
    tail->next = tok_new(TK_WORD);
    tail = tail->next;
    tail->word = *cur;
    *cur = NULL;
    return tail;
}

Tok *lex_line(const char *line) {
    Tok head; head.next = NULL; Tok *tail = &head;
    Word *cur = NULL;
    WBuild wb; wb.w = cur; wb.open = 0; wb.literal = 0; buf_init(&wb.run);
    const char *p = line;
    int err = 0;

    while (*p && !err) {
        char c = *p;
        if (is_space(c) || c == '\n') {
            if (cur) { wb.w = cur; wb_flush(&wb); tail = finish_word(tail, &cur); }
            p++;
            continue;
        }
        if (c == '|' || c == '&' || c == ';' || c == '<' || c == '>') {
            if (cur) { wb.w = cur; wb_flush(&wb); tail = finish_word(tail, &cur); }
            int kind;
            if (c == '|') { if (p[1] == '|') { kind = TK_OR; p += 2; } else { kind = TK_PIPE; p += 1; } }
            else if (c == ';') { kind = TK_SEMI; p += 1; }
            else if (c == '&') {
                if (p[1] == '>') { kind = TK_ALL; p += 2; }
                else if (p[1] == '&') { kind = TK_AND; p += 2; }
                else { kind = TK_BG; p += 1; }
            }
            else if (c == '<') { kind = TK_IN; p += 1; }
            else { if (p[1] == '>') { kind = TK_APPEND; p += 2; } else { kind = TK_OUT; p += 1; } }
            tail->next = tok_new(kind);
            tail = tail->next;
            continue;
        }
        /* stderr redirections: only when the digit opens a word, exactly like bash */
        if (c == '2' && !cur && p[1] == '>') {
            if (p[2] == '>') { tail->next = tok_new(TK_APPEND2); tail = tail->next; p += 3; continue; }
            if (p[2] == '&' && p[3] == '1') { tail->next = tok_new(TK_DUP21); tail = tail->next; p += 4; continue; }
            tail->next = tok_new(TK_OUT2); tail = tail->next; p += 2; continue;
        }

        if (!cur) { cur = word_new(); wb.w = cur; }

        if (c == '\'') {
            const char *q = strchr(p + 1, '\'');
            if (!q) { err = 1; fputs("wish: unterminated ' quote\n", stderr); break; }
            for (const char *s = p + 1; s < q; s++) wb_char(&wb, *s, 1);
            cur->quoted = 1;
            p = q + 1;
            continue;
        }
        if (c == '"') {
            p++;
            while (*p && *p != '"') {
                if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$')) { wb_char(&wb, p[1], 1); p += 2; continue; }
                wb_char(&wb, *p, 0);
                p++;
            }
            if (*p != '"') { err = 1; fputs("wish: unterminated \" quote\n", stderr); break; }
            cur->quoted = 1;
            p++;
            continue;
        }
        if (c == '\\' && p[1]) {
            wb_char(&wb, p[1], 1);
            cur->quoted = 1;
            p += 2;
            continue;
        }
        if (c == '\\' && !p[1]) { p++; continue; }
        wb_char(&wb, *p, 0);
        p++;
    }
    if (err) { lex_free(head.next); if (cur) { wb.w = cur; wb_flush(&wb); word_free(cur); } return NULL; }
    if (cur) {
        /* a word that ends with an open empty run still counts: "" yields one empty argument */
        if (!cur->head && cur->quoted) {
            Buf e; buf_init(&e);
            Part *pp = (Part *)calloc(1, sizeof(Part));
            if (!pp) { fputs("wish: out of memory\n", stderr); exit(2); }
            pp->text = buf_take(&e);
            pp->flags = P_LITERAL;
            cur->head = cur->tail = pp;
        }
        wb.w = cur; wb_flush(&wb);
        tail = finish_word(tail, &cur);
    }
    tail->next = tok_new(TK_EOF);
    return head.next;
}
