/* src/fs/huff_len.c - length-limited Huffman code lengths (freestanding C23; include/duop_huff.h), shared by the DEFLATE and the Zstandard
 * compressors.
 *
 * The lengths come from the usual two-queue Huffman construction over the symbols sorted by frequency (ties by symbol, so the result is
 * deterministic); lengths above the limit are repaired the way zlib repairs them: the surplus is moved to shorter codes level by level and the
 * lengths are dealt out again, the least frequent symbols getting the longest codes. The code stays complete (the Kraft sum is exactly one),
 * which Zstandard needs: the weight of its last symbol is implied by the others. */
#include "duop_huff.h"

static void sort_symbols(uint16_t *sym, uint32_t n, const uint32_t *freq)
{
    for (uint32_t i = 1; i < n; i++) {                                 /* insertion sort: by frequency, then by symbol */
        uint16_t s = sym[i];
        uint32_t j = i;
        while (j && (freq[sym[j - 1]] > freq[s] || (freq[sym[j - 1]] == freq[s] && sym[j - 1] > s))) {
            sym[j] = sym[j - 1];
            j--;
        }
        sym[j] = s;
    }
}

/* the depth of every leaf of the Huffman tree of the sorted symbols (two-queue construction): depth[i] for sym[i] */
__attribute__((noinline)) static void leaf_depths(const uint16_t *sym, uint32_t n, const uint32_t *freq, uint32_t *depth)
{
    uint32_t w[2 * HUFF_MAX_SYMS];
    uint16_t parent[2 * HUFF_MAX_SYMS];
    for (uint32_t i = 0; i < n; i++) w[i] = freq[sym[i]];
    uint32_t leaf = 0, node = n, next = n;                              /* next leaf, next internal node to consume, next internal node to create */
    for (uint32_t made = 0; made + 1 < n; made++) {
        uint32_t pick[2];
        for (int k = 0; k < 2; k++) {
            if (leaf < n && (node >= next || w[leaf] <= w[node])) pick[k] = leaf++;
            else pick[k] = node++;
        }
        w[next] = w[pick[0]] + w[pick[1]];
        parent[pick[0]] = parent[pick[1]] = (uint16_t)next;
        next++;
    }
    uint32_t *dep = w;                                                  /* the weights are no longer needed: the depths take their place */
    dep[next - 1] = 0;
    for (uint32_t k = next - 1; k-- > 0;) dep[k] = dep[parent[k]] + 1;
    for (uint32_t i = 0; i < n; i++) depth[i] = dep[i];
}

void huff_lengths(uint32_t *freq, uint32_t n, uint8_t *len, uint32_t max_bits)
{
    uint16_t sym[HUFF_MAX_SYMS];
    uint32_t cnt = 0;
    for (uint32_t s = 0; s < n; s++) {
        len[s] = 0;
        if (freq[s]) sym[cnt++] = (uint16_t)s;
    }
    for (uint32_t s = 0; cnt < 2 && s < n; s++) {                      /* a lone symbol (or none) gets a partner with a count of one */
        if (!freq[s]) {
            freq[s] = 1;
            sym[cnt++] = (uint16_t)s;
        }
    }
    sort_symbols(sym, cnt, freq);
    uint32_t depth[HUFF_MAX_SYMS], bl_count[16] = {0}, overflow = 0;
    leaf_depths(sym, cnt, freq, depth);
    for (uint32_t i = 0; i < cnt; i++) {
        if (depth[i] > max_bits) {
            depth[i] = max_bits;
            overflow++;
        }
        bl_count[depth[i]]++;
    }
    while (overflow > 0) {                                              /* move the surplus to shorter codes */
        uint32_t bits = max_bits - 1;
        while (!bl_count[bits]) bits--;
        bl_count[bits]--;
        bl_count[bits + 1] += 2;
        bl_count[max_bits]--;
        overflow = overflow > 2 ? overflow - 2 : 0;
    }
    uint32_t idx = 0;
    for (uint32_t bits = max_bits; bits; bits--)                        /* the longest codes go to the least frequent symbols */
        for (uint32_t k = bl_count[bits]; k; k--) len[sym[idx++]] = (uint8_t)bits;
}
