/* include/duop_huff.h - length-limited Huffman code lengths (src/fs/huff_len.c) for the DEFLATE (deflate_huff.c) and Zstandard (zstd_enc_lit.c)
 * compressors. */
#pragma once
#include "duop_abi.h"

#define HUFF_MAX_SYMS 286

/* code lengths (at most max_bits, <= 15) of n (<= HUFF_MAX_SYMS) symbols from their frequencies: len[s] = 0 for an unused symbol. At least two codes are
 * always made, as decoders expect: a lone symbol (or none) gets a partner whose frequency becomes one. */
void huff_lengths(uint32_t *freq, uint32_t n, uint8_t *len, uint32_t max_bits);
