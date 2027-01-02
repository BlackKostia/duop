/* src/fs/logout_kills.c - does this system end the processes of a user at the logout? (freestanding C23; include/duop_keep.h)
 *
 * systemd-logind does with KillUserProcesses=yes. It spares root, and what runs under the service manager of a user who may linger. The setting is read
 * from the files it lies in. What is built in differs from system to system: the file that comes with systemd names it in a comment. */
#include "duop_keep.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define ROOM 16384

static char g_text[ROOM];

/* the file, cut off at ROOM, with an end: false when it cannot be read */
static bool slurp(const char *path)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    size_t n = 0;
    for (intptr_t r; n < ROOM - 1 && (r = sys_read_retry((int)fd, g_text + n, ROOM - 1 - n)) > 0;) n += (size_t)r;
    g_text[n] = 0;
    (void)os_close((int)fd);
    return true;
}

/* the last KillUserProcesses of the file: 1, 0, or `was` when it has none; -1: nothing is known yet, then a comment counts too */
static int setting(const char *path, int was)
{
    static const char key[] = "KillUserProcesses";
    if (!slurp(path)) return was;
    for (const char *p = g_text; *p;) {
        while (*p == ' ' || *p == '\t' || (*p == '#' && was < 0)) p++;
        if (str_starts_with(p, key)) {
            const char *v = p + sizeof key - 1;
            while (*v == ' ' || *v == '\t') v++;
            if (*v == '=') {
                for (v++; *v == ' ' || *v == '\t'; v++) {}
                char c = (char)(*v | 0x20), d = *v ? (char)(v[1] | 0x20) : 0;
                was = c == 'y' || c == 't' || *v == '1' || (c == 'o' && d == 'n');
            }
        }
        while (*p && *p != '\n') p++;
        p += *p == '\n';
    }
    return was;
}

/* the files *.conf of a folder in the order of their names, of which there are few */
static int drop_ins(const char *dir, int was)
{
    static char buf[4096];
    static char path[PATH_MAX];
    char last[256] = "", next[256];
    for (;;) {
        intptr_t fd = os_openat(AT_FDCWD, dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
        if (fd < 0) return was;
        next[0] = 0;
        for (intptr_t n; (n = os_dir_read((int)fd, buf, sizeof buf)) > 0;) {
            size_t pos = 0;
            for (const char *name; (name = os_dir_next(buf, (size_t)n, &pos));) {
                size_t len = str_len(name);
                if (len < 6 || len >= sizeof next || str_cmp(name + len - 5, ".conf") || str_cmp(name, last) <= 0) continue;
                if (!next[0] || str_cmp(name, next) < 0) (void)str_copy(next, name, sizeof next);
            }
        }
        (void)os_close((int)fd);
        if (!next[0]) return was;
        (void)str_copy(last, next, sizeof last);
        if (path_join(path, dir, next, sizeof path) >= 0) was = setting(path, was);
    }
}

bool logout_kills(char **envp)
{
    static const char *const roots[] = {"/usr/lib/systemd/logind.conf", "/run/systemd/logind.conf", "/etc/systemd/logind.conf"};
    static char path[PATH_MAX];
    int kills = -1;
    if (!os_getuid()) return false;
    for (size_t i = 0; i < sizeof roots / sizeof *roots; i++) kills = setting(roots[i], kills);
    for (size_t i = 0; i < sizeof roots / sizeof *roots; i++) {
        size_t n = str_copy(path, roots[i], sizeof path);
        (void)str_copy(path + n, ".d", sizeof path - n);
        kills = drop_ins(path, kills);
    }
    if (kills <= 0) return false;
    const char *user = env_getenv(envp, "USER");
    if (!user || !user[0] || str_chr(user, '/') || path_join(path, "/var/lib/systemd/linger", user, sizeof path) < 0) return true;
    FileStat st;
    if (os_statat(AT_FDCWD, path, &st, 0) < 0) return true;
    return !slurp("/proc/self/cgroup") || !str_contains_ci(g_text, "/user@");  /* in the scope of a session it ends all the same */
}
