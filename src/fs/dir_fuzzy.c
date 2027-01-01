/* src/fs/dir_fuzzy.c - fuzzy matching scorer of the fuzzy finder (freestanding C23; replaces dir_fuzzy.s). Case-insensitive
 * subsequence match by letters: +2 per matched character, +8 when it directly follows the previous match, +6 at the start of a
 * word (candidate start or after / _ - . space); the total loses one point per four candidate characters consumed. */
#include "duop_fs.h"
#include "duop_string.h"

/* the letter at s as it is compared; its bytes: of a letter without case here one after the other */
static size_t letter(const char *s, uint8_t out[2])
{
    size_t n = str_fold(s, out);
    if (n == 1) out[1] = 0;
    return n;
}

static bool word_start(char prev) { return prev == '/' || prev == '_' || prev == '-' || prev == '.' || prev == ' '; }

int fuzzy_score(const char *query, const char *cand, uint64_t *out_mask)
{
    if (out_mask) *out_mask = 0;
    if (!*query) return 0;
    int score = 0;
    uint32_t idx = 0;
    bool prev_matched = false;
    uint64_t mask = 0;
    size_t n;
    for (const char *c = cand; *query; c += n, idx += ((uint8_t)*c & 0xC0) != 0x80) {
        if (!*c) return -1;                                        /* the query is not a subsequence */
        uint8_t a[2], b[2];
        size_t q = letter(query, a);
        n = letter(c, b);
        if (q != n || a[0] != b[0] || a[1] != b[1]) { prev_matched = false; continue; }
        score += 2;
        if (prev_matched) score += 8;
        if (idx == 0 || word_start(c[-1])) score += 6;
        if (idx < 64) mask |= 1ull << idx;
        prev_matched = true;
        query += q;
    }
    score -= (int)(idx >> 2);
    if (score < 1) score = 1;
    if (out_mask) *out_mask = mask;
    return score;
}
