/* wu_tests.c — the host unit harness for wutils' pure halves (round 26). The end-to-end
 * battery (the applets against a real temp tree, plus wish's fallback through a real pipe)
 * lives in scripts/verify_replica_r26.sh; this file pins the logic that the script cannot
 * reach: the regex subset, the applet dispatch, the mode strings and path joins. */
#include "wu.h"
#include "wu_applets.h"

static int total = 0, fails = 0;
#define CHECK(cond) do { \
    total++; \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); fails++; } \
} while (0)

/* ------------------------------------------------------------ the applet table --- */

static void test_applets(void) {
    CHECK(wu_applet_id("cat") == 0);
    CHECK(wu_applet_id("wc") == 12);
    CHECK(wu_applet_id("LS") == 5);       /* names match case-insensitively */
    CHECK(wu_applet_id("Tail") == 10);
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
    CHECK(wu_applet_id_of_arg0("D:\\bin\\TAIL.exe") == 10);
    CHECK(wu_applet_id_of_arg0("some-random-tool") == -1);
    CHECK(WU_APPLET_N == 13);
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
    test_mode_and_join();
    printf("wutils tests: %d checks, %d failures\n", total, fails);
    return fails ? 1 : 0;
}
