# src/os/linux/x86_64/pal_crc.s - CRC-32 (the zlib / gzip polynomial, reflected) with PCLMULQDQ for crc32_update (src/core/hash.c).
# Four 128-bit lanes fold 64 bytes per round, then fold into one lane, which takes the remaining 16-byte blocks; a Barrett reduction
# gives the 32-bit value (Intel, "Fast CRC Computation for Generic Polynomials Using PCLMULQDQ Instruction", 2009; the constants are the
# reflected ones of Linux arch/x86/crypto/crc32-pclmul_asm.S). cpuid is asked once: PCLMULQDQ (leaf 1, ecx bit 1) and SSE4.1 (bit 19).
.intel_syntax noprefix

.section .rodata
.balign 16
.Lk_r2r1: .quad 0x0000000154442bd4, 0x00000001c6e41596      # x^(4*128+32), x^(4*128-32) mod P: the 64-byte step
.Lk_r4r3: .quad 0x00000001751997d0, 0x00000000ccaa009e      # x^(128+32), x^(128-32) mod P: the 16-byte step
.Lk_r5:   .quad 0x0000000163cd6124, 0                       # x^64 mod P: 64 -> 32 bits
.Lk_poly: .quad 0x00000001db710641, 0x00000001f7011641      # P' and u' of the Barrett reduction
.Lk_mask: .quad 0x00000000ffffffff, 0

.section .bss
.global g_os_crc_feat
g_os_crc_feat: .byte 0                                      # 0 not asked yet, 1 no PCLMULQDQ / SSE4.1, 2 both

.section .text

# xmm1 = xmm1 folded by the constant pair in xmm0, xor `next` (clobbers xmm5)
.macro FOLD16 next
    movdqa xmm5, xmm1
    pclmulqdq xmm1, xmm0, 0x00
    pclmulqdq xmm5, xmm0, 0x11
    pxor xmm1, xmm5
    pxor xmm1, \next
.endm

# crc_probe: ecx = 2 when the CPU has PCLMULQDQ and SSE4.1, else 1 (also stored in g_os_crc_feat); keeps rdx, clobbers eax / r8
crc_probe:
    push rbx                                                # cpuid writes ebx (callee-saved) and edx (len)
    mov r8, rdx
    mov eax, 1
    cpuid
    mov rdx, r8
    pop rbx
    and ecx, 0x80002
    cmp ecx, 0x80002
    mov ecx, 1
    jne .Lcp_store
    mov ecx, 2
.Lcp_store:
    mov byte ptr [rip + g_os_crc_feat], cl
    ret

# crc_finish: xmm1-xmm4 = the four lanes, rsi / rdx = the remaining 16-byte blocks -> r10d = the 32-bit running value
crc_finish:
    movdqa xmm0, [rip + .Lk_r4r3]                           # the four lanes into one
    FOLD16 xmm2
    FOLD16 xmm3
    FOLD16 xmm4
.Lcf_16:
    cmp rdx, 16
    jb .Lcf_reduce
    movdqu xmm2, [rsi]
    FOLD16 xmm2
    add rsi, 16
    sub rdx, 16
    jmp .Lcf_16
.Lcf_reduce:                                                # 128 -> 64 bits (xmm0 still holds R4 in its high half)
    pclmulqdq xmm0, xmm1, 0x01
    psrldq xmm1, 8
    pxor xmm1, xmm0
    movdqa xmm2, xmm1                                       # 64 -> 32 bits
    movdqa xmm0, [rip + .Lk_r5]
    movdqa xmm3, [rip + .Lk_mask]
    psrldq xmm2, 4
    pand xmm1, xmm3
    pclmulqdq xmm1, xmm0, 0x00
    pxor xmm1, xmm2
    movdqa xmm0, [rip + .Lk_poly]                           # Barrett: the 32-bit remainder
    movdqa xmm2, xmm1
    pand xmm1, xmm3
    pclmulqdq xmm1, xmm0, 0x10
    pand xmm1, xmm3
    pclmulqdq xmm1, xmm0, 0x00
    pxor xmm1, xmm2
    pextrd r10d, xmm1, 1
    ret

# size_t os_crc32_simd(uint32_t *crc, const uint8_t *buf, size_t len): with PCLMULQDQ + SSE4.1 and len >= 64, folds the first len & ~15
# bytes into *crc (the raw running value: seed ~0, inverted by the caller) and returns how many it took; otherwise returns 0 and leaves
# *crc alone. Any alignment. Clobbers xmm0-xmm8 and the caller-saved integer registers.
.global os_crc32_simd
os_crc32_simd:
    xor eax, eax
    cmp rdx, 64
    jb .Lcs_ret
    movzx ecx, byte ptr [rip + g_os_crc_feat]
    test ecx, ecx
    jnz .Lcs_known
    call crc_probe
.Lcs_known:
    xor eax, eax
    cmp ecx, 2
    jne .Lcs_ret
    and rdx, -16
    mov r9, rdx                                             # the bytes taken
    movdqu xmm1, [rsi]
    movdqu xmm2, [rsi + 16]
    movdqu xmm3, [rsi + 32]
    movdqu xmm4, [rsi + 48]
    movd xmm0, dword ptr [rdi]
    pxor xmm1, xmm0                                         # the running value enters with the first bytes
    add rsi, 64
    sub rdx, 64
    movdqa xmm0, [rip + .Lk_r2r1]
.Lcs_64:
    cmp rdx, 64
    jb .Lcs_tail
    movdqa xmm5, xmm1
    movdqa xmm6, xmm2
    movdqa xmm7, xmm3
    movdqa xmm8, xmm4
    pclmulqdq xmm1, xmm0, 0x00
    pclmulqdq xmm2, xmm0, 0x00
    pclmulqdq xmm3, xmm0, 0x00
    pclmulqdq xmm4, xmm0, 0x00
    pclmulqdq xmm5, xmm0, 0x11
    pclmulqdq xmm6, xmm0, 0x11
    pclmulqdq xmm7, xmm0, 0x11
    pclmulqdq xmm8, xmm0, 0x11
    pxor xmm1, xmm5
    pxor xmm2, xmm6
    pxor xmm3, xmm7
    pxor xmm4, xmm8
    movdqu xmm5, [rsi]
    movdqu xmm6, [rsi + 16]
    movdqu xmm7, [rsi + 32]
    movdqu xmm8, [rsi + 48]
    pxor xmm1, xmm5
    pxor xmm2, xmm6
    pxor xmm3, xmm7
    pxor xmm4, xmm8
    add rsi, 64
    sub rdx, 64
    jmp .Lcs_64
.Lcs_tail:
    call crc_finish
    mov dword ptr [rdi], r10d
    mov rax, r9
.Lcs_ret:
    ret
