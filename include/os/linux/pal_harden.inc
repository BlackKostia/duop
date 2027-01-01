/* include/os/linux/pal_harden.inc - constants of the self-relocating start (pal_start.s) and of the sandbox (pal_sandbox.s), the same on every 64-bit
 * Linux target, and the system-call filter both architectures build from their own numbers. */
.ifndef PAL_HARDEN_INC
.equ PAL_HARDEN_INC, 1

/* ELF64 */
.equ DT_RELA,            7
.equ DT_RELASZ,          8
.equ EHDR_PHOFF,         32
.equ EHDR_PHNUM,         56
.equ PHDR_VADDR,         16
.equ PHDR_MEMSZ,         40
.equ PHDR_SIZE,          56
.equ PT_GNU_RELRO,       0x6474e552
.equ AT_PAGESZ,          6
.equ AT_RANDOM,          25

/* prctl, seccomp */
.equ PR_SET_SECCOMP,     22
.equ PR_NO_NEW_PRIVS,    38
.equ SECCOMP_FILTER,     2

/* Landlock */
.equ LL_CREATE_VERSION,  1
.equ LL_RULE_PATH,       1
.equ LL_READ_FILE,       4
.equ LL_FS_V1,           0x1FFF       /* execute, write, read, list, remove, create: everything of version 1 */
.equ LL_FS_V2,           0x3FFF       /* + refer (link and rename across folders) */
.equ LL_FS_V3,           0x7FFF       /* + truncate */
.equ LL_FS_V5,           0xFFFF       /* + ioctl of a device */
.equ LL_NET,             3            /* version 4: bind and connect of TCP */
.equ LL_SCOPE,           3            /* version 6: abstract sockets and signals to the outside */

/* classic BPF: a plain instruction, a test whose two ways out are local labels, and "this system call is allowed" */
.macro BPF_OP code, k
    .short \code
    .byte 0, 0
    .long \k
.endm
.macro BPF_IF code, k, yes, no
901:
    .short \code
    .byte (\yes - 901b - 8) / 8, (\no - 901b - 8) / 8
    .long \k
.endm
.macro BPF_CALL nr, yes
    BPF_IF BPF_JEQ, \nr, \yes, 902f
902:
.endm
.equ BPF_LD,             0x20         /* A = the 32-bit word at offset k of struct seccomp_data */
.equ BPF_OR,             0x44
.equ BPF_JEQ,            0x15
.equ BPF_JSET,           0x45
.equ BPF_RET,            0x06
.equ SD_NR,              0
.equ SD_ARCH,            4
.equ SD_ARG0,            16
.equ SD_ARG1,            24
.equ SD_ARG2,            32
.equ RET_ALLOW,          0x7FFF0000
.equ RET_KILL,           0x80000000
.equ RET_EPERM,          0x00050001
.equ OPEN_CHANGES,       0x400643     /* any bit of O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND | __O_TMPFILE */

/* What a sandboxed process may ask of the kernel: memory without execute permission, reading, opening for reading, writing to three descriptors,
 * the clock, its own signals and its end. Everything else is EPERM: no new files, processes, sockets, no ioctl, no signal to another process.
 * sb_k_*: the operands os_sandbox_enter fills in on its copy of the program. */
.macro SANDBOX_FILTER audit_arch
sb_filter:
    BPF_OP BPF_LD, SD_ARCH
    BPF_IF BPF_JEQ, \audit_arch, .Lsb_nr, .Lsb_kill
.Lsb_nr:
    BPF_OP BPF_LD, SD_NR
    BPF_CALL OS_SYS_write, .Lsb_write
    BPF_CALL OS_SYS_mmap, .Lsb_mmap
    BPF_CALL OS_SYS_openat, .Lsb_open
    BPF_CALL OS_SYS_tgkill, .Lsb_tgkill
    BPF_CALL OS_SYS_read, .Lsb_allow
    BPF_CALL OS_SYS_lseek, .Lsb_allow
    BPF_CALL OS_SYS_close, .Lsb_allow
    BPF_CALL OS_SYS_fstat, .Lsb_allow
    BPF_CALL OS_SYS_newfstatat, .Lsb_allow
    BPF_CALL OS_SYS_munmap, .Lsb_allow
    BPF_CALL OS_SYS_mremap, .Lsb_allow
    BPF_CALL OS_SYS_madvise, .Lsb_allow
    BPF_CALL OS_SYS_ppoll, .Lsb_allow
    BPF_CALL OS_SYS_clock_gettime, .Lsb_allow
    BPF_CALL OS_SYS_getpid, .Lsb_allow
    BPF_CALL OS_SYS_gettid, .Lsb_allow
    BPF_CALL OS_SYS_rt_sigaction, .Lsb_allow
    BPF_CALL OS_SYS_rt_sigprocmask, .Lsb_allow
    BPF_CALL OS_SYS_rt_sigreturn, .Lsb_allow
    BPF_CALL OS_SYS_exit, .Lsb_allow
    BPF_CALL OS_SYS_exit_group, .Lsb_allow
.Lsb_deny:
    BPF_OP BPF_RET, RET_EPERM
.Lsb_allow:
    BPF_OP BPF_RET, RET_ALLOW
.Lsb_kill:
    BPF_OP BPF_RET, RET_KILL
.Lsb_write:
    BPF_OP BPF_LD, SD_ARG0
.equ sb_k_out1, . - sb_filter + 4
    BPF_IF BPF_JEQ, 0, .Lsb_allow2, .Lsb_write2
.Lsb_write2:
.equ sb_k_out2, . - sb_filter + 4
    BPF_IF BPF_JEQ, 0, .Lsb_allow2, .Lsb_write3
.Lsb_write3:
.equ sb_k_out3, . - sb_filter + 4
    BPF_IF BPF_JEQ, 0, .Lsb_allow2, .Lsb_deny2
.Lsb_mmap:
    BPF_OP BPF_LD, SD_ARG2
    BPF_IF BPF_JSET, 4, .Lsb_deny2, .Lsb_allow2
.Lsb_open:
    BPF_OP BPF_LD, SD_ARG2
.equ sb_k_open, . - sb_filter + 4
    BPF_OP BPF_OR, 0
    BPF_IF BPF_JSET, OPEN_CHANGES, .Lsb_deny2, .Lsb_allow2
.Lsb_tgkill:
    BPF_OP BPF_LD, SD_ARG0
.equ sb_k_pid, . - sb_filter + 4
    BPF_IF BPF_JEQ, 0, .Lsb_allow2, .Lsb_deny2
.Lsb_deny2:
    BPF_OP BPF_RET, RET_EPERM
.Lsb_allow2:
    BPF_OP BPF_RET, RET_ALLOW
.equ SB_FILTER_SIZE, . - sb_filter
.endm
.endif
