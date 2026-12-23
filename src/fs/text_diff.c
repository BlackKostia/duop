/* src/fs/text_diff.c - the fewest changed lines between two texts (freestanding C23).
 *
 * Myers' O(ND) search in linear space: the middle of an optimal path is found from both ends, which splits the problem in two; the halves wait
 * on an explicit stack, the smaller one is taken first, so 32 levels are enough for any input. Lines are first replaced by class numbers (equal
 * lines, equal numbers), and a line that the other file does not have at all is a change whatever the rest is: it is left out of the search,
 * which keeps unrelated files cheap and the result minimal. */
#include "duop_diff.h"
#include "duop_oop.h"
#include "duop_pal.h"

#define STACK_MAX 64

typedef struct { const uint8_t *p; uint64_t len; uint32_t hash, in[2]; } Class;   /* in: how many such lines each file has */

typedef struct {
    Class *cls;
    uint32_t cls_n;
    uint32_t *slot;                                                    /* hash table: class + 1, 0 empty */
    uint32_t mask;
    uint32_t *id[2];                                                   /* class of every line; then only of the lines in the search */
    uint32_t *line[2];                                                 /* which line that is */
    uint8_t *chg[2];                                                   /* the line is changed; one more, 0, at the end */
    uint32_t n[2];                                                     /* lines in the search */
    int32_t *fd, *bd;                                                  /* furthest x on every diagonal, forwards and backwards */
    uint64_t work;
} Ctx;

typedef struct { int32_t x0, x1, y0, y1; } Box;

static int index_lines(DiffSide *s)
{
    uint64_t n = s->len ? os_mem_count_byte(s->p, s->len, '\n') + (s->p[s->len - 1] != '\n') : 0;
    if (n > DIFF_MAX_LINES) return DIFF_TOO_BIG;
    s->off = mem_alloc((n + 1) * sizeof *s->off);
    if (!s->off) return -ENOMEM;
    uint64_t at = 0;
    for (uint32_t i = 0; i < n; i++) {                                 /* a file that changes meanwhile cannot lead past len */
        s->off[i] = at;
        size_t e = os_mem_find_byte(s->p + at, s->len - at, '\n');
        at = e >= s->len - at ? s->len : at + e + 1;
    }
    s->off[n] = s->len;
    s->n = (uint32_t)n;
    return DIFF_OK;
}

static uint32_t line_hash(const uint8_t *p, uint64_t n)
{
    uint64_t h = n * 0x9E3779B97F4A7C15ull;
    for (; n >= 8; p += 8, n -= 8) {
        h = (h ^ load_le64(p)) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    while (n--) h = (h ^ *p++) * 0x100000001B3ull;
    h *= 0xC4CEB9FE1A85EC53ull;
    return (uint32_t)(h >> 32);
}

/* the class of a line, a new one when no line was equal to it */
static uint32_t classify(Ctx *c, const uint8_t *p, uint64_t len)
{
    uint32_t h = line_hash(p, len), i = h & c->mask;
    for (; c->slot[i]; i = (i + 1) & c->mask) {
        const Class *k = &c->cls[c->slot[i] - 1];
        c->work++;
        if (k->hash == h && k->len == len && !os_mem_cmp_fast(k->p, p, len)) return c->slot[i] - 1;
    }
    c->cls[c->cls_n] = (Class){p, len, h, {0, 0}};
    c->slot[i] = ++c->cls_n;
    return c->cls_n - 1;
}

static int prepare(Ctx *c, const TextDiff *d)
{
    uint64_t all = (uint64_t)d->s[0].n + d->s[1].n, slots = 16;
    while (slots < all * 2) slots *= 2;
    c->mask = (uint32_t)slots - 1;
    c->cls = mem_alloc((all + 1) * sizeof *c->cls);
    c->slot = mem_alloc(slots * sizeof *c->slot);
    c->fd = mem_alloc((all + 3) * sizeof *c->fd);
    c->bd = mem_alloc((all + 3) * sizeof *c->bd);
    bool ok = c->cls && c->slot && c->fd && c->bd;
    for (int k = 0; k < 2; k++) {
        uint64_t n = (uint64_t)d->s[k].n + 1;
        c->id[k] = mem_alloc(n * sizeof *c->id[k]);
        c->line[k] = mem_alloc(n * sizeof *c->line[k]);
        c->chg[k] = mem_alloc(n);
        ok = ok && c->id[k] && c->line[k] && c->chg[k];
        if (c->chg[k]) mem_zero(c->chg[k], n);
    }
    if (!ok) return -ENOMEM;
    mem_zero(c->slot, slots * sizeof *c->slot);
    for (int k = 0; k < 2; k++) {
        const DiffSide *s = &d->s[k];
        for (uint32_t i = 0; i < s->n && c->work < DIFF_MAX_WORK; i++) {
            c->id[k][i] = classify(c, s->p + s->off[i], s->off[i + 1] - s->off[i]);
            c->cls[c->id[k][i]].in[k]++;
        }
    }
    if (c->work >= DIFF_MAX_WORK) return DIFF_TOO_FAR;
    for (int k = 0; k < 2; k++)
        for (uint32_t i = 0; i < d->s[k].n; i++) {
            if (!c->cls[c->id[k][i]].in[!k]) {
                c->chg[k][i] = 1;
                continue;
            }
            c->id[k][c->n[k]] = c->id[k][i];
            c->line[k][c->n[k]++] = i;
        }
    return DIFF_OK;
}

/* a point on an optimal path through the box, which has a change at both of its ends: false when the work is used up */
static bool middle(Ctx *c, Box b, int32_t *mx, int32_t *my)
{
    const uint32_t *xv = c->id[0], *yv = c->id[1];
    int32_t *fd = c->fd + c->n[1] + 1, *bd = c->bd + c->n[1] + 1;     /* diagonals x - y: -n[1] - 1 .. n[0] + 1 */
    int32_t dmin = b.x0 - b.y1, dmax = b.x1 - b.y0, fmid = b.x0 - b.y0, bmid = b.x1 - b.y1;
    int32_t fmin = fmid, fmax = fmid, bmin = bmid, bmax = bmid;
    bool odd = (fmid - bmid) & 1;
    fd[fmid] = b.x0;
    bd[bmid] = b.x1;
    while (c->work < DIFF_MAX_WORK) {
        if (fmin > dmin) fd[--fmin - 1] = -1; else fmin++;
        if (fmax < dmax) fd[++fmax + 1] = -1; else fmax--;
        for (int32_t d = fmax; d >= fmin; d -= 2) {
            int32_t lo = fd[d - 1], hi = fd[d + 1], from = lo < hi ? hi : lo + 1, x = from;
            while (x < b.x1 && x - d < b.y1 && xv[x] == yv[x - d]) x++;
            c->work += (uint32_t)(x - from) + 1;
            fd[d] = x;
            if (odd && bmin <= d && d <= bmax && bd[d] <= x) { *mx = x; *my = x - d; return true; }
        }
        if (bmin > dmin) bd[--bmin - 1] = INT32_MAX; else bmin++;
        if (bmax < dmax) bd[++bmax + 1] = INT32_MAX; else bmax--;
        for (int32_t d = bmax; d >= bmin; d -= 2) {
            int32_t lo = bd[d - 1], hi = bd[d + 1], from = lo < hi ? lo : hi - 1, x = from;
            while (b.x0 < x && b.y0 < x - d && xv[x - 1] == yv[x - d - 1]) x--;
            c->work += (uint32_t)(from - x) + 1;
            bd[d] = x;
            if (!odd && fmin <= d && d <= fmax && x <= fd[d]) { *mx = x; *my = x - d; return true; }
        }
    }
    return false;
}

static int search(Ctx *c)
{
    Box st[STACK_MAX];
    int n = 0;
    st[n++] = (Box){0, (int32_t)c->n[0], 0, (int32_t)c->n[1]};
    while (n) {
        Box b = st[--n];
        while (b.x0 < b.x1 && b.y0 < b.y1 && c->id[0][b.x0] == c->id[1][b.y0]) b.x0++, b.y0++, c->work++;
        while (b.x0 < b.x1 && b.y0 < b.y1 && c->id[0][b.x1 - 1] == c->id[1][b.y1 - 1]) b.x1--, b.y1--, c->work++;
        if (b.x0 == b.x1 || b.y0 == b.y1) {
            for (; b.x0 < b.x1; b.x0++) c->chg[0][c->line[0][b.x0]] = 1;
            for (; b.y0 < b.y1; b.y0++) c->chg[1][c->line[1][b.y0]] = 1;
            continue;
        }
        int32_t x, y;
        if (!middle(c, b, &x, &y)) return DIFF_TOO_FAR;
        Box lo = {b.x0, x, b.y0, y}, hi = {x, b.x1, y, b.y1};
        bool lo_first = (x - b.x0) + (y - b.y0) < (b.x1 - x) + (b.y1 - y);
        if (n + 2 > STACK_MAX) return DIFF_TOO_FAR;                    /* cannot be: each level at least halves the smaller part */
        st[n++] = lo_first ? hi : lo;
        st[n++] = lo_first ? lo : hi;
    }
    return DIFF_OK;
}

/* the changed lines as hunks; without h only counts them */
static uint32_t hunks(const Ctx *c, TextDiff *d, DiffHunk *h)
{
    uint32_t n = 0, na = d->s[0].n, nb = d->s[1].n;
    uint64_t row = 0;
    for (uint32_t i = 0, k = 0; i < na || k < nb;) {
        DiffHunk x = {i, 0, k, 0, row};
        while (i < na && c->chg[0][i]) i++;
        while (k < nb && c->chg[1][k]) k++;
        x.an = i - x.a;
        x.bn = k - x.b;
        if (x.an || x.bn) {
            if (h) h[n] = x;
            n++;
            row += x.an > x.bn ? x.an : x.bn;
        } else {
            i++, k++, row++;
        }
    }
    d->rows = row;
    return n;
}

int text_diff_run(TextDiff *d)
{
    Ctx c = {};
    d->h = nullptr;
    d->hn = 0;
    d->rows = 0;
    d->s[0].off = d->s[1].off = nullptr;
    int r = index_lines(&d->s[0]);
    if (!r) r = index_lines(&d->s[1]);
    if (!r) r = prepare(&c, d);
    if (!r) r = search(&c);
    if (!r) {
        uint32_t n = hunks(&c, d, nullptr);
        d->h = mem_alloc(((uint64_t)n + 1) * sizeof *d->h);
        if (d->h) d->hn = hunks(&c, d, d->h);
        else r = -ENOMEM;
    }
    for (int k = 0; k < 2; k++) {
        mem_free(c.id[k]);
        mem_free(c.line[k]);
        mem_free(c.chg[k]);
    }
    mem_free(c.cls);
    mem_free(c.slot);
    mem_free(c.fd);
    mem_free(c.bd);
    return r;
}

void text_diff_free(TextDiff *d)
{
    mem_free(d->s[0].off);
    mem_free(d->s[1].off);
    mem_free(d->h);
    d->s[0].off = d->s[1].off = nullptr;
    d->h = nullptr;
    d->hn = 0;
}
