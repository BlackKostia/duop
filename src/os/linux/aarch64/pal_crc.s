// src/os/linux/aarch64/pal_crc.s - CRC-32 (the zlib / gzip polynomial, reflected) with the ARMv8 CRC32 instructions for crc32_update
// (src/core/hash.c). They are optional in ARMv8.0: AT_HWCAP (auxv, saved by pal_start.s in g_pal_auxv) is asked once for HWCAP_CRC32 (bit 7).
.arch armv8-a+crc

.section .bss
.global g_os_crc_feat
g_os_crc_feat: .byte 0                                      // 0 not asked yet, 1 no CRC32 instructions, 2 present

.section .text
// size_t os_crc32_simd(uint32_t *crc, const uint8_t *buf, size_t len): with the CRC32 instructions and len >= 64, folds all len bytes into
// *crc (the raw running value: seed ~0, inverted by the caller) and returns len; otherwise returns 0 and leaves *crc alone. Any alignment.
.global os_crc32_simd
os_crc32_simd:
    mov x3, x0
    mov x0, #0
    cmp x2, #64
    b.lo 9f
    adrp x4, g_os_crc_feat
    ldrb w5, [x4, :lo12:g_os_crc_feat]
    cbnz w5, 2f
    adrp x6, g_pal_auxv                                     // probe: AT_HWCAP (16) in the auxiliary vector
    ldr x6, [x6, :lo12:g_pal_auxv]
    mov w5, #1
    cbz x6, 1f
0:
    ldp x7, x8, [x6], #16
    cbz x7, 1f                                              // AT_NULL: not found
    cmp x7, #16
    b.ne 0b
    tst x8, #(1 << 7)
    b.eq 1f
    mov w5, #2
1:
    strb w5, [x4, :lo12:g_os_crc_feat]
2:
    cmp w5, #2
    b.ne 9f
    mov x0, x2                                              // all of it
    ldr w5, [x3]
3:
    cmp x2, #32
    b.lo 4f
    ldp x6, x7, [x1], #16
    ldp x8, x9, [x1], #16
    crc32x w5, w5, x6
    crc32x w5, w5, x7
    crc32x w5, w5, x8
    crc32x w5, w5, x9
    sub x2, x2, #32
    b 3b
4:
    cmp x2, #8
    b.lo 5f
    ldr x6, [x1], #8
    crc32x w5, w5, x6
    sub x2, x2, #8
    b 4b
5:
    cbz x2, 6f
    ldrb w6, [x1], #1
    crc32b w5, w5, w6
    sub x2, x2, #1
    b 5b
6:
    str w5, [x3]
9:
    ret
