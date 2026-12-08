/* include/duop_zstd_enc.h - the Zstandard compressor (RFC 8878) of the archive writer (src/fs/zstd_enc.c, zstd_enc_match.c, zstd_enc_fse.c, zstd_enc_lit.c,
 * zstd_enc_seq.c; docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 6): the .tar.zst of arc_pack.
 *
 * One frame: a window of 1 MiB, no content size (the input is streamed), no dictionary, the XXH64 checksum. Blocks of 128 KiB are cut at fixed input
 * offsets, so the output depends only on the input and the level - never on how the input was cut into zstd_enc_write calls. Each block is the smallest
 * of raw, RLE and compressed (Huffman literals, FSE sequences with predefined or own tables). Levels: 0 raw blocks only; 1 greedy matching on hash
 * chains of two; 2 greedy with chains of six; 3 lazy matching with chains of 24 (other values are clamped). RAM: ~4 MiB. */
#pragma once
#include "duop_codec.h"

typedef struct ZstdEnc ZstdEnc;

ZstdEnc *zstd_enc_new(int level, const CodecSink *sink);                /* NULL when out of memory; the sink gets the frame */
int zstd_enc_write(ZstdEnc *z, const uint8_t *buf, size_t len);         /* 0, or the (negative) error of the sink */
int zstd_enc_finish(ZstdEnc *z);                                        /* the last block and the checksum; the frame is complete after it */
void zstd_enc_free(ZstdEnc *z);
