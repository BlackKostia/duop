/* include/duop_xz.h - the .xz container with LZMA2 (src/fs/xz_dec.c, lzma2_dec.c, lzma_dec.c; docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 4).
 * Contract of include/duop_codec.h: the whole input is in memory, the output leaves through a sink in pieces of at most CODEC_CHUNK bytes,
 * max_out is exact (-EFBIG after delivering exactly max_out bytes).
 *
 * Every stream is decoded in turn (concatenated streams and zero stream padding are one input, as `xz -d` does); anything else behind the last
 * stream is -EINVAL. Block and stream headers, the stored sizes, the check of every block (none, CRC-32, CRC-64, SHA-256) and the index and
 * footer of every stream are verified (-EINVAL / -EBADMSG). A block with a filter other than LZMA2 (BCJ, Delta) is -EOPNOTSUPP, and so is a
 * dictionary above g_xz_dict_max. RAM: the dictionary of the block (a ring of its size, touched only as far as it is used) plus ~30 KiB. */
#pragma once
#include "duop_codec.h"

#define XZ_DICT_MAX (256u << 20)               /* the default of g_xz_dict_max */

extern uint32_t g_xz_dict_max;                  /* the largest dictionary decoded: XZ_DICT_MAX unless arc_mem_limit_mb says otherwise (arc_limits.c) */

intptr_t xz_decode(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
/* xz_decode telling pts about every block header after the first output byte (aux: the check id of its stream) */
intptr_t xz_decode_points(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res, const CodecPoints *pts);
/* decoding from a block header (at->in_bit / 8, at->aux the check id) to the end: the blocks after it, the index (whose last records must match them),
 * the footer, then every following stream in full. max_out and res->produced count from the point */
intptr_t xz_resume(const void *src, uint64_t src_len, const CodecAt *at, uint64_t max_out, const CodecSink *sink, CodecResult *res);

/* LZMA1 (src/fs/lzma_alone.c). lzma_alone_decode: a .lzma file (13-byte header, then the stream; max_out as in the contract). lzma_zip_decode: the data of zip method 14
 * (version, properties size 5, properties, stream) of an entry of `usize` bytes. The stream ends with the end marker (required when the size is unknown, optional
 * when it is known) and the range coder must use up the input exactly: anything else is -EINVAL. lc + lp > 4 and a dictionary beyond g_xz_dict_max: -EOPNOTSUPP. */
intptr_t lzma_alone_decode(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
intptr_t lzma_zip_decode(const void *src, uint64_t src_len, uint64_t usize, const CodecSink *sink, CodecResult *res);
bool lzma_alone_plausible(const uint8_t *head, size_t n);
/* the raw streams of a 7z folder (no header): LZMA1 with its props byte and dictionary, exactly usize bytes; LZMA2 chunks up to the end mark */
intptr_t lzma1_decode(uint8_t props, uint32_t dict, uint64_t usize, const void *src, uint64_t n, uint64_t max_out, const CodecSink *sink, CodecResult *res);
intptr_t lzma2_raw_decode(uint32_t dict, uint64_t usize, const void *src, uint64_t n, const CodecSink *sink, CodecResult *res);   /* the first bytes of a file look like a .lzma header (detection by contents) */
