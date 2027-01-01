/* wu.h — wutils, the wave-1 GNU-coreutils-flavoured tool set for the WinRust terminal.
 *
 * One multi-call exe (wutils.exe) that dispatches on argv[0]'s basename or on the first
 * argument, busybox-style; wish.exe falls back to it for the applet names, so `ls`, `grep` &
 * friends work in the shell without 13 separate exes in the payload.
 *
 * Honest scope (wave 1): cat cp echo grep head ls mkdir mv pwd rm tail touch wc — POSIX-flavoured
 * behaviour on a Windows base (Win32 wide APIs for paths, the CRT for streams). Not GNU: no
 * owners/ACLs in ls -l, no touch -t, no head -c, grep speaks the regex subset listed in wu_grep's
 * usage, not full ERE/BRE. Documented in each applet's usage line, not hidden.
 *
 * Every .c includes this header first; same secure-CRT silence as wish.h. */
#ifndef WU_H
#define WU_H

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601 /* CreateSymbolicLinkW is declared from Vista's SDK level up */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h> /* inside the branch: the r25 lesson, the CI's clang compiles this half */
#endif

/* ------------------------------------------------------------- applet entries --- */
int wu_cat(int argc, char **argv);
int wu_echo(int argc, char **argv);
int wu_head(int argc, char **argv);
int wu_tail(int argc, char **argv);
int wu_wc(int argc, char **argv);
int wu_grep(int argc, char **argv);
int wu_pwd(int argc, char **argv);
int wu_mkdir(int argc, char **argv);
int wu_rm(int argc, char **argv);
int wu_touch(int argc, char **argv);
int wu_cp(int argc, char **argv);
int wu_mv(int argc, char **argv);
int wu_ls(int argc, char **argv);

/* ------------------------------------------------ wave-2 applets (round 27) --- */
int wu_basename(int argc, char **argv);
int wu_date(int argc, char **argv);
int wu_df(int argc, char **argv);
int wu_dirname(int argc, char **argv);
int wu_du(int argc, char **argv);
int wu_false(int argc, char **argv);
int wu_find(int argc, char **argv);
int wu_ln(int argc, char **argv);
int wu_rmdir(int argc, char **argv);
int wu_sed(int argc, char **argv);
int wu_sleep(int argc, char **argv);
int wu_sort(int argc, char **argv);
int wu_tee(int argc, char **argv);
int wu_true(int argc, char **argv);
int wu_uniq(int argc, char **argv);
int wu_yes(int argc, char **argv);

/* ------------------------------------------------ wave-3 applets (round 28) --- */
int wu_cut(int argc, char **argv);
int wu_env(int argc, char **argv);
int wu_nl(int argc, char **argv);
int wu_seq(int argc, char **argv);
int wu_stat(int argc, char **argv);
int wu_tr(int argc, char **argv);
int wu_which(int argc, char **argv);

/* ------------------------------------------------ wave-4 applets (round 30) --- */
int wu_readlink(int argc, char **argv);
int wu_realpath(int argc, char **argv);
int wu_tac(int argc, char **argv);
int wu_xargs(int argc, char **argv);

/* ------------------------------------------------------- shared fs primitives --- */
/* All return 0 on success, -1 on failure; the callers print. Paths are UTF-8 everywhere:
 * the Windows side converts with wish_utf16/wish_utf8, the POSIX side passes them through. */
int wu_is_dir(const char *path);          /* 1 directory, 0 file-or-missing */
int wu_exists(const char *path);          /* 1 anything */
int wu_mkdir_one(const char *path);
int wu_unlink_one(const char *path);
int wu_rmdir_one(const char *path);
int wu_copy_file(const char *src, const char *dst);
int wu_move_one(const char *src, const char *dst); /* rename with a cross-volume fallback */
int wu_touch_file(const char *path);      /* create when missing, bump mtime either way */

typedef struct WuEnt {
    char *name;         /* entry name, not the full path */
    long long size;
    long long mtime;    /* seconds since the epoch, local rendering is the caller's job */
    int isdir;
    int readonly;
} WuEnt;
/* Sorted by name; NULL on error (errno-style caller message). The dot entries are included
 * only when the platform walk naturally yields them — ls filters -a itself. */
WuEnt *wu_list_dir(const char *path, int *count);
void wu_free_ents(WuEnt *e, int count);

/* malloc'd "a/b" (POSIX) or "a\b" (Windows); NULL only when out of memory */
char *wu_path_join(const char *a, const char *b);

/* stats one path into a WuEnt; dispname is what a listing prints (a "." row keeps the
 * short name) and is borrowed into e->name — the caller owns that storage, not WuEnt */
int wu_stat_ent(const char *path, const char *dispname, WuEnt *e);

/* guards shared by rm and find -delete: an operand that is . or .. in its last component,
 * and a filesystem root ("/", "\\", "C:", "C:\\") */
int wu_final_dot(const char *p);
int wu_root_like(const char *p);

/* --------------------------------------------------- pure helpers the tests hit --- */
/* The grep pattern subset, compiled and matched with a small backtracker:
 *   literal  .  *  ^  $  [class] (ranges, leading ^ or ! negates, ] may be first)  \x escape
 *   plus, with -E: | top-level alternation and + ? postfix on single-char atoms.
 * Returns 1 when the whole pattern matches somewhere in s (grep semantics), 0 when not,
 * -1 when the pattern itself is malformed (grep: "unmatched [", trailing \ ...). */
int wu_rx_match_ex(const char *pat, const char *s, int icase, int ere);
int wu_rx_match(const char *pat, const char *s); /* the plain, case-sensitive default */

/* the same subset with positions: the first match at or after s[from], 1 with the match
 * offsets set, 0 without, -1 on a malformed pattern. sed's s command is built on it. */
int wu_rx_search_ex(const char *pat, const char *s, long from, int icase, int ere,
                    long *mstart, long *mend);

/* the search plus capture spans (round 34): caps[g*2] / caps[g*2+1] hold group g's span
 * in s for g = 1..9, in pattern order (BRE \(..\) and ERE (..) alike); a group that did
 * not participate is -1, so an unset \1 in sed's replacement expands empty. */
int wu_rx_search_caps(const char *pat, const char *s, long from, int icase, int ere,
                      long *mstart, long *mend, long caps[20]);

/* how many capture groups the pattern opens (1..9 for sed's \N validation; -1 when
 * unbalanced — the compile refuses those anyway) */
int wu_rx_count_groups(const char *pat, int ere);

/* grep -w semantics: the match must start on a word boundary and end on one */
int wu_rx_word_match_ex(const char *pat, const char *s, int icase, int ere);

/* the find -name glob subset: * ? [class] (ranges, !/^ negation, a leading ] is literal),
 * \x escapes. 1 match, 0 not, -1 malformed (unmatched [ or trailing \) */
int wu_fnmatch(const char *pat, const char *s);

/* "drwxr-xr-x"-style string from the flags wu_list_dir reports; out needs 11 bytes */
void wu_mode_str(int isdir, int readonly, char out[11]);

/* -------------------------------------------------- wave-3 pure helpers --- */
/* cut's LIST grammar: comma-separated N, N-, -M, N-M, 1-based. Returns the merged,
 * ascending, non-overlapping ranges in *out (malloc'd, the caller frees) and their count,
 * or -1 on malformed input (bad syntax, a 0 field, a descending range). */
typedef struct WuRange { long lo, hi; } WuRange;
int wu_ranges_parse(const char *spec, WuRange **out);

/* tr's set grammar (the honest subset): literals, a-z ranges with raw endpoints, \n \t \r
 * \a \b \f \v \\ and \NNN octal escapes. present[] marks the bytes, ordered[] keeps the
 * first-occurrence order (what positional translation maps through). Returns 0 ok,
 * -1 malformed (unknown escape, reversed range), -2 for the unsupported [:class:] and
 * [c*n] bracket forms — tr rejects those instead of mis-reading them. */
int wu_tr_build(const char *s, unsigned char present[256], unsigned char ordered[256],
                int *nordered);

/* uniq's -f/-s skip: leap over `fields` blank-separated fields (leading blanks first),
 * then `chars` more characters. Returns a pointer into s. */
const char *wu_uniq_skip(const char *s, long fields, long chars);

/* sort -h's human numbers: an optional sign, a decimal number, then one optional size
 * letter K M G T P E (any case, 1024-based like GNU). 1 ok with the value in *out,
 * 0 unparseable (sort falls back to its string compare for those pairs). */
int wu_parse_hnum(const char *s, double *out);

/* -------------------------------------------------- wave-4 pure helpers --- */
/* the lexical path canonicalizer behind realpath and readlink -f: makes path absolute
 * against cwd, drops "." and empties, resolves ".." (popping at the root only for absolute
 * paths), collapses separators and trailing slashes. win selects "\" + a "C:" drive prefix
 * versus "/". 0 ok, -1 overflow or an unusable input, -2 for a drive-relative operand. */
int wu_path_normalize(const char *path, const char *cwd, int win, char *out, size_t outn);

/* xargs' default whitespace splitter (pure): NUL-terminates each item in place, fills
 * items[0..cap-1], returns the item count */
int wu_xargs_split(char *buf, char **items, int cap);

/* wc -m's UTF-8 code-point count over a buffer: a complete sequence counts one, an invalid
 * or truncated sequence counts zero (GNU's behaviour in a UTF-8 locale, probed on 9.7) */
long long wu_utf8_count_chars(const char *p, size_t n);

/* ------------------------------------------------ wave-5 applet (round 32) --- */
int wu_printf(int argc, char **argv);

/* -------------------------------------------------- wave-5 pure helpers --- */
/* sort's key start for -k N (1-based): the key runs from field N to the end of the line.
 * has_sep selects GNU sort -t C's single-separator split over the blank-run default;
 * k < 2 returns the whole line (GNU's whole-line key optimisation for -k1), a line with
 * fewer fields yields an empty key at its end. */
const char *wu_sort_key_ex(const char *s, long k, int has_sep, char sep);

/* --------------------------------------------------------------- misc helpers --- */

void wu_die(void); /* out of memory: one line and exit(2), same convention as wish */

/* the shared line reader (\n kept, so byte counts stay exact); 1 line read, 0 EOF.
 * Public since wave 2: sort, uniq, sed and tee walk the same streams. */
int wu_read_line(FILE *f, char **out, size_t *cap);

/* the shared stream openers: "-" means stdin, paths are UTF-8, NULL on failure */
FILE *wu_open_read(const char *path);
void wu_close_read(FILE *f);
void wu_print_open_error(const char *prog, const char *path);

/* the utf codec lives in the shell's wish_utf.c, linked into this exe too */
wchar_t *wish_utf16(const char *s);
char *wish_utf8(const wchar_t *w);

#endif /* WU_H */
