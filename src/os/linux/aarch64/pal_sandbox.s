// src/os/linux/aarch64/pal_sandbox.s - a process gives up its rights for good: Landlock for the files, seccomp for the system calls
.include "pal.inc"
.include "../pal_harden.inc"

.equ AUDIT_ARCH,        0xC00000B7    // aarch64

.section .rodata
.balign 8
SANDBOX_FILTER AUDIT_ARCH

.section .text
.global os_sandbox_enter

// Stack frame of os_sandbox_enter: the filter copy, then the small kernel structs
.equ SF_RULESET,        SB_FILTER_SIZE             // landlock_ruleset_attr: u64 fs, net, scoped
.equ SF_RULE,           SF_RULESET + 24            // landlock_path_beneath_attr: u64 access, s32 fd (packed)
.equ SF_FPROG,          SF_RULE + 16               // sock_fprog: u16 len, pointer at 8
.equ SF_SIZE,           (SF_FPROG + 16 + 15) / 16 * 16

// int os_sandbox_enter(int file_fd, int out1, int out2, int out3): the one file that may still be opened, for reading (an O_PATH descriptor; < 0: none),
// and the descriptors that may be written. Returns bit 0 = Landlock holds, bit 1 = seccomp holds (0: an old kernel, or qemu-user)
os_sandbox_enter:
    stp x29, x30, [sp, #-64]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    str x23, [sp, #48]
    sub sp, sp, #SF_SIZE
    mov w19, w0
    mov w20, w1
    mov w21, w2
    mov w23, w3
    mov w22, #0
    mov x0, #PR_NO_NEW_PRIVS
    mov x1, #1
    mov x2, #0
    mov x3, #0
    mov x4, #0
    OS_SYSCALL OS_SYS_prctl           // fault-checked: both steps below fail without it
    mov x12, sp                       // the frame, for the two steps
    bl sb_landlock
    bl sb_seccomp
    mov w0, w22
    add sp, sp, #SF_SIZE
    ldr x23, [sp, #48]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #64
    ret

// the rights the running kernel knows are all taken away
sb_landlock:
    mov x0, #0
    mov x1, #0
    mov x2, #LL_CREATE_VERSION
    OS_SYSCALL OS_SYS_landlock_create_ruleset
    cmp x0, #0
    b.le 9f                           // not built in, or switched off
    mov w5, #LL_FS_V1
    mov w6, #LL_FS_V2
    cmp w0, #2
    csel w5, w6, w5, ge
    mov w6, #LL_FS_V3
    cmp w0, #3
    csel w5, w6, w5, ge
    mov w6, #LL_FS_V5
    cmp w0, #5
    csel w5, w6, w5, ge
    add x7, x12, #SF_RULESET
    mov x6, #LL_NET
    stp x5, x6, [x7]
    mov x6, #LL_SCOPE
    str x6, [x7, #16]
    mov x1, #8                        // the size says which fields there are
    mov x6, #16
    cmp w0, #4
    csel x1, x6, x1, ge
    mov x6, #24
    cmp w0, #6
    csel x1, x6, x1, ge
    mov x0, x7
    mov x2, #0
    OS_SYSCALL OS_SYS_landlock_create_ruleset
    tbnz x0, #63, 9f
    mov w9, w0                        // the ruleset
    tbnz w19, #31, 1f
    add x2, x12, #SF_RULE
    mov x6, #LL_READ_FILE
    str x6, [x2]
    str w19, [x2, #8]
    mov x1, #LL_RULE_PATH
    mov x3, #0
    OS_SYSCALL OS_SYS_landlock_add_rule   // fault-checked: without the rule the file cannot be opened
1:
    mov w0, w9
    mov x1, #0
    OS_SYSCALL OS_SYS_landlock_restrict_self
    cbnz x0, 2f
    orr w22, w22, #1
2:
    mov w0, w9
    OS_SYSCALL OS_SYS_close           // fault-checked: only a ruleset
9:
    ret

sb_seccomp:
    adrp x1, sb_filter
    add x1, x1, :lo12:sb_filter
    mov x2, x12
    mov w3, #(SB_FILTER_SIZE / 8)
1:
    ldr x4, [x1], #8
    str x4, [x2], #8
    subs w3, w3, #1
    b.ne 1b
    OS_GETPID
    str w0, [x12, #sb_k_pid]
    str w20, [x12, #sb_k_out1]
    str w21, [x12, #sb_k_out2]
    str w23, [x12, #sb_k_out3]
    lsr w0, w19, #31                  // no file: every open has a forbidden bit
    str w0, [x12, #sb_k_open]
    add x2, x12, #SF_FPROG
    mov x0, #(SB_FILTER_SIZE / 8)
    stp x0, x12, [x2]
    mov x0, #PR_SET_SECCOMP
    mov x1, #SECCOMP_FILTER
    mov x3, #0
    mov x4, #0
    OS_SYSCALL OS_SYS_prctl
    cbnz x0, 9f
    orr w22, w22, #2
9:
    ret
