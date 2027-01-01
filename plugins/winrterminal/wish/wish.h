/* wish.h — wish, the Windows shell. A small POSIX-flavoured shell written in bare C against the
 * Windows CRT (a POSIX fallback keeps the same source buildable on a host for the replica tests).
 *
 * Honest naming: this is a NEW shell inspired by bash. It is NOT GNU bash; round 29 moved it
 * much closer to bash syntax (compound commands, command substitution, functions, arithmetic,
 * field splitting, [[ ]], heredocs) but full 1:1 bash compatibility is still not the goal.
 *
 * v2 scope: lex / parse / exec, pipes, redirections (incl. heredocs), environment variables,
 * globs, field splitting of unquoted expansions, compound commands (if/for/while/until/case,
 * functions, { }), command substitution $() and backticks, arithmetic $(( )) and (( )), [[ ]],
 * test/[ , the builtins listed in help, and bash-flavoured arrays (round 32: arr=(a b c),
 * arr[i]=v, arr+=(x y), ${arr[i]} ${arr[@]} ${#arr[@]}, unset arr — dense with unset holes;
 * subscripts are plain numbers). Deliberately not here: trap, getopts, aliases,
 * job tables, ${var/pat/rep}, [[ =~ ]], process substitution, set -x/-u. */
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
    TK_HEREDOC, /* <<       */
    TK_HEREDOC_DASH, /* <<- */
    TK_EOF
};
/* One part of a word: a run of characters with the same quoting rule. P_LITERAL parts (single
 * quotes, escapes) pass through untouched; P_DQUOTE parts (double quotes) expand $ but their
 * result is never field-split; bare parts (0) expand AND split like bash's default IFS. */
#define P_LITERAL 1
#define P_DQUOTE  2
typedef struct Part { struct Part *next; char *text; int flags; } Part;
typedef struct Word { Part *head, *tail; int quoted; struct Word *next; } Word;
typedef struct Tok { int kind; Word *word; struct Tok *next; } Tok;

Tok *lex_line(const char *line); /* token chain ending with TK_EOF; NULL on a lex error */
void lex_free(Tok *t);
Word *word_new(void);
void word_add(Word *w, const char *text, int flags); /* appends one part */
void word_free(Word *w);

/* -------------------------------------------------------------------- parser --- */
enum { C_SEQ = 0, C_AND, C_OR }; /* how a segment connects to the one after it */
enum { R_IN = 0, R_OUT, R_APPEND, R_OUT2, R_APPEND2, R_ALL, R_DUP21, R_HEREDOC };
typedef struct Redirect {
    struct Redirect *next; int kind; char *file;
    /* heredoc only: file holds the delimiter; hd_body is attached by the compound
     * executor from the lines the scanner collected; hd_expand = unquoted delimiter */
    char *hd_body; int hd_dash; int hd_expand;
} Redirect;
typedef struct Cmd {
    Word *argv;            /* NULL argv (all-empty word) is not produced by the parser */
    Redirect *redirs;
    struct Cmd *pipe_next; /* next command of the same pipeline */
    int dbl;               /* the first word was [[ : argv stays unexpanded for the evaluator */
} Cmd;
typedef struct Seg {
    Cmd *cmds;      /* the pipeline */
    int bg;         /* trailing & : run without waiting */
    int negate;     /* a leading ! : the pipeline status is inverted */
    int conn;       /* connection to the NEXT segment (C_SEQ/C_AND/C_OR) */
    struct Seg *next;
} Seg;

Seg *parse_line(Tok *t); /* builds segments; NULL on a parse error (t is not freed) */
void seg_free(Seg *s);

/* ------------------------------------------------------------------ expansion --- */
typedef struct WishCtx {
    int last_status;      /* $?  */
    char **args; int nargs; /* script/args: $0 .. $N, $* (args[0] is the script name) */
    unsigned long pid;    /* $$  */
    unsigned long last_bg;/* $!  */
} WishCtx;
extern WishCtx g_ctx;

/* Expands one word into argv entries. v1 never splits on IFS: the result is exactly one
 * string (the caller passes it through globbing unless the word was quoted). */
char *expand_word(const Word *w);

/* Hard expansion errors (r34, bash's abort semantics): ${x?msg} on an unset parameter,
 * a negative slice length on arrays or positional parameters, a scalar substring whose
 * end lands below 0, and slice words that are not arithmetic all ABORT the command with
 * rc 1 instead of warn-and-continue. The expander raises the flag; the executor checks
 * it right after expanding an argv (expand_argv hands back NULL) and skips the command. */
extern int wish_expand_failed; /* 1 while the current expansion has a hard error */
void wish_expand_fail(const char *fmt, ...); /* prints "wish: ..." and raises the flag */

/* ${x?msg} on a script (a non-interactive shell) also EXITS the script with rc 1, like
 * bash. The flag survives past the command abort; the script driver reads and clears it
 * after each run_text. */
int wish_take_script_exit(void); /* 1 when a ? abort asked to end the script; clears it */
int wish_script_exit_pending(void); /* 1 while the flag is up (the chunk loop polls it) */

/* bash field algorithm: one word becomes zero or more fields. Literal and quoted parts glue
 * to the current field; unquoted expansions are split on space/tab/newline; "$@" yields one
 * field per argument. Caller frees the strings in *fields. */
void expand_word_fields(const Word *w, Vec *fields);

/* positional-parameter storage owned by the shell (set --, shift, function calls, scripts) */
void ctx_set_args(char *const *args, int n);
void ctx_shift(int n);

/* variable reads that honour `local` frames before the process environment */
const char *shell_getenv(const char *name);
/* writes a variable (exports it — wish keeps one flat exported variable space). An
 * existing array name writes its element 0; a NAME[N] form writes that element. */
int shell_setenv(const char *name, const char *value); /* 0 ok, 1 refused (a readonly name) */

/* --------------------------------------------------------------- arrays --- */
/* Bash-flavoured arrays live in a shell-side table, never in the child environment
 * (bash keeps them out of env too). Dense storage with unset holes: a cleared element
 * reads as empty and is skipped by [@]/[*] and not counted by ${#arr[@]}. */
int wish_array_exists(const char *name);
int wish_array_count(const char *name);      /* set elements; -1 when not an array */
int wish_array_len(const char *name);        /* slots including unset holes; -1 when not an array */
void wish_array_replace(const char *name, char *const *elems, int n); /* copies; n==0 keeps an empty array */
void wish_array_append(const char *name, char *const *elems, int n);
void wish_array_set_elem(const char *name, long idx, const char *value); /* grows with unset holes */
const char *wish_array_get_elem(const char *name, long idx); /* NULL when unset or out of range */
void wish_array_unset(const char *name);
void wish_array_clear_elem(const char *name, long idx);
/* the slice span: one greater than the highest SET index (bash's "one greater than
 * the maximum specified parameter") — -1 when not an array */
long wish_array_span(const char *name);
/* a negative subscript counts from the span; -1 when |idx| exceeds it */
long wish_array_resolve(const char *name, long idx);
/* subshell isolation: snapshot() takes the current table out of the way, rollback()
 * frees what the subshell built and puts the snapped table back. Nestable. */
void wish_array_snapshot(void);
void wish_array_rollback(void);

/* declare attributes wish tracks: -i re-evaluates assigned values arithmetically,
 * -r refuses writes and unset (bash's "readonly variable") */
void wish_attr_set_int(const char *name);
void wish_attr_set_ro(const char *name);
int wish_attr_is_int(const char *name);
int wish_attr_is_ro(const char *name);
void wish_attr_drop(const char *name);
void wish_attr_base(const char *name, char *base, size_t basen); /* arr[3] → arr */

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
extern int g_errexit;      /* set -e : a failing command unwinds the script */
extern int g_fatal;        /* set by errexit: every run_text loop unwinds immediately */
extern int g_cond_depth;   /* >0 while running an if/while/until head: no errexit there */
extern int g_break_depth, g_continue_depth;   /* break / continue N: loop unwinds */
extern int g_return_flag, g_return_status;   /* return N: function / source unwinds */

/* runs one command text through the compound layer (scripts, wishrc, source, function
 * bodies, eval, command substitution); returns the status of its last command */
int run_text(const char *text);

/* runs the value of a command substitution ( $(cmd) / `cmd` ): its stdout, trailing
 * newlines stripped, as a malloc'd string; runs as a subshell (no env leaks out) */
char *wish_capture(const char *cmd);

/* runs a ( ... ) grouping as a subshell: fresh variables, same stdio; returns the status */
int run_isolated(const char *cmd);

/* raw (no field splitting) expansion of one text: used for case words and ${} operator words */
char *expand_raw_value(const char *s);

/* the new builtins that live in wish_ctrl.c */
int bi_shift(char **argv);
int bi_eval(char **argv);
int bi_source(char **argv);
int bi_local(char **argv);
int bi_declare(char **argv); /* typeset is the same builtin */
int bi_break(char **argv, int is_continue);
int bi_return(char **argv);

/* shell functions */
void func_add(const char *name, char *body); /* takes ownership of body */
const char *func_body(const char *name);     /* NULL when the name is not a function */
int run_function(const char *name, char *const *callargs);

/* local-variable frames (pushed per function call / source) */
void frame_push(void);
void frame_pop(void);
int frame_local(const char *assignment); /* 0 ok, 1 outside a function */
int frame_unset(const char *name);       /* 1 when a frame held the name */

/* the compound-command scanner: how many bytes of s form the next complete command.
 * Returns 0 with *end set (execute s[0..*end)), 1 when more input is needed, -1 on an
 * error (message already printed). Collected heredoc bodies land in *heredocs. */
int scan_next_command(const char *s, size_t *end, Vec *heredocs);

/* arithmetic: evaluates an expression into a malloc'd decimal string; NULL on error;
 * the long-long form reports errors by status (1) and is what the (( )) command uses */
char *wish_arith(const char *expr);
int wish_arith_ll(const char *expr, long long *out);

/* [[ ]] evaluator over raw words (the first word is "[["); returns the status */
int dbl_bracket_eval(const Word *words);

/* the test/[ builtin over an expanded argv */
int wish_test_argv(char **argv);

/* printf-style helpers shared with the builtins */
int wish_printf_argv(char **argv);
int wish_read_argv(char **argv);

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
/* a valid shell variable name (for assignment detection) */
int wish_is_name(const char *s);

#endif /* WISH_H */
