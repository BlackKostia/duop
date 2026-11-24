/* include/duop_arclimits.h - the limits of the archive layer that duoprc may change (src/fs/arc_limits.c): arc_open_max_mb,
 * arc_mem_limit_mb and arc_bomb_ratio. 0 means "the built-in default"; values are clamped to a sane range. The UI process sets them
 * once after reading the config; the forked workers inherit them. */
#pragma once
#include "duop_abi.h"

#define ARC_OPEN_MAX_MB 1024u                   /* the default of arc_open_max_mb: a compressed tar / single file may unpack to this much when opened */

extern uint64_t g_arc_open_max;                 /* bytes a compressed archive may unpack to for browsing (the background open) */
extern uint64_t g_arc_bomb_ratio;               /* unpacked / packed above this (and above ARC_BOMB_FLOOR) is a decompression bomb */

/* arc_open_max_mb (1 .. 1048576), arc_mem_limit_mb (1 .. 2048: the largest xz dictionary and zstd window), arc_bomb_ratio (10 .. 1000000) */
void arc_limits_set(uint32_t open_max_mb, uint32_t mem_limit_mb, uint32_t bomb_ratio);
