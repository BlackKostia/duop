// src/os/linux/aarch64/pal_start.s - process entry for C-main builds (kernel stack -> duop_main)
// Stack at _start: [sp]=argc, argv[argc]=NULL, envp[]=NULL, auxv[] (pairs, AT_NULL-terminated).
// Before the first C function: the static PIE relocates itself (R_AARCH64_RELATIVE only), its relocated constants become read-only (RELRO)
// and the stack guard of -fstack-protector gets its random value (__stack_chk_guard, the variable compilers read on aarch64).
.include "pal.inc"
.include "../pal_harden.inc"

.equ R_RELATIVE, 1027

.section .bss
.balign 8
.global g_pal_auxv
g_pal_auxv: .quad 0
.global __stack_chk_guard
.hidden __stack_chk_guard
__stack_chk_guard: .quad 0

.section .text
.global _start
.weak _DYNAMIC                        // absent from a non-PIE link (test programs, memcheck): nothing to relocate
.hidden _DYNAMIC
.hidden __ehdr_start
_start:
    mov x29, #0                       // outermost frame marker
    mov x30, #0
    ldr x19, [sp]                     // argc
    add x20, sp, #8                   // argv
    add x21, x20, x19, lsl #3
    add x21, x21, #8                  // envp
    mov x22, x21
1:
    ldr x4, [x22], #8
    cbnz x4, 1b                       // x22 -> auxv
    mov x9, sp
    and x9, x9, #-16                  // AAPCS64: already 16-aligned by the kernel; make it explicit
    mov sp, x9
    bl ps_relocate
    adrp x9, g_pal_auxv               // kept for pal_crc.s (AT_HWCAP: the optional CRC32 instructions)
    str x22, [x9, :lo12:g_pal_auxv]
    bl ps_guard
    mov x0, x19
    mov x1, x20
    mov x2, x21
    mov x3, x22
    bl duop_main
    bl os_exit
2:
    b 2b

// *(base + offset) = base + addend for every entry of DT_RELA, then PT_GNU_RELRO becomes read-only
ps_relocate:
    adrp x1, _DYNAMIC
    add x1, x1, :lo12:_DYNAMIC
    cbz x1, 9f
    adrp x10, __ehdr_start            // the load address: the image is linked at 0
    add x10, x10, :lo12:__ehdr_start
    mov x2, #0
    mov x3, #0
1:
    ldp x4, x5, [x1], #16
    cmp x4, #DT_RELA
    csel x2, x5, x2, eq
    cmp x4, #DT_RELASZ
    csel x3, x5, x3, eq
    cbnz x4, 1b
    add x2, x2, x10
    add x3, x3, x2
2:
    cmp x2, x3
    b.hs 4f
    ldp x4, x5, [x2], #16             // offset, info
    ldr x6, [x2], #8                  // addend
    cmp w5, #R_RELATIVE
    b.ne 3f
    add x6, x6, x10
    str x6, [x10, x4]
    b 2b
3:
    udf #0                            // a relocation this file does not know: the link is wrong, nothing would work
4:
    ldr x1, [x10, #EHDR_PHOFF]
    add x1, x1, x10
    ldrh w2, [x10, #EHDR_PHNUM]
    movz w3, #(PT_GNU_RELRO & 0xFFFF)
    movk w3, #(PT_GNU_RELRO >> 16), lsl #16
5:
    cbz w2, 9f
    sub w2, w2, #1
    ldr w4, [x1]
    cmp w4, w3
    b.eq 6f
    add x1, x1, #PHDR_SIZE
    b 5b
6:
    ldr x0, [x1, #PHDR_VADDR]
    add x0, x0, x10
    ldr x1, [x1, #PHDR_MEMSZ]
    add x1, x1, x0
    mov x5, #4096
    mov x4, x22
7:
    ldp x6, x7, [x4], #16
    cmp x6, #AT_PAGESZ                // 4, 16 or 64 KiB
    csel x5, x7, x5, eq
    cbnz x6, 7b
    neg x5, x5
    and x1, x1, x5                    // a last page shared with .data stays writable
    and x0, x0, x5
    sub x1, x1, x0
    mov x2, #PROT_READ
    OS_SYSCALL OS_SYS_mprotect        // fault-checked: hardening, the program runs without it too
9:
    ret

// the guard: 8 random bytes of AT_RANDOM with a zero first byte, so that a string function cannot read or write past it
ps_guard:
    mov x1, x22
1:
    ldp x2, x3, [x1], #16
    cbz x2, 2f                        // no AT_RANDOM: the guard stays 0
    cmp x2, #AT_RANDOM
    b.ne 1b
    ldr x2, [x3]
    and x2, x2, #-256
    adrp x1, __stack_chk_guard
    str x2, [x1, :lo12:__stack_chk_guard]
2:
    ret
