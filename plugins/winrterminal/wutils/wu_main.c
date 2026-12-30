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
        case 3: return wu_date(argc, argv);
        case 4: return wu_df(argc, argv);
        case 5: return wu_dirname(argc, argv);
        case 6: return wu_du(argc, argv);
        case 7: return wu_echo(argc, argv);
        case 8: return wu_false(argc, argv);
        case 9: return wu_find(argc, argv);
        case 10: return wu_grep(argc, argv);
        case 11: return wu_head(argc, argv);
        case 12: return wu_ln(argc, argv);
        case 13: return wu_ls(argc, argv);
        case 14: return wu_mkdir(argc, argv);
        case 15: return wu_mv(argc, argv);
        case 16: return wu_pwd(argc, argv);
        case 17: return wu_rm(argc, argv);
        case 18: return wu_rmdir(argc, argv);
        case 19: return wu_sed(argc, argv);
        case 20: return wu_sleep(argc, argv);
        case 21: return wu_sort(argc, argv);
        case 22: return wu_tail(argc, argv);
        case 23: return wu_tee(argc, argv);
        case 24: return wu_touch(argc, argv);
        case 25: return wu_true(argc, argv);
        case 26: return wu_uniq(argc, argv);
        case 27: return wu_wc(argc, argv);
        case 28: return wu_yes(argc, argv);
    }
    return 2;
}

static int usage(void) {
    fputs(
        "wutils - the file and text tools for the WinRust terminal (POSIX-flavoured, not GNU;\n"
        "one multi-call exe, busybox-style; wave 2)\n"
        "\n"
        "usage:  wutils <applet> [args...]   run an applet\n"
        "        <applet-name>.exe [args...]  a copy under an applet name dispatches itself\n"
        "\n"
        "applets: basename cat cp date df dirname du echo false find grep head ln ls mkdir\n"
        "         mv pwd rm rmdir sed sleep sort tail tee touch true uniq wc yes\n"
        "\n"
        "notes:  grep speaks a regex subset (literal . * ^ $ [class] \\esc, -E adds | + ?\n"
        "        {m,n} but no ( ) grouping; -F is plain text; -w matches whole words).\n"
        "        sed speaks s/d/p/q with line, $, /re/ and N,M addresses — no ( ) groups,\n"
        "        no backreferences, no in-place -i. find ANDs -name -iname -type -maxdepth\n"
        "        -mtime with -print/-delete; no -o, no ( ). df/du report byte sizes, not\n"
        "        blocks. date's +FORMAT knows %Y %m %d %H %M %S %T %F %%. ln -s needs the\n"
        "        symlink privilege on stock Windows; hard links are the default.\n"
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
