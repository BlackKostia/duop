/* include/duop_ssh.h - `duop ssh [user@]host [path]`: Duop copies itself to a server and starts there (src/app/cli_ssh*.c). Freestanding C23.
 *
 * Everything goes through the ssh program of the system: its settings, keys, agent and questions stay its own, Duop never sees a password.
 * One connection serves all steps (ControlMaster). Files on the server: <dir>/duop/<version>/{duop,lang/,layouts/}, dir = ~/.cache. */
#pragma once
#include "duop_abi.h"

enum { SSH_EX_USAGE = 64, SSH_EX_FAIL = 2, SSH_EX_INT = 130, SSH_LOST = 255, SSH_CONTROL_CAP = 88 };

typedef struct Ssh {
    const char *host, *path;           /* path: nullptr = the home folder */
    const char *dir;                   /* --dir, or "" */
    const char *binary;                /* --binary, or nullptr */
    bool clean, yes, help;
    const char **opt;                  /* options for ssh, as given */
    uint32_t nopt;
    const char *bad;                   /* the first argument that makes no sense */
    char control[SSH_CONTROL_CAP];     /* socket of the shared connection; "" = every step connects on its own */
} Ssh;

typedef struct SshFile {
    const char *path;
    uint64_t size;
    uint32_t machine;                  /* e_machine of a 64-bit little-endian ELF file, else 0 */
    char sum[65];
} SshFile;

/* cli_ssh_proc.c: a remote command is `exec sh -c '<script>' duop 'arg'...`, the same for sh, csh and fish as login shell. The script has
 * no ', !, \ or newline. ssh_cmd starts one, ssh_cmd_arg adds an argument (nullptr = ""), ssh_run runs it: the exit status, SSH_LOST
 * without a connection, or -errno (-ENAMETOOLONG: arguments too long, -ECANCELED: interrupted). in_fd < 0: nothing to read,
 * or the standard input when out is nullptr; out: what the command prints (cut at cap - 1), nullptr: the standard output; tty: a terminal on the server */
bool ssh_find(void);                                       /* an ssh program is on PATH */
void ssh_cmd(const char *script);
void ssh_cmd_arg(const char *arg);
int ssh_run(const Ssh *s, int in_fd, char *out, size_t cap, bool tty);
void ssh_control_open(Ssh *s);
void ssh_control_close(const Ssh *s);

/* cli_ssh_bin.c: a Duop for the machine of the server; false when there is none (the reason has been said) */
bool ssh_binary(const Ssh *s, const char *arch, SshFile *out);
int ssh_file_look(SshFile *f, const char *path);           /* size, sum and machine of a file: 0 or -errno */
