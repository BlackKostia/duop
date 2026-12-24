/* include/duop_root.h - one job done again as root (src/fs/task_root.c in the interface, src/fs/task_root_main.c as root). Freestanding C23.
 *
 * sudo (or doas) starts this very program with ROOT_FLAG alone. Its standard input is an unnamed file: the shared page of the job (TaskShared),
 * then RootHead, then the TaskJob. Its standard output is a pipe that takes a RootLine for each finished entry and whose other end tells it that the
 * interface is still there. Nothing else of Duop runs as root. */
#pragma once
#include "duop_task.h"

#define ROOT_FLAG "--root-job"
#define ROOT_MAGIC 0x31544f4f52504f44ull        /* "DOPROOT1" */
#define ROOT_OP_HARDLINK (TASK_OP_SFTP + 11)    /* one step: TASK_OP_SFTP + SFTP_OP_MKDIR / NEWFILE / RENAME / CHMOD as in duop_sftp.h, */
#define ROOT_OP_SYMLINK (TASK_OP_SFTP + 12)     /* or these; src_dir is the path, dst the new one or SftpRights */

typedef struct RootHead {
    uint64_t magic, len;                        /* len: the bytes of the TaskJob with its names */
    uint32_t verify, pad;                       /* verify: verify_copy of duoprc */
} RootHead;

typedef struct RootLine {                       /* followed by src_n and dst_n bytes, each text with its 0 */
    uint64_t magic, bytes;
    int64_t result;
    uint32_t op, src_n, dst_n, pad;
} RootLine;

bool root_possible(char **envp);                /* not root yet, and there is a sudo or doas */
intptr_t root_start(const TaskJob *job, char **envp, const char *bye);      /* asks on the terminal; the job then runs like one of fs_task_start. -EPERM: no root; -errno */
int root_main(void);                            /* the process of root: its exit code */
