/* src/fs/arc_temp.c - the scratch file of a compressed archive that is opened for browsing (freestanding C23).
 *
 * The unpacked tar can be hundreds of MiB, so where it goes matters (a /tmp in RAM may not hold it). The file is anonymous - O_TMPFILE, so it never
 * has a name; where that is not supported a file is created and unlinked at once - and its folder is the first of these with room for the
 * estimated unpacked size (fstatfs before anything is created): $TMPDIR (an absolute folder), the folder of the archive (O_TMPFILE only: no
 * name is ever created next to the user's files, and a network or FAT folder without O_TMPFILE is passed over), the private /tmp/duop-<uid>-<pid>.
 * When none has the room, the one with the most free space is used: the estimate is a guess, and a worker that really runs out fails with
 * -ENOSPC_, which the UI reports. The descriptor is inherited by the forked worker (arc_open_task.c), the UI maps it afterwards. */
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define NAME_TRIES 16
enum { ENOSPC_ = 28 };                                                         /* not in the kernel-constant header */

/* a file with no name in the folder dfd: O_TMPFILE, or - where allow_named - a created one that is unlinked at once */
static intptr_t anonymous_in(int dfd, bool allow_named)
{
#ifdef ARC_TEMP_NO_TMPFILE
    intptr_t fd = -EOPNOTSUPP;                                                 /* the build of the test that proves the fallback */
#else
    intptr_t fd = os_openat(dfd, ".", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
#endif
    if (fd >= 0 || !allow_named || (fd != -EOPNOTSUPP && fd != -EISDIR && fd != -EINVAL)) return fd;
    static uint32_t seq;
    for (int i = 0; i < NAME_TRIES; i++) {
        char name[80];
        size_t n = str_copy(name, ".duop_arc_", sizeof name);
        n += u64_to_dec((uint64_t)os_getpid(), name + n);
        name[n++] = '_';
        n += u64_to_dec((uint64_t)__atomic_add_fetch(&seq, 1, __ATOMIC_SEQ_CST) + (uint64_t)os_clock_ms() * 4096u, name + n);
        name[n] = 0;
        fd = os_openat(dfd, name, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd == -EEXIST) continue;
        if (fd < 0) return fd;
        if (os_is_err(os_unlinkat(dfd, name, 0))) {                            /* a file that cannot be made nameless is not a scratch file */
            (void)os_close((int)fd);
            return -EIO;
        }
        return fd;
    }
    return -EEXIST;
}

/* the file in folder dir, which must have `need` bytes free: the descriptor, or -ENOSPC_ (too little room) / -errno; *have = the free space (UINT64_MAX when unknown) */
static intptr_t open_in(const char *dir, uint64_t need, bool allow_named, uint64_t *have)
{
    *have = 0;
    intptr_t dfd = os_openat(AT_FDCWD, dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (os_is_err(dfd)) return dfd;
    uint64_t a = 0;
    *have = sys_fs_avail((int)dfd, &a) == 0 ? a : UINT64_MAX;                  /* a file system that will not say: no pre-flight */
    intptr_t fd = *have < need ? -ENOSPC_ : anonymous_in((int)dfd, allow_named);
    (void)os_close((int)dfd);
    return fd;
}

static const char *env_tmpdir(void)
{
    for (char **e = g_envp; e && *e; e++)
        if (!__builtin_memcmp(*e, "TMPDIR=", 7)) return *e + 7;
    return nullptr;
}

typedef struct {
    const char *dir;
    bool allow_named;
} Cand;

intptr_t arc_temp_open(const char *archive, uint64_t need)
{
    char adir[PATH_MAX], priv[128];
    Cand c[3];
    int n = 0;
    const char *t = env_tmpdir();
    if (t && t[0] == '/') { c[n].dir = t; c[n].allow_named = true; n++; }
    path_dirname(archive, adir, sizeof adir);
    c[n].dir = adir; c[n].allow_named = false; n++;
    if (tmp_ensure_dir(priv, sizeof priv) == 0) { c[n].dir = priv; c[n].allow_named = true; n++; }
    const Cand *best = nullptr;
    uint64_t best_have = 0;
    intptr_t last = -ENOSPC_;
    for (int i = 0; i < n; i++) {
        uint64_t have;
        last = open_in(c[i].dir, need, c[i].allow_named, &have);
        if (last >= 0) return last;
        if (last == -ENOSPC_ && (!best || have > best_have)) {                  /* the roomiest so far, the first of equals */
            best = &c[i];
            best_have = have;
        }
    }
    uint64_t have;
    if (best) last = open_in(best->dir, 0, best->allow_named, &have);          /* nobody has the room: the roomiest takes it */
    return last;
}
