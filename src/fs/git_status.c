/* src/fs/git_status.c - git branch and `git status --porcelain=v1 -z` integration of the file panes (freestanding C23; replaces
 * git_status.s + git_status_query.s, kept as tests/harness/git_status_reference.s and git_status_query_reference.s).
 *
 * git_refresh() runs `git status` once per directory change - only inside a trusted repository (git_trust.c), with
 * core.fsmonitor off, submodules ignored, no optional locks, stdin/stderr on /dev/null and a fixed environment - and keeps the
 * branch plus one status character per top-level name of the directory. A git that is not done within GIT_TIMEOUT_MS is killed
 * and its repository is left alone for the rest of the session: a dead mount or a huge repository freezes the UI once at most. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define GIT_MAX_ENTRIES 4096         /* names of one folder */
#define GIT_BUF_SIZE (1 << 20)
#define GIT_TIMEOUT_MS 2500
#define GIT_NAME_MAX 255
#define GIT_BRANCH_MAX 63
#define GIT_SLOW_MAX 8

typedef struct GitEntry { char name[GIT_NAME_MAX + 1]; uint8_t status, pad[3]; } GitEntry;
typedef struct GitCtx { char branch[GIT_BRANCH_MAX + 1]; int32_t count, pad; GitEntry *entries; } GitCtx;
_Static_assert(sizeof(GitEntry) == 260 && sizeof(GitCtx) == 80, "GENT_SIZE / GCTX_SIZE of the assembler");

int g_git_defer;               /* 1 until the first frame is drawn: start-up never waits for git */
static uint64_t g_git_slow[GIT_SLOW_MAX];     /* the repositories where git exceeded its deadline, by the hash of their path; 0: none */
static uint32_t g_git_slow_n;

static const char git_no_commits[] = "No commits yet on ";

void git_free_ctx(DirModel *dm)
{
    GitCtx *ctx = dm->git_ctx;
    if (!ctx) return;
    mem_free(ctx->entries);
    mem_free(ctx);
    dm->git_ctx = nullptr;
}

/* execs git from each PATH entry of the process environment, then from the usual places; returns only when all fail */
static void git_exec_from_path(char *const argv[], char *const envp[])
{
    char cand[PATH_MAX + 8];
    const char *p = env_getenv(g_envp, "PATH");
    while (p && *p) {
        size_t n = 0;
        bool too_long = false;
        for (; *p && *p != ':'; p++) {
            if (n < PATH_MAX - 8) cand[n++] = *p;
            else too_long = true;                        /* never exec a truncated directory name */
        }
        if (*p == ':') p++;
        if (!n || too_long) continue;
        mem_copy(cand + n, "/git", 5);
        (void)os_execve(cand, argv, envp);
    }
    (void)os_execve("/usr/bin/git", argv, envp);
    (void)os_execve("/usr/local/bin/git", argv, envp);
    (void)os_execve("/bin/git", argv, envp);
}

[[noreturn]] static void git_child(const char *top, const char *sub, const int pfd[2])
{
    (void)os_dup2(pfd[1], 1);
    (void)os_close(pfd[0]);
    (void)os_close(pfd[1]);
    intptr_t nul = os_openat(AT_FDCWD, "/dev/null", O_RDWR, 0);
    if (nul >= 0) {
        (void)os_dup2((int)nul, 2);
        (void)os_dup2((int)nul, 0);                      /* stdin: the helper must never read the user's keystrokes */
        (void)os_close((int)nul);
    }
    const char *argv[] = {"git", "--no-optional-locks", "-c", "core.fsmonitor=false", "-C", top, "--literal-pathspecs", "status",
                          "--porcelain=v1", "--ignore-submodules=all", "-z", "-b", "--", sub[0] ? sub : ".", nullptr};
    const char *envp[] = {"PATH=/usr/bin:/bin", "LC_ALL=C", "GIT_NO_LAZY_FETCH=1", "GIT_ALLOW_PROTOCOL=", nullptr};      /* nothing is ever fetched */
    os_sig_reset_pipe();
    os_mark_child_forked();
    git_exec_from_path((char *const *)argv, (char *const *)envp);
    os_exit(127);
}

/* of the path of a repository, never 0 */
static uint64_t git_slow_key(const char *top)
{
    uint64_t h = 0xCBF29CE484222325u;                    /* FNV-1a */
    while (*top) h = (h ^ (uint8_t)*top++) * 0x100000001B3u;
    return h ? h : 1;
}

static bool git_is_slow(const char *top)
{
    uint64_t key = git_slow_key(top);
    for (int i = 0; i < GIT_SLOW_MAX; i++)
        if (g_git_slow[i] == key) return true;
    return false;
}

/* reads the child's stdout until EOF, a full buffer or the deadline (then the child is killed and nothing is kept) */
static uint32_t git_read_all(const char *top, int fd, int pid, char *buf, uint32_t room)
{
    uint32_t got = 0;
    int64_t deadline = os_clock_ms() + GIT_TIMEOUT_MS;
    while (got < room) {
        int64_t left = deadline - os_clock_ms();
        intptr_t r = left > 0 ? os_poll_in(fd, (int)left) : 0;
        if (r == -EINTR) continue;
        if (r == 0) {                                    /* nothing readable before the deadline */
            g_git_slow[g_git_slow_n++ % GIT_SLOW_MAX] = git_slow_key(top);     /* too slow once: leave this repository alone */
            (void)os_kill(pid, SIGKILL);
            return 0;                                    /* drop partial output */
        }
        if (r < 0) break;
        r = os_read(fd, buf + got, room - got);
        if (r == -EINTR) continue;
        if (r <= 0) break;
        got += (uint32_t)r;
    }
    return got;
}

/* runs git status in top, where the checked .git is, for what lies in its folder sub: bytes of output (NUL-terminated in out_buf), or -1 */
int git_spawn_status(const char *top, const char *sub, char *out_buf, int buf_cap)
{
    int pfd[2];
    if (git_is_slow(top) || os_pipe2(pfd, O_CLOEXEC) < 0) return -1;
    intptr_t pid = os_fork();
    if (pid < 0) {
        (void)os_close(pfd[0]);
        (void)os_close(pfd[1]);
        return -1;
    }
    if (pid == 0) git_child(top, sub, pfd);
    (void)os_close(pfd[1]);
    uint32_t got = git_read_all(top, pfd[0], (int)pid, out_buf, (uint32_t)(buf_cap - 1));
    (void)os_close(pfd[0]);
    int status = 0;
    intptr_t w;
    while ((w = os_wait4((int)pid, &status, 0, nullptr)) == -EINTR) {}
    if (w < 0 || status) return -1;
    out_buf[got] = 0;
    return (int)got;
}

/* "## <branch>[...<upstream>...]" (or "## No commits yet on <branch>") at *p_cur -> ctx->branch (63 bytes at most, stops at ".."
 * or the end of the record); *p_cur moves past the record. Anything else leaves both untouched. */
void git_parse_branch(char *branch, const char **p_cur, const char *end)
{
    const char *p = *p_cur;
    if (p >= end || p[0] != '#' || p[1] != '#' || p[2] != ' ') return;
    p += 3;
    size_t k = 0;
    while (git_no_commits[k] && p[k] == git_no_commits[k]) k++;
    if (!git_no_commits[k]) p += k;
    size_t n = 0;
    for (; p < end; p++) {
        char c = *p;
        if (!c || c == '\n' || (c == '.' && p[1] == '.')) {
            while (p < end && *p) p++;                   /* skip the rest of the record */
            if (p < end) p++;
            break;
        }
        if (n < GIT_BRANCH_MAX) branch[n++] = c;
    }
    branch[n] = 0;
    *p_cur = p;
}

/* the status character shown for an "XY path" record: untracked '?', else the work-tree column Y, else the index column X */
static uint8_t git_status_char(uint8_t x, uint8_t y)
{
    return x == '?' || y == ' ' || !y ? x : y;
}

/* past the NUL that ends the string at p (or end) */
static const char *git_skip_str(const char *p, const char *end, bool *found)
{
    while (p < end && *p) p++;
    *found = p < end;
    return *found ? p + 1 : p;
}

/* git names everything from the top of the repository: what is left of path in the folder sub of it, NULL when it lies elsewhere. An empty rest: git
 * named the folder itself, or one above it, because nothing in it is tracked */
static const char *git_below(const char *path, const char *sub)
{
    size_t i = 0;
    while (sub[i] && sub[i] == path[i]) i++;
    if (!sub[i]) return !i || !path[i] ? path + i : path[i] == '/' ? path + i + 1 : nullptr;
    return i && !path[i] && path[i - 1] == '/' ? path + i : nullptr;
}

/* whether the n bytes at name have an entry; git sorts its records, so mostly the last one */
static bool git_has_entry(const GitCtx *ctx, const char *name, size_t n)
{
    for (int i = ctx->count - 1; i >= 0; i--)
        if (!os_mem_cmp_fast(ctx->entries[i].name, name, n) && !ctx->entries[i].name[n]) return true;
    return false;
}

/* porcelain v1 -z output -> branch + one entry per name the folder sub shows (the path up to its first '/'), with the status of its first record */
static void git_parse_output(GitCtx *ctx, const char *buf, int len, const char *sub)
{
    const char *cur = buf, *end = buf + len;
    git_parse_branch(ctx->branch, &cur, end);
    while (cur + 4 < end) {
        uint8_t st = git_status_char((uint8_t)cur[0], (uint8_t)cur[1]);
        const char *path = cur + 3;
        bool found;
        cur = git_skip_str(path, end, &found);
        if (found && (path[-3] == 'R' || path[-3] == 'C')) cur = git_skip_str(cur, end, &found);   /* the original name of a rename / copy */
        path = git_below(path, sub);
        if (!path || ctx->count >= GIT_MAX_ENTRIES) continue;
        size_t n = 0;
        while (n < GIT_NAME_MAX && path[n] && path[n] != '/') n++;
        if (git_has_entry(ctx, path, n)) continue;
        GitEntry *e = &ctx->entries[ctx->count++];
        mem_copy(e->name, path, n);
        e->name[n] = 0;
        e->status = st;
    }
}

/* the folder itself, whatever links path goes through: git looks for its repository above that one */
static bool git_real_dir(const char *path, char out[PATH_MAX + 1])
{
    char link[40] = "/proc/self/fd/";
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    link[14 + u64_to_dec((uint64_t)fd, link + 14)] = 0;
    intptr_t n = os_readlinkat(AT_FDCWD, link, out, PATH_MAX);
    (void)os_close((int)fd);
    if (n <= 0 || n >= PATH_MAX || out[0] != '/') return false;      /* or cut */
    out[n] = 0;
    return true;
}

/* 1 (cur: the top, *sub: what of dir lies below it) when dir or one of its ancestors has a .git that git_repo_trusted() accepts. The probe
 * "<dir>/.git" is built in place; a probe that would not fit PATH_MAX is skipped instead of being truncated into a different path. */
static int git_has_repo(const char *dir, char cur[PATH_MAX + 8], const char **sub)
{
    FileStat st;
    (void)str_copy(cur, dir, PATH_MAX);
    for (;;) {
        size_t len = str_len(cur);
        size_t base = len == 1 && cur[0] == '/' ? 0 : len;           /* "/" + "/.git" would be "//.git" */
        if (base + 5 < PATH_MAX) {
            mem_copy(cur + base, "/.git", 6);
            if (os_statat(AT_FDCWD, cur, &st, 0) == 0) {
                *sub = dir[base] == '/' ? dir + base + 1 : dir + base;   /* dir below the top of the repository */
                int ok = git_repo_trusted(cur);
                cur[base ? base : 1] = 0;
                return ok;
            }
            cur[base] = 0;
            if (!base) { cur[0] = '/'; cur[1] = 0; }
        }
        if (len <= 1) return 0;
        size_t i = len - 1;
        while (i && cur[i] != '/') i--;
        if (!i) return 0;                                            /* "/name": the root itself is not probed (as before) */
        cur[i] = 0;
    }
}

int git_refresh(DirModel *dm)
{
    if (g_git_defer || dm->virtual_mode) return 0;
    GitCtx *ctx = dm->git_ctx;
    static char dir[PATH_MAX + 1], top[PATH_MAX + 8];
    const char *sub;
    if (!git_real_dir(dm->path, dir) || !git_has_repo(dir, top, &sub)) {
        if (ctx) { ctx->branch[0] = 0; ctx->count = 0; }
        return 0;
    }
    if (!ctx) {
        ctx = mem_alloc(sizeof *ctx);
        if (!ctx) return 0;
        mem_zero(ctx, sizeof *ctx);
        ctx->entries = mem_alloc(GIT_MAX_ENTRIES * sizeof(GitEntry));
        if (!ctx->entries) { mem_free(ctx); return 0; }
        dm->git_ctx = ctx;
    }
    ctx->branch[0] = 0;
    ctx->count = 0;
    char *buf = mem_alloc(GIT_BUF_SIZE);
    if (!buf) return 0;
    int n = git_spawn_status(top, sub, buf, GIT_BUF_SIZE);
    if (n > 0) git_parse_output(ctx, buf, n, sub);
    mem_free(buf);
    return 0;
}

/* status character of name in dm's repository listing, or 0 */
int git_lookup(DirModel *dm, const char *name)
{
    if (!dm || !name || dm->virtual_mode) return 0;
    const GitCtx *ctx = dm->git_ctx;
    if (!ctx) return 0;
    for (int i = 0; i < ctx->count; i++)
        if (!ctx->entries[i].name[0] || !str_cmp(ctx->entries[i].name, name)) return ctx->entries[i].status;
    return 0;
}

const char *git_branch(DirModel *dm)
{
    if (!dm || dm->virtual_mode) return "";
    const GitCtx *ctx = dm->git_ctx;
    return ctx && ctx->branch[0] ? ctx->branch : "";
}
