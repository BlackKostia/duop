# src/os/linux/x86_64/pal_start.s - process entry for C-main builds (kernel stack -> duop_main)
# Stack at _start: [rsp]=argc, argv[argc]=NULL, envp[]=NULL, auxv[] (pairs, AT_NULL-terminated).
# Before the first C function: the static PIE relocates itself (R_X86_64_RELATIVE only), its relocated constants become read-only (RELRO)
# and the stack guard of -fstack-protector gets its random value (%fs:0x28, the place gcc reads on x86_64; threads inherit fs).
.intel_syntax noprefix
.include "pal.inc"
.include "../pal_harden.inc"

.equ ARCH_SET_FS,       0x1002
.equ GUARD_AT,          0x28

.equ R_RELATIVE, 8

.section .bss
.align 16
g_start_tcb: .space 64

.section .text
.global _start
.weak _DYNAMIC                        # absent from a non-PIE link (test programs, memcheck): nothing to relocate
.hidden _DYNAMIC
.hidden __ehdr_start
_start:
    xor ebp, ebp                      # outermost frame marker for unwinders/debuggers
    mov r12, [rsp]                    # argc
    lea r13, [rsp + 8]                # argv
    lea r14, [r13 + r12 * 8 + 8]      # envp
    mov r15, r14
.Lps_env:
    add r15, 8
    cmp qword ptr [r15 - 8], 0
    jne .Lps_env                      # r15 -> auxv
    and rsp, -16                      # SysV: 16-byte aligned at the call
    call ps_relocate
    call ps_guard
    mov rdi, r12
    mov rsi, r13
    mov rdx, r14
    mov rcx, r15
    call duop_main
    mov edi, eax
    call os_exit
.Lps_hang:
    jmp .Lps_hang                     # os_exit never returns

# *(base + offset) = base + addend for every entry of DT_RELA, then PT_GNU_RELRO becomes read-only
ps_relocate:
    lea rax, [rip + _DYNAMIC]
    test rax, rax
    jz .Lpr_ret
    lea r8, [rip + __ehdr_start]      # the load address: the image is linked at 0
    xor esi, esi
    xor ecx, ecx
.Lpr_dyn:
    mov rdx, [rax]
    mov r9, [rax + 8]
    add rax, 16
    cmp rdx, DT_RELA
    cmove rsi, r9
    cmp rdx, DT_RELASZ
    cmove rcx, r9
    test rdx, rdx
    jnz .Lpr_dyn
    add rsi, r8
    add rcx, rsi
.Lpr_rel:
    cmp rsi, rcx
    jae .Lpr_relro
    cmp dword ptr [rsi + 8], R_RELATIVE
    jne .Lpr_bad
    mov rax, [rsi]
    mov rdx, [rsi + 16]
    add rdx, r8
    mov [r8 + rax], rdx
    add rsi, 24
    jmp .Lpr_rel
.Lpr_bad:
    ud2                               # a relocation this file does not know: the link is wrong, nothing would work
.Lpr_relro:
    mov rax, [r8 + EHDR_PHOFF]
    add rax, r8
    movzx ecx, word ptr [r8 + EHDR_PHNUM]
.Lpr_ph:
    dec ecx
    js .Lpr_ret
    cmp dword ptr [rax], PT_GNU_RELRO
    je .Lpr_protect
    add rax, PHDR_SIZE
    jmp .Lpr_ph
.Lpr_protect:
    mov rdi, [rax + PHDR_VADDR]
    add rdi, r8
    mov rsi, [rax + PHDR_MEMSZ]
    add rsi, rdi
    and rsi, -4096                    # a last page shared with .data stays writable
    and rdi, -4096
    sub rsi, rdi
    mov edx, PROT_READ
    mov eax, OS_SYS_mprotect
    syscall                           # fault-checked: hardening, the program runs without it too
.Lpr_ret:
    ret

# the guard: 8 random bytes of AT_RANDOM with a zero first byte, so that a string function cannot read or write past it
ps_guard:
    mov rdx, r15
.Lpg_aux:
    mov rax, [rdx]
    add rdx, 16
    test rax, rax
    jz .Lpg_set                       # no AT_RANDOM: the guard stays 0
    cmp rax, AT_RANDOM
    jne .Lpg_aux
    mov rax, [rdx - 8]
    mov rax, [rax]
    xor al, al
.Lpg_set:
    lea rsi, [rip + g_start_tcb]
    mov [rsi], rsi
    mov [rsi + GUARD_AT], rax
    mov edi, ARCH_SET_FS
    mov eax, OS_SYS_arch_prctl
    syscall                           # fault-checked below
    test rax, rax
    jz .Lpg_ret
    ud2                               # every guarded function would read through a null fs
.Lpg_ret:
    ret
