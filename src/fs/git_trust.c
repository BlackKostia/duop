/* src/fs/git_trust.c - may `git status` run in this repository? (freestanding C23; replaces git_trust.s)
 *
 * `git status` runs programs named by the repository's own configuration: filter drivers (filter.<name>.clean / .process),
 * anything an [include] pulls in, core.fsmonitor (overridden on the command line by the caller). A repository that arrives from
 * elsewhere (archive, shared disk, download) must not run code just because somebody browsed it, so git_repo_trusted() only
 * accepts a plain <repo>/.git directory whose local config is a readable regular file, free of NUL bytes, not larger than
 * 32 KiB and naming no filter / include section and no promisor remote (git starts the program of one to fetch what is missing).
 * The same holds for config.worktree. Everything unreadable or unexpected counts as untrusted; a missing config file is fine (it
 * cannot name a program).
 *
 * What was checked must be what git takes: git passes over a .git that is no repository and goes on to the folder itself and the
 * ones above it, and a file commondir sends it to another config. So .git must be complete, and without that file. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define GT_CFG_MAX 32768

/* bytes read (<= GT_CFG_MAX + 1, so that "too large" is detectable), or -errno */
static intptr_t gt_read_config(int fd, char *buf)
{
    size_t got = 0;
    while (got < GT_CFG_MAX + 1) {
        intptr_t n = sys_read_retry(fd, buf + got, GT_CFG_MAX + 1 - got);
        if (n < 0) return n;
        if (n == 0) break;
        got += (size_t)n;
    }
    return (intptr_t)got;
}

/* the text is NUL free and names nothing that starts a program */
static bool gt_config_clean(char *buf, size_t len)
{
    buf[len] = 0;
    if (str_len(buf) != len) return false;                        /* embedded NUL: git may parse more than we do */
    static const char *const bad[] = {"filter", "include", "partialclone", "promisor"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        if (str_contains_ci(buf, bad[i])) return false;
    return true;
}

/* opens <dir of cfg[0 .. base)><name>, a regular file or a folder, no link: a descriptor or -errno */
static intptr_t gt_open(char *cfg, size_t base, const char *name, uint32_t kind)
{
    FileStat st;
    (void)str_copy(cfg + base, name, PATH_MAX - base);
    intptr_t fd = os_openat(AT_FDCWD, cfg, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
    if (fd < 0) return fd;
    if (os_fstat((int)fd, &st) >= 0 && (st.mode & S_IFMT) == kind) return fd;
    (void)os_close((int)fd);
    return -EINVAL;
}

/* git takes the folder for a repository: HEAD names a branch or a commit, and objects and refs can be entered */
static bool gt_complete(char *cfg, size_t base)
{
    static const char *const dirs[] = {"/objects", "/objects/.", "/refs", "/refs/."};   /* the link check, then the right to enter */
    char head[41];
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) {
        intptr_t d = gt_open(cfg, base, dirs[i], S_IFDIR);
        if (d < 0) return false;
        (void)os_close((int)d);
    }
    intptr_t fd = gt_open(cfg, base, "/HEAD", S_IFREG);
    if (fd < 0) return false;
    intptr_t n = sys_read_retry((int)fd, head, sizeof head - 1);
    (void)os_close((int)fd);
    if (n < 0) return false;
    head[n] = 0;
    if (str_starts_with(head, "ref: refs/")) return true;
    for (intptr_t i = 0; i < n; i++)
        if (!((uint8_t)(head[i] - '0') <= 9 || (uint8_t)((head[i] | 32) - 'a') <= 5)) return false;
    return n == 40;
}

/* the config file is clean, or there is none */
static bool gt_config_ok(char *cfg, size_t base, const char *name)
{
    intptr_t fd = gt_open(cfg, base, name, S_IFREG);
    if (fd < 0) return fd == -ENOENT;                             /* no such config: nothing can name a program */
    char *buf = mem_alloc(GT_CFG_MAX + 2);
    intptr_t n = buf ? gt_read_config((int)fd, buf) : -ENOMEM;
    (void)os_close((int)fd);
    bool ok = n >= 0 && n <= GT_CFG_MAX && gt_config_clean(buf, (size_t)n);
    mem_free(buf);
    return ok;
}

int git_repo_trusted(const char *dotgit)                         /* dotgit = "<worktree>/.git"; 1 trusted, 0 refuse */
{
    char cfg[PATH_MAX];
    FileStat st;
    size_t base = str_len(dotgit);
    if (base >= PATH_MAX - 16) return 0;                          /* "/config.worktree" must fit without truncation */
    if (os_statat(AT_FDCWD, dotgit, &st, 0) < 0 || (st.mode & S_IFMT) != S_IFDIR) return 0;   /* no-follow: a symlinked .git is not trusted */
    (void)str_copy(cfg, dotgit, PATH_MAX);
    (void)str_copy(cfg + base, "/commondir", PATH_MAX - base);
    if (os_statat(AT_FDCWD, cfg, &st, 0) != -ENOENT) return 0;
    return gt_complete(cfg, base) && gt_config_ok(cfg, base, "/config") && gt_config_ok(cfg, base, "/config.worktree");
}
