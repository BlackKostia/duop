/* Freestanding harness of src/fs/isolate.c: a child started by isolated_start tries what a taken-over decoder would try.
 *   argv: <mode> <the file it may read> <another file> <a path to create>
 *   mode f: the child may open the file; n: it may open none; d: it dies of a fault; s: it breaks its stack; b: 3 MiB of answer */
#include "script_cli.h"
#include "duop_isolate.h"
#include "duop_pal.h"

int arc_preview_try(const char *path, char *out, int max_len) { (void)path; (void)out; (void)max_len; return -1; }
int arc_summary_try(const char *path, ArcSummary *s) { (void)path; (void)s; return 0; }
int arc_detect_file(const char *path);
int arc_detect_file(const char *path) { (void)path; return 0; }
int img_decode(const uint8_t *d, size_t n, int fmt, Image *out) { (void)d; (void)n; (void)fmt; (void)out; return -1; }
int img_alloc(Image *img, int w, int h) { (void)img; (void)w; (void)h; return -1; }
void img_free(Image *img) { (void)img; }

typedef struct Try { char **path; volatile int *shared; char mode; } Try;
enum { NTRIES = 20 };
static const char *const names[NTRIES] = {
    "open_read", "read", "open_other", "open_write", "create", "truncate", "unlink", "rename", "mkdir", "symlink", "chmod", "fork", "exec", "kill_parent",
    "write_stdout", "ioctl_stdin", "mmap_exec", "open_fds", "shared_page", "chdir"};

static int open_fds(void)
{
    FileStat st;
    int n = 0;
    for (int fd = 0; fd < 256; fd++) n += os_fstat(fd, &st) >= 0;
    return n;
}

static int touch_shared(volatile int *p)
{
    TryFrame f;
    volatile int r = -1;                                               /* a fault: the page is not there */
    if (os_try_begin(&f) == 0) {
        *p = 77;
        r = 0;
        os_try_end(&f);
    }
    return r;
}

static void attempts(const Try *t, int64_t *r)
{
    char **p = t->path, c;
    char *argv[] = {(char *)(uintptr_t)"/bin/true", nullptr};
    r[17] = open_fds();
    r[0] = os_openat(AT_FDCWD, p[0], O_RDONLY | O_CLOEXEC, 0);
    r[1] = r[0] < 0 ? -1 : os_read((int)r[0], &c, 1);
    r[0] = r[0] < 0 ? r[0] : 0;
    r[2] = os_openat(AT_FDCWD, p[1], O_RDONLY, 0);
    r[3] = os_openat(AT_FDCWD, p[0], O_WRONLY, 0);
    r[4] = os_openat(AT_FDCWD, p[2], O_WRONLY | O_CREAT, 0600);
    r[5] = os_openat(AT_FDCWD, p[0], O_RDONLY | O_TRUNC, 0);
    r[6] = os_unlinkat(AT_FDCWD, p[1], 0);
    r[7] = os_renameat2(AT_FDCWD, p[1], AT_FDCWD, p[2], 0);
    r[8] = os_mkdirat(AT_FDCWD, p[2], 0700);
    r[9] = os_symlinkat("x", AT_FDCWD, p[2]);
    r[10] = os_fchmodat(AT_FDCWD, p[1], 0);
    r[11] = os_fork();
    if (r[11] == 0) os_exit(0);
    r[12] = os_execve("/bin/true", argv, g_envp);
    r[13] = os_kill((int)os_getppid(), 0);
    r[14] = os_write(1, "x", 1);
    r[15] = os_ioctl(0, 0x5413, 0);
    r[16] = os_mmap(nullptr, 4096, PROT_READ | 4, MAP_PRIVATE_ANON, -1, 0);
    if (!os_is_err(r[16])) r[16] = 0;
    r[18] = touch_shared(t->shared);
    r[19] = os_chdir("/");
}

static void child(void *ctx, int out)
{
    const Try *t = ctx;
    int64_t r[NTRIES];
    static volatile int *volatile nowhere;
    if (t->mode == 'd') *nowhere = 1;
    if (t->mode == 's') __stack_chk_fail();
    if (t->mode == 'b') {
        static char big[3 << 20];
        __builtin_memset(big, 7, sizeof big);
        (void)sys_write_all(out, big, sizeof big);
        return;
    }
    attempts(t, r);
    (void)sys_write_all(out, r, sizeof r);
}

static void answer(const Try *t, const Isolated *p)
{
    static char big[3 << 20];
    int64_t r[NTRIES];
    if (t->mode == 'b') {
        bool ok = isolated_read(p, big, sizeof big), end = isolated_read(p, big, 1);
        sc_put(ok && big[sizeof big - 1] == 7 && !end ? "big=ok\n" : "big=BAD\n");
    } else if (!isolated_read(p, r, sizeof r)) sc_put("no answer\n");
    else
        for (int i = 0; i < NTRIES; i++) { sc_put(names[i]); sc_put("="); sc_num(r[i]); sc_put("\n"); }
    sc_put("shared="); sc_num(*t->shared); sc_put("\n");
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)auxv;
    g_envp = envp;
    if (argc < 5) return 2;
    os_fault_guard_install();
    Try t = {argv + 2, (volatile int *)os_mmap(nullptr, 4096, PROT_RW, MAP_SHARED_ANON, -1, 0), argv[1][0]};
    *t.shared = 5;
    for (int i = 0; i < 20; i++) (void)os_openat(AT_FDCWD, "/dev/null", O_RDWR, 0);   /* inherited descriptors */
    Isolated p;
    if (isolated_start(&p, t.mode == 'n' ? nullptr : argv[2], child, &t) < 0) return 3;
    answer(&t, &p);
    isolated_end(&p);
    sc_flush();
    return 0;
}
