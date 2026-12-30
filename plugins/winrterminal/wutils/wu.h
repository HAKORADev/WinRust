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

/* --------------------------------------------------- pure helpers the tests hit --- */
/* The grep pattern subset, compiled and matched with a small backtracker:
 *   literal  .  *  ^  $  [class] (ranges, leading ^ or ! negates, ] may be first)  \x escape
 *   plus, with -E: | top-level alternation and + ? postfix on single-char atoms.
 * Returns 1 when the whole pattern matches somewhere in s (grep semantics), 0 when not,
 * -1 when the pattern itself is malformed (grep: "unmatched [", trailing \ ...). */
int wu_rx_match_ex(const char *pat, const char *s, int icase, int ere);
int wu_rx_match(const char *pat, const char *s); /* the plain, case-sensitive default */

/* "drwxr-xr-x"-style string from the flags wu_list_dir reports; out needs 11 bytes */
void wu_mode_str(int isdir, int readonly, char out[11]);

/* --------------------------------------------------------------- misc helpers --- */

void wu_die(void); /* out of memory: one line and exit(2), same convention as wish */

/* the utf codec lives in the shell's wish_utf.c, linked into this exe too */
wchar_t *wish_utf16(const char *s);
char *wish_utf8(const wchar_t *w);

#endif /* WU_H */
