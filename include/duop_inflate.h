/* include/duop_inflate.h - DEFLATE / zlib decompressors (src/fs/inflate.c, src/fs/inflate_stream.c). */
#pragma once
#include "duop_abi.h"
#include "duop_codec.h"

/* Both return the bytes written to dst (at most dst_cap) or -1 for a malformed stream. */
int64_t inflate_raw(const void *src, uint64_t src_len, void *dst, uint64_t dst_cap);
int64_t inflate_zlib(const void *src, uint64_t src_len, void *dst, uint64_t dst_cap);   /* RFC 1950 wrapper */

/* Streaming RFC 1951 (src/fs/inflate_stream.c): src holds the whole stream, the output goes to the sink in CODEC_CHUNK pieces from a
 * 64 KiB window (RAM does not depend on the size of the data). Strict: a truncated stream, an over-subscribed code, a distance before
 * the start or beyond the window are -EINVAL. The result says where the stream ended, so a gzip trailer can be found behind it. */
#define INFLATE_DEFLATE64 1u            /* PKZIP "Deflate64": 64 KiB window, 16 extra bits on length code 285, distance codes 30 / 31 */
intptr_t inflate_stream(const void *src, uint64_t src_len, uint32_t flags, uint64_t max_out, const CodecSink *sink, CodecResult *res);

/* Access points (the random access of the archive index cache, src/fs/arc_points.c): every block boundary is a place where decoding can start again,
 * given the bit position there, the output position and the history before it. The hook sees each boundary after the first output byte of the stream:
 * the `valid` bytes before out (at most 32 KiB, never before the start of this DEFLATE stream) are ring[(end - k) & 0xFFFF], k = valid .. 1; it must
 * not keep ring. */
typedef void (*InflatePointFn)(void *ctx, uint64_t in_bit, uint64_t out, const uint8_t *ring, uint32_t end, uint32_t valid);
typedef struct InflatePoints { InflatePointFn fn; void *ctx; } InflatePoints;
typedef struct InflateAt {                    /* a point to resume at: in_bit counts from the src handed to the resume, out from the start of the output */
    uint64_t in_bit, out;
    const uint8_t *win;                       /* the wlen bytes before out (the hook's `valid`); a distance reaching before them is -EINVAL */
    uint32_t wlen;
} InflateAt;
/* inflate_stream (no Deflate64) telling the hook about every block boundary; the result is inflate_stream's */
intptr_t inflate_stream_points(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res, const InflatePoints *pts);
/* decoding from a point: the sink receives the output from at->out on (max_out counts those bytes), res->produced likewise, res->consumed the end of
 * the stream measured from src. -EINVAL for a point outside src or a window longer than out allows */
intptr_t inflate_resume(const void *src, uint64_t src_len, const InflateAt *at, uint64_t max_out, const CodecSink *sink, CodecResult *res);

/* RFC 1952 gzip (src/fs/gzip_dec.c): every member in turn (as gzip -d), each checked against its stored CRC-32 and ISIZE (-EBADMSG) and
 * a header CRC if present; max_out counts all members together. Bytes behind the last member that do not start a member (zero
 * padding, text) are left alone: res->consumed ends after the last member. A member header with a reserved flag bit is -EINVAL. */
intptr_t gzip_decode(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
/* gzip_decode with the access points of every member (in_bit from the start of src, out from the start of all output) */
intptr_t gzip_decode_points(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res, const InflatePoints *pts);
/* decoding a gzip stream from one of its points to the end: the rest of that member (its CRC-32 and ISIZE cannot be checked without its start), then
 * every following member in full as gzip_decode does. max_out and res->produced count from the point */
intptr_t gzip_resume(const void *src, uint64_t src_len, const InflateAt *at, uint64_t max_out, const CodecSink *sink, CodecResult *res);
