/* include/duop_zstd.h - the Zstandard decoder (RFC 8878) of the archive layer (src/fs/zstd_dec.c, zstd_fse.c, zstd_huf.c, zstd_seq.c;
 * docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 4). Contract of include/duop_codec.h: the whole input is in memory, the output leaves through
 * a sink in pieces of at most CODEC_CHUNK bytes, max_out is exact (-EFBIG after delivering exactly max_out bytes).
 *
 * Every frame is decoded in turn (several concatenated frames and skippable frames are one stream, as `zstd -d` does); a byte that
 * does not start a frame is -EINVAL. Frame content size and checksum are verified (-EINVAL / -EBADMSG). A frame that needs a
 * dictionary, or a window beyond g_zstd_window_max (2^27 bytes, the `zstd --long=27` limit, unless configured), is -EOPNOTSUPP: its data may be fine, it is not decoded.
 * RAM: the history window of the frame (at most twice its size) plus ~160 KiB of tables, never the size of the data. */
#pragma once
#include "duop_codec.h"

#define ZSTD_MAGIC 0xFD2FB528u
#define ZSTD_SKIP_MAGIC 0x184D2A50u             /* a skippable frame, its low 4 bits free */
#define ZSTD_WINDOW_LOG_LIMIT 27                /* the default of g_zstd_window_max (log2) */

extern uint64_t g_zstd_window_max;              /* the largest window decoded, in bytes: 2^27 unless arc_mem_limit_mb says otherwise (arc_limits.c) */

intptr_t zstd_decode(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
/* Access points (duop_codec.h): the start of every frame after the first output byte, without history (aux 0). A stream of one frame - what `zstd` and
 * Duop write - has none; `pzstd`, seekable files and joined files have them. */
intptr_t zstd_decode_points(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res, const CodecPoints *pts);
/* the frames from a point to the end, each checked in full; max_out and res->produced count from the point. -EINVAL where no frame starts */
intptr_t zstd_resume(const void *src, uint64_t src_len, const CodecAt *at, uint64_t max_out, const CodecSink *sink, CodecResult *res);
