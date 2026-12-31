/* wu_applets.h — the wave-1 applet table, one source of truth for two consumers: wutils' own
 * dispatch (wu_main.c) and wish's exec fallback (wish_exec.c includes it through
 * "../wutils/wu_applets.h"). Static table + static helpers, so each translation unit gets its
 * own copy without a link-time dependency. */
#ifndef WU_APPLETS_H
#define WU_APPLETS_H

#include <ctype.h>

static const char *const WU_APPLETS[] = {
    "basename", "cat", "cp", "cut", "date", "df", "dirname", "du", "echo", "env",
    "false", "find", "grep", "head", "ln", "ls", "mkdir", "mv", "nl", "pwd",
    "rm", "rmdir", "sed", "seq", "sleep", "sort", "stat", "tail", "tee", "touch",
    "tr", "true", "uniq", "wc", "which", "yes",
    /* wave 4 (round 30), appended so the established ids stay stable */
    "readlink", "realpath", "tac", "xargs",
    /* wave 5 (round 32), appended so the established ids stay stable */
    "printf",
};
#define WU_APPLET_N ((int)(sizeof WU_APPLETS / sizeof WU_APPLETS[0]))

/* case-insensitive ASCII compare against the table; -1 when s is not an applet name */
static int wu_applet_id(const char *s) {
    if (!s || !*s) return -1;
    for (int i = 0; i < WU_APPLET_N; i++) {
        const char *a = WU_APPLETS[i], *b = s;
        while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
        if (!*a && !*b) return i;
    }
    return -1;
}

/* Strips the directory part and a trailing ".exe"/".com"/".cmd"/".bat", lower-cases what is
 * left (ASCII only, names are program names), then looks it up. Handles both separators so a
 * POSIX-side caller feeding argv[0] behaves the same. */
static void wu_applet_base(const char *arg0, char *out, size_t outn) {
    const char *b = arg0;
    for (const char *p = arg0; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    size_t n = strlen(b);
    static const char *const exts[] = { ".exe", ".com", ".cmd", ".bat" };
    for (int e = 0; e < 4; e++) {
        size_t el = strlen(exts[e]);
        if (n > el) {
            const char *tail = b + n - el;
            int hit = 1;
            for (size_t k = 0; k < el; k++)
                if (tolower((unsigned char)tail[k]) != exts[e][k]) { hit = 0; break; }
            if (hit) { n -= el; break; }
        }
    }
    if (n >= outn) n = outn - 1;
    for (size_t k = 0; k < n; k++) out[k] = (char)tolower((unsigned char)b[k]);
    out[n] = 0;
}

static int wu_applet_id_of_arg0(const char *arg0) {
    char base[64];
    wu_applet_base(arg0, base, sizeof base);
    return wu_applet_id(base);
}

#endif /* WU_APPLETS_H */
