/* wish.h — wish, the Windows shell. A small POSIX-flavoured shell written in bare C against the
 * Windows CRT (a POSIX fallback keeps the same source buildable on a host for the replica tests).
 *
 * Honest naming: this is a NEW shell inspired by bash. It is NOT GNU bash and does not aim at
 * full bash compatibility; the user named it "wish" and that is the design, not a shortfall.
 *
 * v1 scope: lex / parse / exec, pipes, redirections, environment variables, globs, builtins
 * (cd pwd echo exit export unset env set which type clear help), scripts via -c or a file.
 * Deliberately not in v1: job control tables, IFS word splitting of $var, command substitution,
 * functions, arithmetic, arrays, for/if/while. */
#ifndef WISH_H
#define WISH_H

/* MSVC's secure-CRT deprecation noise (getenv, strcpy, ...) is exactly that: noise. Every .c
 * includes this header first, so one define here silences it for clang/cl alike before any CRT
 * header is seen; a bare clang on the CI box turned that stderr line into a fatal pwsh error. */
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- dynamic buffer --- */
typedef struct Buf { char *s; size_t len, cap; } Buf;
void buf_init(Buf *b);
void buf_free(Buf *b);
void buf_putc(Buf *b, char c);
void buf_puts(Buf *b, const char *s);
void buf_putn(Buf *b, const char *s, size_t n);
char *buf_take(Buf *b); /* hand the string over, reset the buffer */

/* ------------------------------------------------------- growable char* vector --- */
typedef struct Vec { char **v; size_t n, cap; } Vec;
void vec_init(Vec *v);
void vec_free(Vec *v);
void vec_push(Vec *v, char *s); /* takes ownership of s */
void vec_sort(Vec *v);

/* --------------------------------------------------------------------- lexer --- */
enum {
    TK_WORD = 0, TK_PIPE, TK_AND, TK_OR, TK_SEMI, TK_BG,
    TK_IN,      /* <        */
    TK_OUT,     /* >        */
    TK_APPEND,  /* >>       */
    TK_OUT2,    /* 2>       */
    TK_APPEND2, /* 2>>      */
    TK_ALL,     /* &>       */
    TK_DUP21,   /* 2>&1     */
    TK_EOF
};
/* One part of a word: a run of characters with the same quoting rule. Single-quoted text and
 * backslash escapes are literal (P_LITERAL); bare and double-quoted text expand $vars. */
#define P_LITERAL 1
typedef struct Part { struct Part *next; char *text; int flags; } Part;
typedef struct Word { Part *head, *tail; int quoted; struct Word *next; } Word;
typedef struct Tok { int kind; Word *word; struct Tok *next; } Tok;

Tok *lex_line(const char *line); /* token chain ending with TK_EOF; NULL on a lex error */
void lex_free(Tok *t);
Word *word_new(void);
void word_add(Word *w, const char *text, int flags); /* appends one part */
void word_free(Word *w);

/* -------------------------------------------------------------------- parser --- */
enum { R_IN = 0, R_OUT, R_APPEND, R_OUT2, R_APPEND2, R_ALL, R_DUP21 };
enum { C_SEQ = 0, C_AND, C_OR }; /* how a segment connects to the one after it */
typedef struct Redirect { struct Redirect *next; int kind; char *file; } Redirect;
typedef struct Cmd {
    Word *argv;            /* NULL argv (all-empty word) is not produced by the parser */
    Redirect *redirs;
    struct Cmd *pipe_next; /* next command of the same pipeline */
} Cmd;
typedef struct Seg {
    Cmd *cmds;      /* the pipeline */
    int bg;         /* trailing & : run without waiting */
    int conn;       /* connection to the NEXT segment (C_SEQ/C_AND/C_OR) */
    struct Seg *next;
} Seg;

Seg *parse_line(Tok *t); /* builds segments; NULL on a parse error (t is not freed) */
void seg_free(Seg *s);

/* ------------------------------------------------------------------ expansion --- */
typedef struct WishCtx {
    int last_status;      /* $?  */
    char **args; int nargs; /* script/args: $0 .. $9, $* (args[0] is the script name) */
    unsigned long pid;    /* $$  */
} WishCtx;
extern WishCtx g_ctx;

/* Expands one word into argv entries. v1 never splits on IFS: the result is exactly one
 * string (the caller passes it through globbing unless the word was quoted). */
char *expand_word(const Word *w);

/* ---------------------------------------------------------------------- glob --- */
/* Pure pattern matcher: * ? [abc] [!abc] [a-z]. No ** , no brace expansion. */
int glob_match(const char *pat, const char *str);
/* Expands a pattern against the filesystem, sorted; NULL when nothing matches (the caller
 * then keeps the literal pattern, bash's default without nullglob). */
char **glob_expand(const char *pat);

/* ---------------------------------------------------------------------- exec --- */
/* Runs a parsed line; returns the status of the last command ($?). */
int exec_line(Seg *segs, int interactive);
/* Runs one command; returns 0 when a builtin handled it, -1 when it is external. */
int run_builtin(Cmd *c);
/* Runs a builtin by name with an already-expanded argv (the --exec child path). */
int run_builtin_argv(char **argv);
extern int g_quit;         /* set by the exit builtin */
extern int g_interactive;  /* prompt and Ctrl+C behaviour */
extern int g_busy;         /* a child is running (defined in wish_exec.c, used by main) */

/* search PATH (plus the Windows program extensions) for name; malloc'd full path or NULL */
char *which_search(const char *name);

/* ------------------------------------------------------------ utf16 helpers --- */
/* declared unconditionally: the codec in wish_utf.c is pure C and the host tests exercise it;
 * only the Windows code paths call it in production */
wchar_t *wish_utf16(const char *s);   /* malloc'd UTF-16 from UTF-8, NULL on failure */
char *wish_utf8(const wchar_t *w);    /* malloc'd UTF-8 from UTF-16, NULL on failure */

/* -------------------------------------------------------------------- utils --- */
int wish_strcasecmp(const char *a, const char *b);
char *wish_strdup(const char *s);
/* strips terminal cursor-key escape sequences (ESC [ A and friends) from a cooked line */
void wish_strip_escapes(char *line);

#endif /* WISH_H */
