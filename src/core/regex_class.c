/* src/core/regex_class.c - sets of characters for regex_parse.c (freestanding C23).
 *
 * Code points below LOW are a bit map, so that both cases of a letter and [^...] are simple there; the rest is a list of ranges. The automaton
 * works on bytes: a set becomes alternatives, each a sequence of byte ranges (UTF-8 keeps the order of the code points, so a range splits
 * into few sequences). */
#include "duop_string.h"
#include "duop_regex_int.h"

#define CP_MAX 0x10FFFFu

static void put(CharClass *c, uint32_t cp) { c->low[cp >> 5] |= 1u << (cp & 31u); }

/* the same letter in the other case, or cp */
static uint32_t other_case(uint32_t cp)
{
    static const struct { uint16_t lo, hi, add; } far[] = {{'A', 'Z', 32}, {0xC0, 0xDE, 32}, {0x391, 0x3A9, 32}, {0x410, 0x42F, 32}, {0x400, 0x40F, 80}};
    static const struct { uint16_t lo, hi; } pairs[] = {{0x100, 0x137}, {0x139, 0x148}, {0x14A, 0x177}, {0x179, 0x17E}, {0x460, 0x481}, {0x48A, 0x4BF}, {0x4D0, 0x52F}};
    if (cp == 0xD7 || cp == 0xF7) return cp;
    for (size_t i = 0; i < sizeof far / sizeof far[0]; i++) {
        if (cp >= far[i].lo && cp <= far[i].hi) return cp + far[i].add;
        if (cp >= (uint32_t)far[i].lo + far[i].add && cp <= (uint32_t)far[i].hi + far[i].add) return cp - far[i].add;
    }
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++)
        if (cp >= pairs[i].lo && cp <= pairs[i].hi) return ((cp - pairs[i].lo) & 1u) ? cp - 1 : cp + 1;
    return cp;
}

bool re_class_add(CharClass *c, uint32_t lo, uint32_t hi, bool nocase)
{
    for (uint32_t cp = lo; cp <= hi && cp < RE_LOW; cp++) {
        put(c, cp);
        if (nocase) put(c, other_case(cp));
    }
    if (hi < RE_LOW) return true;
    if (c->n == RE_HIGH) return false;
    c->high[c->n][0] = lo < RE_LOW ? RE_LOW : lo;
    c->high[c->n++][1] = hi;
    return true;
}

bool re_class_negate(CharClass *c)
{
    CharClass was = *c;
    uint32_t from = RE_LOW;
    for (size_t i = 0; i < RE_LOW / 32; i++) c->low[i] = ~was.low[i];
    c->n = 0;
    for (;;) {                                                         /* the lowest range that ends behind `from` */
        int best = -1;
        for (int i = 0; i < was.n; i++)
            if (was.high[i][1] >= from && (best < 0 || was.high[i][0] < was.high[best][0])) best = i;
        uint32_t end = best < 0 ? CP_MAX + 1 : was.high[best][0];
        if (end > from && !re_class_add(c, from, end - 1, false)) return false;
        if (best < 0 || was.high[best][1] >= CP_MAX) return true;
        from = was.high[best][1] + 1;
    }
}

/* one more alternative, the code from `at` on, for what starts at start */
static bool joined(ReProg *p, int start, int at) { return at == start || re_alt(p, start, at); }

static bool emit_range(ReProg *p, int start, uint32_t lo, uint32_t hi)
{
    uint32_t todo[24][2] = {{lo, hi}};
    for (int n = 1; n > 0;) {
        lo = todo[--n][0];
        hi = todo[n][1];
        uint32_t cut = 0;                                              /* the last code point of the first part, when it has to be split */
        if (lo <= 0x7FF && hi > 0x7FF) cut = 0x7FF;
        else if (lo <= 0xFFFF && hi > 0xFFFF) cut = 0xFFFF;
        for (uint32_t bits = 6; !cut && bits <= 18 && hi > 0x7F; bits += 6) {
            uint32_t m = (1u << bits) - 1;
            if ((lo & ~m) == (hi & ~m)) break;
            if (lo & m) cut = lo | m;
            else if ((hi & m) != m) cut = (hi & ~m) - 1;
        }
        if (cut) {
            if (n + 2 > 24) return false;
            todo[n][0] = cut + 1;
            todo[n++][1] = hi;
            todo[n][0] = lo;
            todo[n++][1] = cut;
            continue;
        }
        char a[8], b[8];
        int len = utf8_encode(lo, a), at = p->n;
        (void)utf8_encode(hi, b);
        for (int i = 0; i < len; i++)
            if (!re_emit(p, RE_RANGE, (uint8_t)a[i], (uint8_t)b[i])) return false;
        if (!joined(p, start, at)) return false;
    }
    return true;
}

static bool emit_set(ReProg *p, const uint32_t bits[8])
{
    int i = 0;
    while (i < p->nsets && __builtin_memcmp(p->sets[i], bits, sizeof p->sets[i])) i++;
    if (i == RE_SETS) return false;
    if (i == p->nsets) __builtin_memcpy(p->sets[p->nsets++], bits, sizeof p->sets[i]);
    return re_emit(p, RE_SET, i, 0);
}

bool re_class_emit(ReProg *p, const CharClass *c)
{
    int start = p->n;
    uint32_t set[8] = {c->low[0], c->low[1], c->low[2], c->low[3]};
    if ((set[0] | set[1] | set[2] | set[3]) && !emit_set(p, set)) return false;
    for (uint32_t lead = 2; lead < RE_LOW / 64;) {                      /* two-byte letters: 64 of them share a first byte */
        uint32_t a = c->low[lead * 2], b = c->low[lead * 2 + 1], first = lead++;
        if (!(a | b)) continue;
        while (lead < RE_LOW / 64 && c->low[lead * 2] == a && c->low[lead * 2 + 1] == b) lead++;
        uint32_t next[8] = {[4] = a, [5] = b};
        int at = p->n;
        if (!re_emit(p, RE_RANGE, (int)(0xC0 | first), (int)(0xC0 | (lead - 1))) || !emit_set(p, next) || !joined(p, start, at)) return false;
    }
    if (c->n == 1 && c->high[0][0] == RE_LOW && c->high[0][1] == CP_MAX) {   /* all the rest, as in [^a]: a first byte and what goes on */
        int at = p->n;
        return re_emit(p, RE_RANGE, 0xC0 | (RE_LOW >> 6), 0xFF) && re_more(p) && joined(p, start, at);
    }
    for (int i = 0; i < c->n; i++)
        if (!emit_range(p, start, c->high[i][0], c->high[i][1])) return false;
    return p->n > start || emit_set(p, (const uint32_t[8]){0});         /* nothing fits: a set without a byte */
}
