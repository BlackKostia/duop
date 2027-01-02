/* Freestanding harness for src/fs/logout_kills.c (path in LK_SRC): argv[1] is the folder that stands for "/", argv[2] the uid. Prints 1 when what the
 * user leaves behind is ended at the logout, else 0. */
#include "script_cli.h"
#include "duop_keep.h"
#include "duop_pal.h"
#include "duop_string.h"

static const char *g_top;
static intptr_t g_uid;

static const char *below(const char *path)
{
    static char full[PATH_MAX];
    (void)str_copy(full, g_top, sizeof full);
    (void)str_cat(full, path, sizeof full);
    return full;
}

static intptr_t lk_open(int dir, const char *path, int flags, uint32_t mode) { return os_openat(dir, below(path), flags, mode); }
static intptr_t lk_stat(int dir, const char *path, FileStat *st, int follow) { return os_statat(dir, below(path), st, follow); }

#define os_openat lk_open
#define os_statat lk_stat
#define os_getuid() g_uid
#include LK_SRC

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)auxv;
    if (argc < 3) return 2;
    g_top = argv[1];
    g_uid = argv[2][0] == '0' ? 0 : 1000;
    sc_num(logout_kills(envp));
    sc_put("\n");
    sc_flush();
    return 0;
}
