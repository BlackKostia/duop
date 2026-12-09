/* Freestanding harness for crc32_update (src/core/hash.c) over the PAL's os_crc32_simd (src/os/linux/<arch>/pal_crc.s).
 * stdin = records [u32 seed][u32 align][u32 len][u32 mode][u32 rounds][len bytes]; the bytes are copied to a 64-byte aligned buffer + align.
 *   mode 0: crc32_update (the product path);  mode 1: os_crc32_simd alone (n = the bytes it consumed);
 *   mode 2: crc32_update with the PAL told there is no SIMD (g_os_crc_feat = 1), restored afterwards.
 * rounds > 1 repeats the call with the result as the next seed (a speed run). One line per record: "c=<raw crc> n=<consumed> ms=<elapsed>". */
#include "script_cli.h"
#include "duop_hash.h"
#include "duop_pal.h"

extern uint8_t g_os_crc_feat;

static uint8_t g_in[80u << 20];
static uint8_t g_work[(40u << 20) + 128] __attribute__((aligned(64)));

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    size_t n = 0;
    for (;;) {
        intptr_t r = os_read(0, g_in + n, sizeof g_in - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    for (size_t off = 0; off + 20 <= n;) {
        uint32_t seed = load_le32(g_in + off), align = load_le32(g_in + off + 4), len = load_le32(g_in + off + 8);
        uint32_t mode = load_le32(g_in + off + 12), rounds = load_le32(g_in + off + 16);
        if (len > n - off - 20 || align > 63 || len > sizeof g_work - 64) return 2;
        uint8_t *buf = g_work + align;
        for (uint32_t i = 0; i < len; i++) buf[i] = g_in[off + 20 + i];
        uint8_t saved = g_os_crc_feat;
        if (mode == 2) g_os_crc_feat = 1;
        uint32_t crc = seed;
        size_t used = 0;
        int64_t t0 = os_clock_ms();
        for (uint32_t k = 0; k < (rounds ? rounds : 1); k++) {
            if (mode == 1) used = os_crc32_simd(&crc, buf, len);
            else crc = crc32_update(crc, buf, len);
        }
        int64_t ms = os_clock_ms() - t0;
        g_os_crc_feat = saved;
        sc_put("c="); sc_num((int64_t)crc);
        sc_put(" n="); sc_num((int64_t)used);
        sc_put(" ms="); sc_num(ms);
        sc_put("\n");
        off += 20 + len;
    }
    sc_flush();
    return 0;
}
