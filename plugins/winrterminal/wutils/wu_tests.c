/* wu_tests.c — the host unit harness for wutils' pure halves (rounds 26-30). The end-to-end
 * battery (the applets against a real temp tree, plus wish's fallback through a real pipe)
 * lives in scripts/verify_replica_r26.sh (wave 1), verify_replica_r27.sh (wave 2),
 * verify_replica_r28.sh (wave 3) and verify_replica_r30.sh (wave 4); this file pins the
 * logic those scripts cannot reach: the regex subset, the -name glob, the applet dispatch,
 * the mode strings, path joins, cut's LIST grammar, tr's set grammar, uniq's -f/-s skip,
 * sort -h's human numbers, the wave-4 path normalizer, xargs' splitter and wc -m's UTF-8
 * counter. */
#include "wu.h"
#include "wu_applets.h"

static int total = 0, fails = 0;
#define CHECK(cond) do { \
    total++; \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); fails++; } \
} while (0)

/* ------------------------------------------------------------ the applet table --- */

static void test_applets(void) {
    CHECK(wu_applet_id("basename") == 0);
    CHECK(wu_applet_id("cat") == 1);
    CHECK(wu_applet_id("cut") == 3);
    CHECK(wu_applet_id("env") == 9);
    CHECK(wu_applet_id("nl") == 18);
    CHECK(wu_applet_id("seq") == 23);
    CHECK(wu_applet_id("stat") == 26);
    CHECK(wu_applet_id("tr") == 30);
    CHECK(wu_applet_id("wc") == 33);
    CHECK(wu_applet_id("which") == 34);
    CHECK(wu_applet_id("yes") == 35);
    CHECK(wu_applet_id("LS") == 15);      /* names match case-insensitively */
    CHECK(wu_applet_id("Tail") == 27);
    CHECK(wu_applet_id("SED") == 22);
    CHECK(wu_applet_id("nope") == -1);
    CHECK(wu_applet_id("") == -1);
    CHECK(wu_applet_id(NULL) == -1);
    char base[64];
    wu_applet_base("C:\\x\\LS.EXE", base, sizeof base);
    CHECK(strcmp(base, "ls") == 0);
    wu_applet_base("/usr/bin/wc", base, sizeof base);
    CHECK(strcmp(base, "wc") == 0);
    wu_applet_base("grep.bat", base, sizeof base);
    CHECK(strcmp(base, "grep") == 0);
    wu_applet_base("wutils.exe", base, sizeof base);
    CHECK(strcmp(base, "wutils") == 0);
    CHECK(wu_applet_id_of_arg0("D:\\bin\\TAIL.exe") == 27);
    CHECK(wu_applet_id_of_arg0("D:\\bin\\UNIQ.exe") == 32);
    CHECK(wu_applet_id_of_arg0("some-random-tool") == -1);
    CHECK(WU_APPLET_N == 41); /* wave 4: readlink realpath tac xargs; wave 5: printf */
}

/* ------------------------------------------------------- the regex subset --- */

static void test_regex(void) {
    /* literals and grep's search-anywhere semantics */
    CHECK(wu_rx_match("abc", "xxabcyy") == 1);
    CHECK(wu_rx_match("abc", "abx") == 0);
    CHECK(wu_rx_match("", "anything") == 1); /* the empty pattern matches everywhere */

    /* anchors */
    CHECK(wu_rx_match("^abc", "abcd") == 1);
    CHECK(wu_rx_match("^abc", "xabc") == 0);
    CHECK(wu_rx_match("abc$", "xxabc") == 1);
    CHECK(wu_rx_match("abc$", "abcx") == 0);
    CHECK(wu_rx_match("^abc$", "abc") == 1);
    CHECK(wu_rx_match("^abc$", "abcd") == 0);

    /* dot */
    CHECK(wu_rx_match("a.c", "abc") == 1);
    CHECK(wu_rx_match("a.c", "axc") == 1);
    CHECK(wu_rx_match("a.c", "ac") == 0);
    CHECK(wu_rx_match("a.c", "a\nc") == 0); /* dot never eats a newline */

    /* star on a literal */
    CHECK(wu_rx_match("ab*c", "ac") == 1);
    CHECK(wu_rx_match("ab*c", "abbc") == 1);
    CHECK(wu_rx_match("ab*c", "abbbc") == 1);
    CHECK(wu_rx_match("ab*c", "a") == 0);
    CHECK(wu_rx_match("a*b", "aaab") == 1);

    /* star on dot and classes */
    CHECK(wu_rx_match("a.*c", "abxyzc") == 1);
    CHECK(wu_rx_match(".*end$", "the end") == 1);
    CHECK(wu_rx_match("[0-9]*x", "x") == 1);
    CHECK(wu_rx_match("[0-9]*x", "42x") == 1);

    /* classes */
    CHECK(wu_rx_match("[abc]x", "bx") == 1);
    CHECK(wu_rx_match("[abc]x", "dx") == 0);
    CHECK(wu_rx_match("[^0-9]x", "ax") == 1);
    CHECK(wu_rx_match("[^0-9]x", "5x") == 0);
    CHECK(wu_rx_match("[a-c]z", "bz") == 1);
    CHECK(wu_rx_match("[a-c]z", "dz") == 0);
    CHECK(wu_rx_match("[]x]", "]") == 1); /* a literal ] may be the first member */
    CHECK(wu_rx_match("[]x]", "x") == 1);

    /* escapes */
    CHECK(wu_rx_match("a\\.b", "a.b") == 1);
    CHECK(wu_rx_match("a\\.b", "axb") == 0);
    CHECK(wu_rx_match("a\\*b", "a*b") == 1);
    CHECK(wu_rx_match("a\\*b", "axb") == 0);

    /* case folding is opt-in */
    CHECK(wu_rx_match_ex("abc", "xABCx", 1, 0) == 1);
    CHECK(wu_rx_match_ex("abc", "xABCx", 0, 0) == 0);
    CHECK(wu_rx_match_ex("[a-z]+", "ABC", 1, 1) == 1);

    /* -E: +, ?, braces and top-level alternation */
    CHECK(wu_rx_match_ex("ab+c", "abbbc", 0, 1) == 1);
    CHECK(wu_rx_match_ex("ab+c", "ac", 0, 1) == 0);
    CHECK(wu_rx_match_ex("colou?r", "color", 0, 1) == 1);
    CHECK(wu_rx_match_ex("colou?r", "colour", 0, 1) == 1);
    CHECK(wu_rx_match_ex("colou?r", "colouur", 0, 1) == 0);
    CHECK(wu_rx_match_ex("^a{3}$", "aaa", 0, 1) == 1);
    CHECK(wu_rx_match_ex("^a{3}$", "aa", 0, 1) == 0);
    CHECK(wu_rx_match_ex("^a{2,3}$", "aa", 0, 1) == 1);
    CHECK(wu_rx_match_ex("^a{2,3}$", "aaaa", 0, 1) == 0);
    CHECK(wu_rx_match_ex("^a{2,}$", "aaaa", 0, 1) == 1);
    CHECK(wu_rx_match_ex("^a{2,}$", "a", 0, 1) == 0);
    CHECK(wu_rx_match_ex("cat|dog", "hotdog", 0, 1) == 1);
    CHECK(wu_rx_match_ex("cat|dog", "bird", 0, 1) == 0);
    CHECK(wu_rx_match_ex("^cat|dog$", "cat", 0, 1) == 1);
    CHECK(wu_rx_match_ex("^cat|dog$", "dog", 0, 1) == 1);
    CHECK(wu_rx_match_ex("^cat|dog$", "catx", 0, 1) == 1); /* ^cat matches from the start */
    CHECK(wu_rx_match_ex("a[|]b", "a|b", 0, 1) == 1); /* | inside a class never splits */

    /* groups (round 32): ( ) build a sub-expression, postfix ops apply to it, and an
     * unmatched ) stays a literal (GNU grep's rule) while ( is literal without -E */
    CHECK(wu_rx_match_ex("a(b)c", "a(b)c", 0, 0) == 1); /* BRE: parens are literals */
    CHECK(wu_rx_match_ex("(a|b)+", "abab", 0, 1) == 1); /* the r32 group engine */
    CHECK(wu_rx_match_ex("second|third", "xxsecondyy", 0, 1) == 1);

    /* + and ? are BRE literals without -E */
    CHECK(wu_rx_match_ex("ab+c", "ab+c", 0, 0) == 1);
    CHECK(wu_rx_match_ex("ab+c", "abbbc", 0, 0) == 0);

    /* malformed patterns are reported, never silently matched */
    CHECK(wu_rx_match("a[", "x") == -1);
    CHECK(wu_rx_match("*", "x") == -1);
    CHECK(wu_rx_match("a\\", "x") == -1);
    CHECK(wu_rx_match_ex("^a{2,1}", "aa", 0, 1) == -1);

    /* pathological input must end, not hang */
    CHECK(wu_rx_match_ex("a*a*a*a*a*a*a*a*b", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaac", 0, 0) == 0);

    /* the engine keeps matching at the end position, so anchor-only patterns behave: */
    CHECK(wu_rx_match("^$", "") == 1);      /* an empty line matches ^$ (was blind in r26) */
    CHECK(wu_rx_match("$", "hello") == 1);  /* $ anchors at the end of any line */
    CHECK(wu_rx_match("^$", "x") == 0);
}

/* ------------------------------------------- the search-with-positions engine --- */

static void test_rx_search(void) {
    long ms, me;
    /* first match and its offsets */
    CHECK(wu_rx_search_ex("b+", "aabbbcc", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 2 && me == 5);
    /* searching from an offset skips earlier matches */
    CHECK(wu_rx_search_ex("b", "abcb", 3, 0, 0, &ms, &me) == 1);
    CHECK(ms == 3);
    CHECK(wu_rx_search_ex("b", "abcb", 5, 0, 0, &ms, &me) == 0);
    /* empty matches advance without looping (sed's global-replace rule relies on it) */
    CHECK(wu_rx_search_ex("x*", "abc", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 0);
    CHECK(wu_rx_search_ex("x*", "abc", 1, 0, 1, &ms, &me) == 1);
    CHECK(ms == 1 && me == 1);
    /* malformed patterns are reported */
    CHECK(wu_rx_search_ex("a[", "x", 0, 0, 0, &ms, &me) == -1);

    /* grep -w: the match must start and end on word boundaries */
    CHECK(wu_rx_word_match_ex("cat", "the cat sat", 0, 0) == 1);
    CHECK(wu_rx_word_match_ex("cat", "concatenate", 0, 0) == 0);
    CHECK(wu_rx_word_match_ex("cat", "cats", 0, 0) == 0);
    CHECK(wu_rx_word_match_ex("cat", "cat", 0, 0) == 1);
    /* _ is a word constituent, so _id never forms a whole word inside my_id — GNU agrees */
    CHECK(wu_rx_word_match_ex("_id", "my_id=2", 0, 0) == 0);
    CHECK(wu_rx_word_match_ex("id", "id, x", 0, 0) == 1);          /* punctuation bounds count */
    CHECK(wu_rx_word_match_ex("o", "foo", 0, 0) == 0);
    CHECK(wu_rx_word_match_ex("cat", "CAT", 1, 0) == 1);
    CHECK(wu_rx_word_match_ex("cat", "a cat's paw", 0, 0) == 1);   /* ' bounds the word */
}

/* ---------------------------------------------- the -name glob subset --- */

static void test_fnmatch(void) {
    CHECK(wu_fnmatch("*.txt", "a.txt") == 1);
    CHECK(wu_fnmatch("*.txt", "a.txt.bak") == 0);
    CHECK(wu_fnmatch("f?o", "foo") == 1);
    CHECK(wu_fnmatch("f?o", "fo") == 0);
    CHECK(wu_fnmatch("f*", "f") == 1);            /* * matches the empty rest */
    CHECK(wu_fnmatch("*", "anything at all") == 1);
    CHECK(wu_fnmatch("a*b*c", "aXXbYYc") == 1);
    CHECK(wu_fnmatch("a*b*c", "aXXbYY") == 0);
    CHECK(wu_fnmatch("[a-c]x", "bx") == 1);
    CHECK(wu_fnmatch("[a-c]x", "dx") == 0);
    CHECK(wu_fnmatch("[!0-9]x", "ax") == 1);
    CHECK(wu_fnmatch("[!0-9]x", "5x") == 0);
    CHECK(wu_fnmatch("[]x]", "]") == 1);          /* a leading ] is a literal member */
    CHECK(wu_fnmatch("a\\.b", "a.b") == 1);
    CHECK(wu_fnmatch("a\\.b", "axb") == 0);
    CHECK(wu_fnmatch("exact", "exact") == 1);
    CHECK(wu_fnmatch("a[", "ax") == -1);            /* an unmatched [ that is reached is malformed */
    CHECK(wu_fnmatch("a[", "xx") == 0);             /* the mismatch hides it first, like fnmatch */
    CHECK(wu_fnmatch("a\\", "a\\") == 1);           /* a trailing backslash is literal, like fnmatch */
}

/* ------------------------------------------------- mode strings and path joins --- */

static void test_mode_and_join(void) {
    char m[11];
    wu_mode_str(1, 0, m);
    CHECK(strcmp(m, "drwxrwxrwx") == 0);
    wu_mode_str(0, 0, m);
    CHECK(strcmp(m, "-rw-rw-rw-") == 0);
    wu_mode_str(0, 1, m);
    CHECK(strcmp(m, "-r--r--r--") == 0);
    wu_mode_str(1, 1, m);
    CHECK(strcmp(m, "drwxrwxrwx") == 0); /* a readonly dir keeps its rwx triads */
#ifndef _WIN32
    char *j = wu_path_join("a", "b");
    CHECK(strcmp(j, "a/b") == 0);
    free(j);
    j = wu_path_join("a/", "b");
    CHECK(strcmp(j, "a/b") == 0);
    free(j);
    j = wu_path_join("", "b"); /* an empty PATH entry is the current directory */
    CHECK(strcmp(j, "b") == 0);
    free(j);
#endif
}

/* -------------------------------------------- the wave-3 pure helpers --- */

static void test_ranges(void) { /* cut's LIST grammar */
    WuRange *r = NULL;
    int n = wu_ranges_parse("3", &r);
    CHECK(n == 1 && r[0].lo == 3 && r[0].hi == 3);
    free(r);
    n = wu_ranges_parse("2-4,6", &r);
    CHECK(n == 2 && r[0].lo == 2 && r[0].hi == 4 && r[1].lo == 6 && r[1].hi == 6);
    free(r);
    n = wu_ranges_parse("5-,1", &r); /* GNU sorts: output order is ascending, not list order */
    CHECK(n == 2 && r[0].lo == 1 && r[0].hi == 1 && r[1].lo == 5 && r[1].hi > 1000000);
    free(r);
    n = wu_ranges_parse("-2", &r);
    CHECK(n == 1 && r[0].lo == 1 && r[0].hi == 2);
    free(r);
    n = wu_ranges_parse("1,1,1", &r); /* duplicates collapse into one range */
    CHECK(n == 1 && r[0].lo == 1 && r[0].hi == 1);
    free(r);
    n = wu_ranges_parse("1-3,2-5", &r); /* overlapping ranges merge */
    CHECK(n == 1 && r[0].lo == 1 && r[0].hi == 5);
    free(r);
    n = wu_ranges_parse("1-2,4", &r); /* adjacent ranges merge too (1-2 and 4 leave 3 open) */
    CHECK(n == 2);
    free(r);
    CHECK(wu_ranges_parse("0", &r) == -1);           /* fields are 1-based */
    CHECK(wu_ranges_parse("3-1", &r) == -1);         /* descending */
    CHECK(wu_ranges_parse("1,x", &r) == -1);         /* junk */
    CHECK(wu_ranges_parse("-x", &r) == -1);          /* open start needs a number */
    CHECK(wu_ranges_parse("", &r) == -1);            /* empty */
    CHECK(wu_ranges_parse("1,,2", &r) == -1);        /* an empty item */
}

static void test_tr_build(void) {
    unsigned char present[256], ordered[256];
    int n = 0;
    CHECK(wu_tr_build("abc", present, ordered, &n) == 0);
    CHECK(n == 3 && ordered[0] == 'a' && ordered[1] == 'b' && ordered[2] == 'c');
    CHECK(present['a'] && present['b'] && present['c'] && !present['d']);
    CHECK(wu_tr_build("a-cx", present, ordered, &n) == 0);
    CHECK(n == 4 && ordered[0] == 'a' && ordered[1] == 'b' && ordered[2] == 'c' && ordered[3] == 'x');
    CHECK(wu_tr_build("ba", present, ordered, &n) == 0);
    CHECK(n == 2 && ordered[0] == 'b' && ordered[1] == 'a'); /* order is first-occurrence */
    CHECK(wu_tr_build("a-a", present, ordered, &n) == 0);
    CHECK(n == 1 && ordered[0] == 'a');
    CHECK(wu_tr_build("-a", present, ordered, &n) == 0); /* a leading dash is a literal */
    CHECK(n == 2 && ordered[0] == '-' && ordered[1] == 'a');
    CHECK(wu_tr_build("a-", present, ordered, &n) == 0); /* so is a trailing one */
    CHECK(n == 2 && ordered[1] == '-');
    CHECK(wu_tr_build("\\n\\t", present, ordered, &n) == 0);
    CHECK(n == 2 && ordered[0] == '\n' && ordered[1] == '\t');
    CHECK(wu_tr_build("\\101\\102", present, ordered, &n) == 0); /* octal: A, B */
    CHECK(n == 2 && ordered[0] == 'A' && ordered[1] == 'B');
    CHECK(wu_tr_build("abc", present, ordered, &n) == 0);
    CHECK(n == 3); /* repeats do not grow the ordered set */
    CHECK(wu_tr_build("b-a", present, ordered, &n) == -1);   /* reversed range */
    CHECK(wu_tr_build("a\\q", present, ordered, &n) == -1);  /* unknown escape */
    CHECK(wu_tr_build("[:upper:]", present, ordered, &n) == -2); /* class form: rejected */
    CHECK(wu_tr_build("[x*3]", present, ordered, &n) == -2);     /* repeat form: rejected */
    CHECK(wu_tr_build("a[b", present, ordered, &n) == 0); /* an unclosed [ stays literal */
    CHECK(n == 3 && ordered[1] == '[' && ordered[2] == 'b');
}

static void test_uniq_skip(void) {
    /* GNU's rule: after skipping N fields the blanks that follow them stay — they belong
     * to the gap, not to the next field */
    const char *p = wu_uniq_skip("  hello world  x", 2, 0);
    CHECK(strcmp(p, "  x") == 0);
    p = wu_uniq_skip("abc def", 1, 1); /* -s chars skip after the field skip */
    CHECK(strcmp(p, "def") == 0);
    p = wu_uniq_skip("abc def", 1, 2);
    CHECK(strcmp(p, "ef") == 0);
    p = wu_uniq_skip("abc", 0, 0);
    CHECK(strcmp(p, "abc") == 0);
    p = wu_uniq_skip("abc", 0, 2);
    CHECK(strcmp(p, "c") == 0);
    p = wu_uniq_skip("   ", 1, 0); /* blanks only: nothing left after the field skip */
    CHECK(*p == 0);
    p = wu_uniq_skip("a b", 5, 0); /* more fields than exist: consumed to the end */
    CHECK(*p == 0);
    p = wu_uniq_skip("abc", 0, 99); /* more chars than exist */
    CHECK(*p == 0);
}

static void test_hnum(void) {
    double v = 0;
    CHECK(wu_parse_hnum("1024", &v) == 1 && v == 1024.0);
    CHECK(wu_parse_hnum("1K", &v) == 1 && v == 1024.0);
    CHECK(wu_parse_hnum("1k", &v) == 1 && v == 1024.0);
    CHECK(wu_parse_hnum("2M", &v) == 1 && v == 2097152.0);
    CHECK(wu_parse_hnum("1.5G", &v) == 1 && v == 1610612736.0);
    CHECK(wu_parse_hnum("-1K", &v) == 1 && v == -1024.0);
    CHECK(wu_parse_hnum("1T", &v) == 1 && v == 1099511627776.0);
    CHECK(wu_parse_hnum("", &v) == 0);
    CHECK(wu_parse_hnum("abc", &v) == 0);
    CHECK(wu_parse_hnum("1K2", &v) == 0);  /* trailing junk after the suffix */
    CHECK(wu_parse_hnum("1KB", &v) == 0);  /* two-letter suffixes are not in the subset */
    CHECK(wu_parse_hnum("K", &v) == 0);    /* a number is required */
}

/* ------------------------------------------------- wave-4 pure helpers --- */

static void test_path_normalize(void) {
    char out[4096];
    /* the POSIX flavour */
    CHECK(wu_path_normalize("a/b", "/home/x", 0, out, sizeof out) == 0 && !strcmp(out, "/home/x/a/b"));
    CHECK(wu_path_normalize("/a//b/./c", "/", 0, out, sizeof out) == 0 && !strcmp(out, "/a/b/c"));
    CHECK(wu_path_normalize("a/../b", "/home/x", 0, out, sizeof out) == 0 && !strcmp(out, "/home/x/b"));
    CHECK(wu_path_normalize("..", "/home/x", 0, out, sizeof out) == 0 && !strcmp(out, "/home"));
    CHECK(wu_path_normalize("../..", "/home/x", 0, out, sizeof out) == 0 && !strcmp(out, "/"));
    CHECK(wu_path_normalize("/a/../../b", "/", 0, out, sizeof out) == 0 && !strcmp(out, "/b"));
    CHECK(wu_path_normalize("a/../../..", "/home/x", 0, out, sizeof out) == 0 && !strcmp(out, "/")); /* clamped at the absolute root */
    CHECK(wu_path_normalize(".", "/home/x", 0, out, sizeof out) == 0 && !strcmp(out, "/home/x"));
    CHECK(wu_path_normalize("", "/home/x", 0, out, sizeof out) == 0 && !strcmp(out, "/home/x"));
    /* the Windows flavour: both separators fold to \, the drive is kept */
    CHECK(wu_path_normalize("C:\\a\\..\\b", "", 1, out, sizeof out) == 0 && !strcmp(out, "C:\\b"));
    CHECK(wu_path_normalize("a/b", "C:\\work", 1, out, sizeof out) == 0 && !strcmp(out, "C:\\work\\a\\b"));
    CHECK(wu_path_normalize("C:/x/y", "", 1, out, sizeof out) == 0 && !strcmp(out, "C:\\x\\y"));
    CHECK(wu_path_normalize("x", "C:\\", 1, out, sizeof out) == 0 && !strcmp(out, "C:\\x"));
    CHECK(wu_path_normalize("..", "C:\\work", 1, out, sizeof out) == 0 && !strcmp(out, "C:\\"));
    CHECK(wu_path_normalize("C:file", "", 1, out, sizeof out) == -2); /* drive-relative: rejected */
    CHECK(wu_path_normalize("\\\\srv\\share\\a", "", 1, out, sizeof out) == 0 && !strcmp(out, "\\\\srv\\share\\a"));
    CHECK(wu_path_normalize("sub", "\\\\srv\\share", 1, out, sizeof out) == 0 && !strcmp(out, "\\\\srv\\share\\sub"));
}

static void test_xargs_split(void) {
    char buf[] = "  a b\t\nc\r d ";
    char *items[8];
    int n = wu_xargs_split(buf, items, 8);
    CHECK(n == 4);
    CHECK(!strcmp(items[0], "a") && !strcmp(items[1], "b"));
    CHECK(!strcmp(items[2], "c") && !strcmp(items[3], "d"));
    char empty[] = "   \n\t ";
    CHECK(wu_xargs_split(empty, items, 8) == 0);
    char one[] = "solo";
    CHECK(wu_xargs_split(one, items, 8) == 1 && !strcmp(items[0], "solo"));
}

static void test_utf8_chars(void) {
    CHECK(wu_utf8_count_chars("hello", 5) == 5);
    CHECK(wu_utf8_count_chars("h\xc3\xa9llo", 6) == 5);        /* é is one char */
    CHECK(wu_utf8_count_chars("\xe4\xb8\xad", 3) == 1);          /* 中 */
    CHECK(wu_utf8_count_chars("\xf0\x9f\x98\x80", 4) == 1);      /* a 4-byte emoji */
    CHECK(wu_utf8_count_chars("a\xff" "b", 3) == 2);            /* GNU: the invalid byte counts zero */
    CHECK(wu_utf8_count_chars("\xff", 1) == 0);
    CHECK(wu_utf8_count_chars("a\xe4\xb8", 3) == 1);             /* a truncated sequence counts zero */
    CHECK(wu_utf8_count_chars("\x80\x80", 2) == 0);              /* stray continuations count zero */
    CHECK(wu_utf8_count_chars("\xc0\x80", 2) == 0);              /* a non-shortest lead is invalid */
    CHECK(wu_utf8_count_chars("ab\xe4\xb8\xad" "\xff" "cd", 8) == 5); /* a,b,中,c,d; the invalid byte counts zero */
}

/* wave 5 (round 31): GNU's leftmost-longest alternation and sort -t's key starts */
static void test_rx_longest(void) {
    long ms, me;
    /* the earliest start wins and, at that start, the LONGEST branch: GNU -Eo 'a|ab' on
     * "ab" prints "ab" (probed); the old branch-ordered engine gave "a" */
    CHECK(wu_rx_search_ex("a|ab", "ab", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 2);
    CHECK(wu_rx_search_ex("ab|abc", "abc", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 3);
    CHECK(wu_rx_search_ex("a|ab", "zabc", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 1 && me == 3); /* leftmost: z is skipped, then the longest branch wins */
    /* a greedy single branch still gives its own longest */
    CHECK(wu_rx_search_ex("a*", "aaa b", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 3);
    /* alternation inside a class never splits */
    CHECK(wu_rx_search_ex("[a|b]+x", "a|bx", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 4);
    /* BRE (no -E) never splits on | */
    CHECK(wu_rx_match("a|b", "a|b") == 1);
    CHECK(wu_rx_match("a|b", "a") == 0);
    /* the result feeds sed and grep equally (same engine) */
    CHECK(wu_rx_match_ex("cat|cats", "cats", 0, 1) == 1);
}

/* round 32: ( ) groups in the -E engine, pinned against GNU's own outputs */
static void test_rx_groups(void) {
    long ms, me;
    /* the basics (GNU -Eo probes) */
    CHECK(wu_rx_search_ex("(a|b)c", "zac", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 1 && me == 3);
    CHECK(wu_rx_search_ex("(ab)+", "xabababy", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 1 && me == 7); /* three repetitions, the longest way */
    CHECK(wu_rx_search_ex("(abc)*", "xxabcabcyy", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 0); /* leftmost: * matches empty at 0 */
    CHECK(wu_rx_search_ex("(abc)+", "xxabcabcyy", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 2 && me == 8);
    /* the group's own alternation takes the longest branch (GNU -Eo '(a|ab)x' on
     * "abx" prints "abx") */
    CHECK(wu_rx_search_ex("(a|ab)x", "abx", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 3);
    /* nested groups */
    CHECK(wu_rx_search_ex("((a)a)b", "zaab", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 1 && me == 4);
    /* {m,n} applies to a group; the longest full repetition wins */
    CHECK(wu_rx_search_ex("(ab){2,3}", "ababab", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 6);
    CHECK(wu_rx_search_ex("(ab){2}", "ababab", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 4);
    /* an empty group and an empty branch match empty (GNU allows both) */
    CHECK(wu_rx_search_ex("()", "x", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 0);
    CHECK(wu_rx_search_ex("(a|)", "a", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 1);
    /* a ? group participates in leftmost-longest */
    CHECK(wu_rx_search_ex("colou?r", "color", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 5);
    CHECK(wu_rx_search_ex("(colou?)r", "colour", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 6);
    /* the pipe inside ( is not a top-level split (GNU -Eo 'x(a|b)y' on "xay") */
    CHECK(wu_rx_search_ex("x(a|b)y", "xay", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 0 && me == 3);
    /* an unmatched ) is a literal (GNU's rule); an unmatched ( is an error */
    CHECK(wu_rx_match_ex("a)", "a)", 0, 1) == 1);
    CHECK(wu_rx_match_ex("a)", "aX", 0, 1) == 0);
    CHECK(wu_rx_match_ex("(ab", "ab", 0, 1) == -1);
    /* groups do not change BRE: ( stays a literal there */
    CHECK(wu_rx_match("(a|b)c", "(a|b)c") == 1);
    CHECK(wu_rx_match("(a|b)c", "ac") == 0);
    /* sed's engine is the same one: a group in an s command */
    CHECK(wu_rx_search_ex("(ab)+c", "zababc", 0, 0, 1, &ms, &me) == 1);
    CHECK(ms == 1 && me == 6);
}

static void test_sort_keys(void) {
    /* default (no -t): blank-separated fields, key runs to the end */
    CHECK(!strcmp(wu_sort_key_ex("a b c", 2, 0, 0), "b c"));
    CHECK(!strcmp(wu_sort_key_ex("  lead x", 2, 0, 0), "x"));
    CHECK(!strcmp(wu_sort_key_ex("one", 3, 0, 0), ""));     /* fewer fields: empty key */
    /* -k1 is the whole line either way (GNU's whole-line key optimisation, probed) */
    CHECK(!strcmp(wu_sort_key_ex(":za", 1, 1, ':'), ":za"));
    CHECK(!strcmp(wu_sort_key_ex("a b", 1, 0, 0), "a b"));
    /* -t C: single-separator split; the key starts after the FIRST separator of field 2 */
    CHECK(!strcmp(wu_sort_key_ex("a:b:c", 2, 1, ':'), "b:c"));
    CHECK(!strcmp(wu_sort_key_ex(":a:b", 2, 1, ':'), "a:b"));  /* a leading sep starts field 2 */
    CHECK(!strcmp(wu_sort_key_ex("a:b:c:d", 3, 1, ':'), "c:d"));
    CHECK(!strcmp(wu_sort_key_ex("no-sep", 2, 1, ':'), ""));  /* fewer fields: empty key */
    CHECK(!strcmp(wu_sort_key_ex("a:", 2, 1, ':'), ""));      /* a trailing sep is an empty field */
    /* adjacent seps: field 2 starts at the second colon and still runs to the end
     * (GNU sort --debug underlines ":z" for -k2 on "a::z" — probed) */
    CHECK(!strcmp(wu_sort_key_ex("a::z", 2, 1, ':'), ":z"));
    CHECK(!strcmp(wu_sort_key_ex("a::z", 3, 1, ':'), "z"));
}

int main(void) {
    test_applets();
    test_regex();
    test_rx_search();
    test_fnmatch();
    test_mode_and_join();
    test_ranges();
    test_tr_build();
    test_uniq_skip();
    test_hnum();
    test_path_normalize();
    test_xargs_split();
    test_utf8_chars();
    test_rx_longest();
    test_rx_groups();
    test_sort_keys();
    printf("wutils tests: %d checks, %d failures\n", total, fails);
    return fails ? 1 : 0;
}
