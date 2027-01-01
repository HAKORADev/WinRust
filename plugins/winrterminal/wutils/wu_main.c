/* wu_main.c — the multi-call dispatch. `wutils ls ...` runs the applet directly; a copy named
 * ls.exe (or ls) dispatches on its own basename, busybox-style, so scripts and users who want
 * real `ls`-style names can copy the exe. Anything else prints the honest usage. */
#include "wu.h"
#include "wu_applets.h"

static int run_applet(int id, int argc, char **argv) {
    switch (id) {
        case 0: return wu_basename(argc, argv);
        case 1: return wu_cat(argc, argv);
        case 2: return wu_cp(argc, argv);
        case 3: return wu_cut(argc, argv);
        case 4: return wu_date(argc, argv);
        case 5: return wu_df(argc, argv);
        case 6: return wu_dirname(argc, argv);
        case 7: return wu_du(argc, argv);
        case 8: return wu_echo(argc, argv);
        case 9: return wu_env(argc, argv);
        case 10: return wu_false(argc, argv);
        case 11: return wu_find(argc, argv);
        case 12: return wu_grep(argc, argv);
        case 13: return wu_head(argc, argv);
        case 14: return wu_ln(argc, argv);
        case 15: return wu_ls(argc, argv);
        case 16: return wu_mkdir(argc, argv);
        case 17: return wu_mv(argc, argv);
        case 18: return wu_nl(argc, argv);
        case 19: return wu_pwd(argc, argv);
        case 20: return wu_rm(argc, argv);
        case 21: return wu_rmdir(argc, argv);
        case 22: return wu_sed(argc, argv);
        case 23: return wu_seq(argc, argv);
        case 24: return wu_sleep(argc, argv);
        case 25: return wu_sort(argc, argv);
        case 26: return wu_stat(argc, argv);
        case 27: return wu_tail(argc, argv);
        case 28: return wu_tee(argc, argv);
        case 29: return wu_touch(argc, argv);
        case 30: return wu_tr(argc, argv);
        case 31: return wu_true(argc, argv);
        case 32: return wu_uniq(argc, argv);
        case 33: return wu_wc(argc, argv);
        case 34: return wu_which(argc, argv);
        case 35: return wu_yes(argc, argv);
        case 36: return wu_readlink(argc, argv);
        case 37: return wu_realpath(argc, argv);
        case 38: return wu_tac(argc, argv);
        case 39: return wu_xargs(argc, argv);
        case 40: return wu_printf(argc, argv);
    }
    return 2;
}

static int usage(void) {
    fputs(
        "wutils - the file and text tools for the WinRust terminal (POSIX-flavoured, not GNU;\n"
        "one multi-call exe, busybox-style; wave 5)\n"
        "\n"
        "usage:  wutils <applet> [args...]   run an applet\n"
        "        <applet-name>.exe [args...]  a copy under an applet name dispatches itself\n"
        "\n"
        "applets: basename cat cp cut date df dirname du echo env false find grep head ln\n"
        "         ls mkdir mv nl printf pwd readlink realpath rm rmdir sed seq sleep sort\n"
        "         stat tac tail tee touch tr true uniq wc which xargs yes\n"
        "\n"
        "notes:  grep speaks a regex subset (literal . * ^ $ [class] \\esc; -E adds |\n"
        "        + ? {m,n} and ( ) groups with nesting and {m,n} on a group — no\n"
        "        backreferences; an unmatched ) stays literal like GNU; -F is plain\n"
        "        text; -w matches whole words; -o prints each match on its own line —\n"
        "        with -E the matching is leftmost-longest like GNU, so -o 'a|ab' on\n"
        "        \"ab\" prints \"ab\").\n"
        "        sed speaks s/d/p/q with line, $, /re/ and N,M addresses, ! negates an\n"
        "        address; -E/-r switch the regexes to the same group engine; the\n"
        "        replacement speaks & , \\0 (the whole match) and the r34 \\1..\\9 capture\n"
        "        refs (BRE \\(..\\) and -E (..) groups alike; an unset group expands\n"
        "        empty; a \\N past the group count is GNU's invalid-reference error) —\n"
        "        pattern-side \\N backrefs stay out of the engine. -i[SUFFIX] rewrites operands\n"
        "        in place (temp file + rename in the same directory; -i.bak keeps a\n"
        "        backup; line numbers restart per file; an unreadable operand is exit 2,\n"
        "        no operands at all is exit 4). find is GNU's expression tree since r33\n"
        "        (! -a -o and parentheses with GNU precedence, -maxdepth anywhere,\n"
        "        -print/-delete fire in order and gate what follows; -delete walks\n"
        "        depth-first). df/du report byte sizes, not blocks. date's +FORMAT knows %Y %m\n"
        "        %d %H %M %S %T %F %%. sort speaks -r -n -u -f -h -k N -t C (fields split\n"
        "        on one separator, keys run to the end of the line like GNU's) and\n"
        "        permutes flags and operands like GNU. uniq -c -d -u -i -f N -s N -w N.\n"
        "        seq speaks -w and -s (no -f formats). cut's -b/-c are\n"
        "        byte-based; -d C -f LIST -s. tr speaks literals, a-z ranges and \\escapes\n"
        "        with -d -s -c; no [:class:], no [c*n]. stat's -c knows %n %s %F %a %y %Y\n"
        "        (%a approximates from the readonly flag). nl speaks -b a|t|n -w -s -v -i\n"
        "        -n ln|rn|rz. env prints or runs a command with -i -u NAME NAME=VALUE.\n"
        "        which searches PATH, -a lists every match. ln -s falls back to a\n"
        "        directory junction on stock Windows when the symlink privilege is\n"
        "        missing (the target must be an existing directory then); hard links are\n"
        "        the default. wc -m counts UTF-8 code points (invalid or truncated\n"
        "        sequences count zero, as GNU does in a UTF-8 locale); head/tail speak\n"
        "        -q/-v and permute like GNU.\n"
        "        xargs builds command lines from stdin items (-0 -d C -n N -I STR -r -t;\n"
        "        the default splits on whitespace, no quotes; child exits 1-125 -> 123).\n"
        "        printf is the /usr/bin/printf shape: the format repeats over the\n"
        "        arguments, missing ones are empty/0, escapes speak \\n \\t \\0NNN \\xHH\n"
        "        (and \\c stops), %b re-escapes its argument, %q shell-quotes, the\n"
        "        numeric and %f/%e/%g conversions take flags/width/precision and *.\n"
        "        realpath canonicalizes (-e all components exist, -m none; POSIX follows\n"
        "        symlinks, Windows does not). readlink prints a link's target (Windows\n"
        "        decodes symlinks and junctions; -f canonicalizes, -n no newline).\n"
        "        tac reverses records (-s SEP fixed-string, -b, -r rejected).\n"
        "        wish prefers a real tool on PATH, so Windows' own find.exe/sort.exe may\n"
        "        answer instead — `wutils find ...` reaches these applets directly.\n",
        stderr);
    return 2;
}

int main(int argc, char **argv) {
    if (argc >= 2) {
        int id = wu_applet_id(argv[1]);
        if (id >= 0) return run_applet(id, argc - 1, argv + 1);
    }
    int id = wu_applet_id_of_arg0(argc > 0 ? argv[0] : "wutils");
    if (id >= 0) return run_applet(id, argc, argv);
    return usage();
}
