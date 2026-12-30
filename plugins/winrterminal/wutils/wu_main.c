/* wu_main.c — the multi-call dispatch. `wutils ls ...` runs the applet directly; a copy named
 * ls.exe (or ls) dispatches on its own basename, busybox-style, so scripts and users who want
 * real `ls`-style names can copy the exe. Anything else prints the honest usage. */
#include "wu.h"
#include "wu_applets.h"

static int run_applet(int id, int argc, char **argv) {
    switch (id) {
        case 0: return wu_cat(argc, argv);
        case 1: return wu_cp(argc, argv);
        case 2: return wu_echo(argc, argv);
        case 3: return wu_grep(argc, argv);
        case 4: return wu_head(argc, argv);
        case 5: return wu_ls(argc, argv);
        case 6: return wu_mkdir(argc, argv);
        case 7: return wu_mv(argc, argv);
        case 8: return wu_pwd(argc, argv);
        case 9: return wu_rm(argc, argv);
        case 10: return wu_tail(argc, argv);
        case 11: return wu_touch(argc, argv);
        case 12: return wu_wc(argc, argv);
    }
    return 2;
}

static int usage(void) {
    fputs(
        "wutils - the wave-1 file and text tools for the WinRust terminal (POSIX-flavoured,\n"
        "not GNU; one multi-call exe, busybox-style)\n"
        "\n"
        "usage:  wutils <applet> [args...]   run an applet\n"
        "        <applet-name>.exe [args...]  a copy under an applet name dispatches itself\n"
        "\n"
        "applets: cat cp echo grep head ls mkdir mv pwd rm tail touch wc\n"
        "\n"
        "notes:  grep speaks a regex subset (literal . * ^ $ [class] \\esc, -E adds | + ?\n"
        "        {m,n} but no ( ) grouping; -F is plain text). ls -l shows mode, size and\n"
        "        date but no owners. touch has no -t. wave 2 keeps filling in.\n",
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
