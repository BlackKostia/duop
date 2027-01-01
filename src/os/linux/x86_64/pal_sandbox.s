# src/os/linux/x86_64/pal_sandbox.s - a process gives up its rights for good: Landlock for the files, seccomp for the system calls
.intel_syntax noprefix
.include "pal.inc"
.include "../pal_harden.inc"

.equ AUDIT_ARCH,        0xC000003E    # x86-64; the x32 numbers have bit 30 set and match no rule

.section .rodata
.align 8
SANDBOX_FILTER AUDIT_ARCH

.section .text
.global os_sandbox_enter

# Stack frame of os_sandbox_enter: the filter copy, then the small kernel structs
.equ SF_RULESET,        SB_FILTER_SIZE             # landlock_ruleset_attr: u64 fs, net, scoped
.equ SF_RULE,           SF_RULESET + 24            # landlock_path_beneath_attr: u64 access, s32 fd (packed)
.equ SF_FPROG,          SF_RULE + 16               # sock_fprog: u16 len, pointer at 8
.equ SF_SIZE,           (SF_FPROG + 16 + 15) / 16 * 16

# file_fd: the one file that may still be opened, for reading (an O_PATH descriptor; < 0: none); out1 .. out3: the descriptors that may be written
# int os_sandbox_enter(int file_fd, int out1, int out2, int out3) -> bit 0 = Landlock holds, bit 1 = seccomp holds (0: an old kernel, or qemu-user)
os_sandbox_enter:
    push rbx; push r12; push r13; push r14; push r15
    sub rsp, SF_SIZE
    mov ebx, edi
    mov r12d, esi
    mov r13d, edx
    mov r15d, ecx
    xor r14d, r14d
    mov edi, PR_NO_NEW_PRIVS; mov esi, 1; xor edx, edx; xor r10d, r10d; xor r8d, r8d
    mov eax, OS_SYS_prctl
    syscall                           # fault-checked: both steps below fail without it
    call sb_landlock
    call sb_seccomp
    mov eax, r14d
    add rsp, SF_SIZE
    pop r15; pop r14; pop r13; pop r12; pop rbx
    ret

# the rights the running kernel knows are all taken away; rsp + 8 = the frame
sb_landlock:
    xor edi, edi; xor esi, esi; mov edx, LL_CREATE_VERSION
    mov eax, OS_SYS_landlock_create_ruleset
    syscall
    test rax, rax
    jle .Lsl_ret                      # not built in, or switched off
    mov ecx, LL_FS_V1
    cmp eax, 2; jl 1f
    mov ecx, LL_FS_V2
    cmp eax, 3; jl 1f
    mov ecx, LL_FS_V3
    cmp eax, 5; jl 1f
    mov ecx, LL_FS_V5
1:  mov [rsp + 8 + SF_RULESET], rcx
    mov qword ptr [rsp + 8 + SF_RULESET + 8], LL_NET
    mov qword ptr [rsp + 8 + SF_RULESET + 16], LL_SCOPE
    mov esi, 8                        # the size says which fields there are
    mov ecx, 16
    cmp eax, 4; cmovge esi, ecx
    mov ecx, 24
    cmp eax, 6; cmovge esi, ecx
    lea rdi, [rsp + 8 + SF_RULESET]
    xor edx, edx
    mov eax, OS_SYS_landlock_create_ruleset
    syscall
    test rax, rax
    js .Lsl_ret
    push rax; sub rsp, 8              # the ruleset; frame at rsp + 24
    test ebx, ebx
    js 2f
    mov qword ptr [rsp + 24 + SF_RULE], LL_READ_FILE
    mov [rsp + 24 + SF_RULE + 8], ebx
    mov edi, eax; mov esi, LL_RULE_PATH; lea rdx, [rsp + 24 + SF_RULE]; xor r10d, r10d
    mov eax, OS_SYS_landlock_add_rule
    syscall                           # fault-checked: without the rule the file cannot be opened
2:  mov edi, [rsp + 8]; xor esi, esi
    mov eax, OS_SYS_landlock_restrict_self
    syscall
    test rax, rax
    jnz 3f
    or r14d, 1
3:  mov edi, [rsp + 8]
    mov eax, OS_SYS_close
    syscall                           # fault-checked: only a ruleset
    add rsp, 16
.Lsl_ret:
    ret

sb_seccomp:
    lea rsi, [rip + sb_filter]
    lea rdi, [rsp + 8]
    mov ecx, SB_FILTER_SIZE / 8
    rep movsq
    OS_GETPID
    mov [rsp + 8 + sb_k_pid], eax
    mov [rsp + 8 + sb_k_out1], r12d
    mov [rsp + 8 + sb_k_out2], r13d
    mov [rsp + 8 + sb_k_out3], r15d
    mov eax, ebx
    shr eax, 31                       # no file: every open has a forbidden bit
    mov [rsp + 8 + sb_k_open], eax
    mov qword ptr [rsp + 8 + SF_FPROG], SB_FILTER_SIZE / 8
    lea rax, [rsp + 8]
    mov [rsp + 8 + SF_FPROG + 8], rax
    mov edi, PR_SET_SECCOMP; mov esi, SECCOMP_FILTER; lea rdx, [rsp + 8 + SF_FPROG]; xor r10d, r10d; xor r8d, r8d
    mov eax, OS_SYS_prctl
    syscall
    test rax, rax
    jnz .Lss_ret
    or r14d, 2
.Lss_ret:
    ret
