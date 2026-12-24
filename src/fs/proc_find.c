/* src/fs/proc_find.c - a program of the PATH (freestanding C23; include/duop_sys.h). */
#include "duop_config.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

bool proc_find(char **envp, const char *name, char *out)
{
    const char *p = env_getenv(envp, "PATH");
    if (!p || !*p) p = "/usr/bin:/bin";
    while (*p) {
        char dir[PATH_MAX];
        size_t n = 0;
        for (; *p && *p != ':'; p++)
            if (n < sizeof dir - 1) dir[n++] = *p;
        if (*p) p++;
        dir[n] = 0;
        FileStat st;
        if (dir[0] != '/' || path_join(out, dir, name, PATH_MAX) < 0) continue;            /* never from the current folder */
        if (os_statat(AT_FDCWD, out, &st, 1) == 0 && (st.mode & S_IFMT) == S_IFREG && (st.mode & 0111)) return true;
    }
    return false;
}
