/* src/app/cli_ssh_proc.c - running the system's ssh for `duop ssh` (freestanding C23; include/duop_ssh.h). */
#include "duop_oop.h"
#include "duop_config.h"
#include "duop_pal.h"
#include "duop_ssh.h"
#include "duop_string.h"
#include "duop_sys.h"

enum { CMD_CAP = 24576, ARG_MAX_FIXED = 16 };

static char g_ssh_exe[PATH_MAX];
static char g_cmd[CMD_CAP];
static size_t g_cmd_n;
static bool g_cmd_full;

bool ssh_find(void)
{
    const char *p = env_getenv(g_envp, "PATH");
    if (!p || !*p) p = "/usr/bin:/bin";
    while (*p) {
        char dir[PATH_MAX];
        size_t n = 0;
        for (; *p && *p != ':'; p++)
            if (n < sizeof dir - 1) dir[n++] = *p;
        if (*p) p++;
        dir[n] = 0;
        FileStat st;
        if (dir[0] != '/' || path_join(g_ssh_exe, dir, "ssh", PATH_MAX) < 0) continue;    /* never from the current folder */
        if (os_statat(AT_FDCWD, g_ssh_exe, &st, 1) == 0 && (st.mode & S_IFMT) == S_IFREG && (st.mode & 0111)) return true;
    }
    return false;
}

static void cmd_put(const char *s)
{
    size_t n = str_len(s);
    if (n >= CMD_CAP - g_cmd_n) {
        g_cmd_full = true;
        return;
    }
    mem_copy(g_cmd + g_cmd_n, s, n + 1);
    g_cmd_n += n;
}

void ssh_cmd(const char *script)
{
    g_cmd_n = 0;
    g_cmd_full = false;
    cmd_put("exec sh -c '");
    cmd_put(script);
    cmd_put("' duop");
}

void ssh_cmd_arg(const char *arg)
{
    cmd_put(" '");
    for (const char *p = arg ? arg : ""; *p; p++) {
        const char one[2] = {*p, 0};
        cmd_put(*p == '\'' ? "'\\''" : one);
    }
    cmd_put("'");
}

void ssh_control_open(Ssh *s)
{
    char dir[PATH_MAX], num[24];
    s->control[0] = 0;
    if (tmp_ensure_dir(dir, PATH_MAX) != 0) return;
    for (const char *p = dir; *p; p++)
        if (*p == '%' || *p == '"' || *p == '\\' || (uint8_t)*p <= ' ') return;      /* means something to ssh */
    num[u64_to_dec((uint64_t)os_getpid(), num)] = 0;
    /* ssh adds 17 characters while it creates the socket, and the kernel takes 107 */
    if (str_len(dir) + str_len(num) + 6 > sizeof s->control) return;
    (void)str_copy(s->control, dir, sizeof s->control);
    (void)str_cat(s->control, "/ssh-", sizeof s->control);
    (void)str_cat(s->control, num, sizeof s->control);
}

/* ssh's argument vector into a: ours first, because ssh takes the first value of an option */
static void build_argv(const Ssh *s, const char **a, char *control_opt, size_t cap, const char *mode, const char *cmd)
{
    uint32_t n = 0;
    a[n++] = "ssh";
    if (s->control[0]) {
        (void)str_copy(control_opt, "ControlPath=", cap);
        (void)str_cat(control_opt, s->control, cap);
        a[n++] = "-o";
        a[n++] = control_opt;
        a[n++] = "-o";
        a[n++] = "ControlMaster=auto";
        a[n++] = "-o";
        a[n++] = "ControlPersist=60";                          /* ends by itself should Duop die */
    }
    if (cmd) {
        a[n++] = mode;
    } else {
        a[n++] = "-O";
        a[n++] = "exit";
    }
    for (uint32_t i = 0; i < s->nopt; i++) a[n++] = s->opt[i];
    a[n++] = "--";
    a[n++] = s->host;
    if (cmd) a[n++] = cmd;
    a[n] = nullptr;
}

/* pid of ssh with these files as its standard ones (-1: ours), or -errno */
[[gnu::noinline]] static int launch(const char **argv, int in_fd, int out_fd, int err_fd)
{
    int pid = (int)os_fork();
    if (pid) return pid;
    os_mark_child_forked();
    os_sig_reset_pipe();
    bool ok = (in_fd < 0 || os_dup2(in_fd, STDIN_FD) >= 0) && (out_fd < 0 || os_dup2(out_fd, STDOUT_FD) >= 0);
    if (err_fd >= 0) (void)os_dup2(err_fd, STDERR_FD);
    if (ok) (void)os_execve(g_ssh_exe, (char *const *)argv, g_envp);
    os_exit(127);
}

/* what the child prints, until it closes its output; true when the user interrupted */
static bool drain(int fd, char *out, size_t cap)
{
    char skip[512];
    size_t n = 0;
    for (;;) {
        bool room = n + 1 < cap;
        intptr_t r = room ? os_read(fd, out + n, cap - 1 - n) : os_read(fd, skip, sizeof skip);
        if (r == -EINTR && !g_sigterm) continue;
        if (r <= 0) break;
        if (room) n += (size_t)r;
    }
    out[n] = 0;
    return g_sigterm != 0;
}

static int finish(int pid, bool stop)
{
    int status = 0;
    for (;;) {
        if (stop || g_sigterm) (void)os_kill(pid, SIGTERM);
        intptr_t w = os_wait4(pid, &status, 0, nullptr);
        if (w == -EINTR) continue;
        if (w < 0) return (int)w;
        break;
    }
    if (stop || g_sigterm) return -ECANCELED;
    return status & 0x7f ? SSH_LOST : status >> 8 & 0xff;
}

static int spawn(const Ssh *s, const char *mode, const char *cmd, int in_fd, char *out, size_t cap)
{
    char control[SSH_CONTROL_CAP + 16];
    const char **argv = mem_alloc((s->nopt + ARG_MAX_FIXED) * sizeof(char *));
    if (!argv) return -ENOMEM;
    build_argv(s, argv, control, sizeof control, mode, cmd);
    int p[2] = {-1, -1}, rc = 0;
    if (out) rc = os_pipe_cloexec(p);
    bool quiet = !cmd, no_in = quiet || (in_fd < 0 && out);     /* what the user types ahead is for Duop, not for the first steps */
    int null_fd = !no_in ? -1 : (int)os_openat(AT_FDCWD, "/dev/null", O_RDWR | O_CLOEXEC, 0);
    if (rc == 0) {
        int pid = launch(argv, no_in ? null_fd : in_fd, quiet ? null_fd : p[1], quiet ? null_fd : -1);
        if (p[1] >= 0) (void)os_close(p[1]);
        bool stop = pid > 0 && out && drain(p[0], out, cap);
        rc = pid < 0 ? pid : finish(pid, stop);
        if (p[0] >= 0) (void)os_close(p[0]);
    }
    if (null_fd >= 0) (void)os_close(null_fd);
    mem_free(argv);
    return rc;
}

int ssh_run(const Ssh *s, int in_fd, char *out, size_t cap, bool tty)
{
    if (out) out[0] = 0;
    if (g_cmd_full) return -ENAMETOOLONG;
    return spawn(s, tty ? "-t" : "-T", g_cmd, in_fd, out, cap);
}

void ssh_control_close(const Ssh *s)
{
    int32_t stopped = g_sigterm;
    g_sigterm = 0;                                             /* after Ctrl+C as well */
    if (s->control[0]) {
        (void)spawn(s, nullptr, nullptr, -1, nullptr, 0);
        (void)os_unlinkat(AT_FDCWD, s->control, 0);            /* left when the connection was killed */
        char dir[SSH_CONTROL_CAP];
        (void)str_copy(dir, s->control, sizeof dir);
        size_t n = str_len(dir);
        while (n && dir[n] != '/') n--;
        dir[n] = 0;
        (void)os_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR);        /* our own, empty now */
    }
    g_sigterm = stopped;
}
