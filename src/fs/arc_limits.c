/* src/fs/arc_limits.c - the limits of the archive layer that duoprc sets (freestanding C23; include/duop_arclimits.h).
 *
 * The decoders own the variables they check (g_xz_dict_max in xz_dec.c, g_zstd_window_max in zstd_dec.c) so that they link without this
 * module; arc_limits_set writes them next to the open limit and the bomb ratio, clamping what the config file says. */
#include "duop_arclimits.h"
#include "duop_arcunpack.h"
#include "duop_xz.h"
#include "duop_zstd.h"

uint64_t g_arc_open_max = (uint64_t)ARC_OPEN_MAX_MB << 20;
uint64_t g_arc_bomb_ratio = ARC_BOMB_RATIO;

static uint32_t clamp32(uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void arc_limits_set(uint32_t open_max_mb, uint32_t mem_limit_mb, uint32_t bomb_ratio)
{
    g_arc_open_max = (uint64_t)(open_max_mb ? clamp32(open_max_mb, 1, 1u << 20) : ARC_OPEN_MAX_MB) << 20;
    if (mem_limit_mb) {
        uint64_t bytes = (uint64_t)clamp32(mem_limit_mb, 1, 2048) << 20;
        g_xz_dict_max = (uint32_t)bytes;
        g_zstd_window_max = bytes;
    } else {
        g_xz_dict_max = XZ_DICT_MAX;
        g_zstd_window_max = 1ull << ZSTD_WINDOW_LOG_LIMIT;
    }
    g_arc_bomb_ratio = bomb_ratio ? clamp32(bomb_ratio, 10, 1000000) : ARC_BOMB_RATIO;
}
