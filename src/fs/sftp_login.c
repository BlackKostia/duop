/* src/fs/sftp_login.c - a server that wants a password, the passphrase of a key or a yes to its host key (freestanding C23; duop_sftp.h).
 *
 * ssh asks on the terminal itself, Duop neither reads nor keeps the answer. The login opens the shared connection (ControlMaster) and ends; the
 * requests that follow go over its socket. This runs as `duop-vfs-sftp LOGIN <uri> <hello> <bye>` in front of the interface, which waits. */
#include "duop_config.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"

#define RUN_VAR "DUOP_SFTP_RUN="

/* the environment of the provider: with a folder for the socket when the system has none for this user (containers, su) */
char **sftp_env(char **envp)
{
    static char **with;
    static char var[PATH_MAX + sizeof RUN_VAR];
    const char *run = env_getenv(envp, "XDG_RUNTIME_DIR");
    FileStat st;
    if (run && os_statat(AT_FDCWD, run, &st, 1) == 0 && (st.mode & S_IFMT) == S_IFDIR) return envp;
    if (with) return with;
    char dir[PATH_MAX];
    if (tmp_ensure_dir(dir, PATH_MAX) != 0) return envp;
    size_t n = 0;
    while (envp[n]) n++;
    char **all = mem_alloc((n + 2) * sizeof *all);
    if (!all) return envp;
    (void)str_copy(var, RUN_VAR, sizeof var);
    (void)str_cat(var, dir, sizeof var);
    all[0] = var;                                                      /* first: an older one of the same name is not seen */
    for (size_t i = 0; i <= n; i++) all[i + 1] = envp[i];
    with = all;
    return with;
}

bool sftp_login(char **envp, const char *uri, const char *hello, const char *bye)
{
    const char *argv[] = {SFTP_PROGRAM, "LOGIN", uri, hello, bye, nullptr};
    return sys_exec_argv("/proc/self/exe", (char **)(uintptr_t)argv, sftp_env(envp)) == 0;
}

static void line(const char *text)
{
    (void)sys_write_all(STDERR_FD, text, str_len(text));
    (void)sys_write_all(STDERR_FD, "\n", 1);
}

[[gnu::noinline]] static int launch(const char *exe, const SftpArgs *a, char **envp, int null)
{
    int pid = (int)os_fork();
    if (pid) return pid;
    os_mark_child_forked();
    os_sig_reset_pipe();
    if (os_dup2(null, STDOUT_FD) >= 0) (void)os_execve(exe, (char *const *)(uintptr_t)a->a, envp);
    os_exit(127);
}

int sftp_login_main(const SftpUri *to, char **envp, const char *hello, const char *bye)
{
    static char exe[PATH_MAX];
    static SftpArgs args;
    signals_install();                                                 /* Ctrl+C is for ssh: we wait until it has left the terminal in order */
    intptr_t null = os_openat(AT_FDCWD, "/dev/null", O_RDWR | O_CLOEXEC, 0);
    if (null < 0 || !proc_find(envp, "ssh", exe)) return 1;
    sftp_args(&args, to, envp, true);
    line(hello);
    int status = 0, pid = launch(exe, &args, envp, (int)null);
    if (pid < 0) return 1;
    while (os_wait4(pid, &status, 0, nullptr) == -EINTR) {}
    if (g_sigterm || (status & 0x7f)) return 1;
    int code = status >> 8 & 0xff;
    if (code != 255 && code != 127) return 0;                          /* logged in: another code is that of the server's sftp program */
    line(bye);
    for (char c = 0; c != '\n' && !g_sigterm;)
        if (os_read(STDIN_FD, &c, 1) <= 0) break;
    return 1;
}
