/* wu_tests.c — the host unit harness for wutils' pure halves (rounds 26-27). The end-to-end
 * battery (the applets against a real temp tree, plus wish's fallback through a real pipe)
 * lives in scripts/verify_replica_r26.sh (wave 1) and verify_replica_r27.sh (wave 2); this
 * file pins the logic those scripts cannot reach: the regex subset, the -name glob, the
 * applet dispatch, the mode strings and path joins. */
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
    CHECK(wu_applet_id("wc") == 27);
    CHECK(wu_applet_id("yes") == 28);
    CHECK(wu_applet_id("LS") == 13);      /* names match case-insensitively */
    CHECK(wu_applet_id("Tail") == 22);
    CHECK(wu_applet_id("SED") == 19);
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
    CHECK(wu_applet_id_of_arg0("D:\\bin\\TAIL.exe") == 22);
    CHECK(wu_applet_id_of_arg0("D:\\bin\\UNIQ.exe") == 26);
    CHECK(wu_applet_id_of_arg0("some-random-tool") == -1);
    CHECK(WU_APPLET_N == 29);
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

    /* grouping is not in the subset: ( and ) are honest bad patterns under -E,
     * literal characters without it */
    CHECK(wu_rx_match_ex("a(b)c", "a(b)c", 0, 0) == 1);
    CHECK(wu_rx_match_ex("(a|b)+", "abab", 0, 1) == -1);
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
#endif
}

int main(void) {
    test_applets();
    test_regex();
    test_rx_search();
    test_fnmatch();
    test_mode_and_join();
    printf("wutils tests: %d checks, %d failures\n", total, fails);
    return fails ? 1 : 0;
}
