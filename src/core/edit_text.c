/* src/core/edit_text.c - the text of the editor: a table of pieces, and the undo (freestanding C23; include/duop_edit.h).
 *
 * What was read never changes, what is typed is only ever added to a second buffer, and the text is a list of pieces of both. A change replaces
 * some pieces by others; undoing puts the old ones back, so a step costs a few dozen bytes whatever it removed. No piece is longer than CHUNK and each
 * knows its newlines, so finding a line looks into one piece only. All memory a change needs is there before anything is touched. */
#include "duop_edit.h"
#include "duop_oop.h"
#include "duop_pal.h"

#define CHUNK 65536u
#define ADDED (1ull << 63)

typedef struct Piece { uint64_t off; uint32_t len, lines; } Piece;
typedef struct Step { uint64_t at, del, ins, from; size_t old, old_n; bool joined; } Step;      /* from: where ins lies in `add`; old: what was there */

struct EditText {
    char *orig, *add;
    size_t add_n, add_cap;
    Piece *p;
    size_t n, cap;
    uint64_t len, lines;
    Step *step;
    size_t step_n, step_at, step_cap;                                  /* step_at: done, the rest is undone */
    Piece *old;                                                        /* the removed pieces of all steps */
    size_t old_n, old_cap;
    size_t saved;                                                      /* step_at when it was saved, SIZE_MAX: cannot be reached again */
    bool sealed;
    size_t hint;                                                       /* the piece used last and where it begins */
    uint64_t hint_at;
};

static const char *bytes(const EditText *t, uint64_t off) { return off & ADDED ? t->add + (off & ~ADDED) : t->orig + off; }

static uint32_t count(const EditText *t, uint64_t off, uint32_t len) { return (uint32_t)os_mem_count_byte(bytes(t, off), len, '\n'); }

static Piece sub_piece(const EditText *t, const Piece *p, uint32_t from, uint32_t len)
{
    if (!from && len == p->len) return *p;
    return (Piece){p->off + from, len, p->lines ? count(t, p->off + from, len) : 0};
}

static bool room(void *v, size_t *cap, size_t need, size_t size)
{
    void **p = v;
    if (need <= *cap) return true;
    size_t c = *cap * 2 > need ? *cap * 2 : need + 64;
    void *q = mem_realloc(*p, c * size);
    if (!q) return false;
    *p = q;
    *cap = c;
    return true;
}

static size_t cut(const EditText *t, uint64_t off, uint64_t len, Piece *out)
{
    size_t n = 0;
    for (uint32_t k; len; off += k, len -= k) {
        k = len < CHUNK ? (uint32_t)len : CHUNK;
        out[n++] = (Piece){off, k, count(t, off, k)};
    }
    return n;
}

EditText *edit_text_new(char *data, size_t len)
{
    EditText *t = mem_alloc(sizeof *t);
    if (!t) return nullptr;
    mem_zero(t, sizeof *t);
    if (!room(&t->p, &t->cap, len / CHUNK + 2, sizeof *t->p)) {
        mem_free(t);
        return nullptr;
    }
    t->orig = data;
    t->len = len;
    t->n = cut(t, 0, len, t->p);
    for (size_t i = 0; i < t->n; i++) t->lines += t->p[i].lines;
    return t;
}

void edit_text_free(EditText *t)
{
    if (!t) return;
    mem_free(t->orig);
    mem_free(t->add);
    mem_free(t->p);
    mem_free(t->step);
    mem_free(t->old);
    mem_free(t);
}

uint64_t edit_len(const EditText *t) { return t->len; }
uint64_t edit_lines(const EditText *t) { return t->lines; }
void edit_seal(EditText *t) { t->sealed = true; }
bool edit_dirty(const EditText *t) { return t->saved != t->step_at; }

void edit_saved(EditText *t)
{
    t->saved = t->step_at;
    t->sealed = true;
}

/* the piece `at` is in and how far; at the end of the text: n and 0 */
static size_t find(EditText *t, uint64_t at, uint32_t *in)
{
    size_t i = t->hint;
    uint64_t s = t->hint_at;
    while (s > at) s -= t->p[--i].len;
    while (i < t->n && at - s >= t->p[i].len) s += t->p[i++].len;
    t->hint = i;
    t->hint_at = s;
    *in = (uint32_t)(at - s);
    return i;
}

/* the pieces between `at` and at + del, cut to size: how many; written to out when it is given */
static size_t taken(EditText *t, uint64_t at, uint64_t del, Piece *out)
{
    uint32_t a, b;
    if (!del) return 0;
    size_t j = find(t, at + del, &b), i = find(t, at, &a), n = 0;
    for (size_t k = i; k < j + (b > 0); k++) {
        uint32_t from = k == i ? a : 0, to = k == j ? b : t->p[k].len;
        if (out) out[n] = sub_piece(t, &t->p[k], from, to - from);
        n++;
    }
    return n;
}

static bool grows(const Piece *a, const Piece *b) { return (a->off & ADDED) && a->off + a->len == b->off && a->len + b->len <= CHUNK; }

/* del bytes at `at` become the k pieces of ins, which are not among t->p; false: no memory, nothing is changed */
static bool splice(EditText *t, uint64_t at, uint64_t del, const Piece *ins, size_t k)
{
    uint32_t a, b;
    if (!room(&t->p, &t->cap, t->n + k + 2, sizeof *t->p)) return false;
    size_t j = find(t, at + del, &b), i = find(t, at, &a);
    if (!a && i && k && grows(&t->p[i - 1], ins)) {                    /* typing on: the piece in front gets longer */
        a = t->p[--i].len;
        t->hint = i;
        t->hint_at -= a;
    }
    Piece *right = &t->p[t->n + k + 1];                                /* behind everything that is moved */
    uint64_t lines = 0;
    for (size_t x = i; x < j + (b > 0); x++) lines += t->p[x].lines;
    if (b) *right = sub_piece(t, &t->p[j], b, t->p[j].len - b);
    if (a) t->p[i] = sub_piece(t, &t->p[i], 0, a);
    size_t end = j + (b > 0);
    bool one = a && k && grows(&t->p[i], ins);
    size_t to = i + (a && !one) + k + (b > 0);
    mem_move(t->p + to, t->p + end, (t->n - end) * sizeof *t->p);
    t->n = t->n - end + to;
    size_t w = i + (a > 0);
    for (size_t x = 0; x < k; x++) {
        if (x || !one) t->p[w++] = ins[x];
        else {
            t->p[w - 1].len += ins->len;
            t->p[w - 1].lines += ins->lines;
        }
    }
    if (b) t->p[w++] = *right;
    t->lines -= lines;
    for (size_t x = i; x < w; x++) t->lines += t->p[x].lines;
    t->len = t->len - del;
    for (size_t x = 0; x < k; x++) t->len += ins[x].len;
    return true;
}

int edit_replace(EditText *t, uint64_t at, uint64_t del, const char *s, size_t n, bool joined)
{
    if (!del && !n) return 0;
    size_t keep = t->step_at ? t->step[t->step_at - 1].old + t->step[t->step_at - 1].old_n : 0;      /* what is undone is forgotten */
    size_t old_n = taken(t, at, del, nullptr), k = (n + CHUNK - 1) / CHUNK;
    if (!room(&t->add, &t->add_cap, t->add_n + n, 1) || !room(&t->old, &t->old_cap, keep + old_n + k, sizeof *t->old) ||
        !room(&t->step, &t->step_cap, t->step_at + 1, sizeof *t->step) || !room(&t->p, &t->cap, t->n + k + 2, sizeof *t->p)) return -ENOMEM;
    uint64_t from = t->add_n | ADDED;
    if (n) mem_copy(t->add + t->add_n, s, n);
    (void)taken(t, at, del, t->old + keep);
    (void)cut(t, from, n, t->old + keep + old_n);                      /* behind what is kept: for this call only */
    (void)splice(t, at, del, t->old + keep + old_n, k);                /* there is room */
    t->add_n += n;
    if (t->saved != SIZE_MAX && t->saved > t->step_at) t->saved = SIZE_MAX;
    Step *last = t->step_at ? &t->step[t->step_at - 1] : nullptr;
    if (last && !t->sealed && !joined && !del && last->ins && last->at + last->ins == at && last->from + last->ins == from) {
        last->ins += n;                                                /* typing on: the same step */
    } else {
        t->step[t->step_at++] = (Step){at, del, n, from, keep, old_n, joined};
        keep += old_n;
    }
    t->step_n = t->step_at;
    t->old_n = keep;
    t->sealed = false;
    return 0;
}

bool edit_undo(EditText *t, uint64_t *at)
{
    bool any = false;
    t->sealed = true;
    while (t->step_at) {
        const Step *s = &t->step[t->step_at - 1];
        if (!splice(t, s->at, s->ins, t->old + s->old, s->old_n)) break;
        t->step_at--;
        *at = s->at + s->del;
        any = true;
        if (!s->joined) break;
    }
    return any;
}

bool edit_redo(EditText *t, uint64_t *at)
{
    bool any = false;
    t->sealed = true;
    while (t->step_at < t->step_n && (!any || t->step[t->step_at].joined)) {
        const Step *s = &t->step[t->step_at];
        size_t k = (size_t)((s->ins + CHUNK - 1) / CHUNK);
        if (!room(&t->old, &t->old_cap, t->old_n + k, sizeof *t->old)) break;
        (void)cut(t, s->from, s->ins, t->old + t->old_n);
        if (!splice(t, s->at, s->del, t->old + t->old_n, k)) break;
        t->step_at++;
        *at = s->at + s->ins;
        any = true;
    }
    return any;
}

const uint8_t *edit_chunk(EditText *t, uint64_t at, size_t *n)
{
    uint32_t in;
    size_t i = find(t, at < t->len ? at : t->len, &in);
    *n = i < t->n ? t->p[i].len - in : 0;
    return i < t->n ? (const uint8_t *)bytes(t, t->p[i].off + in) : nullptr;
}

size_t edit_read(EditText *t, uint64_t at, void *buf, size_t n)
{
    size_t got = 0, k;
    while (got < n) {
        const uint8_t *s = edit_chunk(t, at + got, &k);
        if (!k) break;
        if (k > n - got) k = n - got;
        mem_copy((char *)buf + got, s, k);
        got += k;
    }
    return got;
}

uint64_t edit_line_start(EditText *t, uint64_t line)
{
    if (!line) return 0;
    if (line > t->lines) return t->len;
    uint64_t at = 0;
    size_t i = 0;
    while (line > t->p[i].lines) {
        line -= t->p[i].lines;
        at += t->p[i++].len;
    }
    const char *s = bytes(t, t->p[i].off);
    size_t in = 0;
    while (line--) in += os_mem_find_byte(s + in, t->p[i].len - in, '\n') + 1;
    return at + in;
}

uint64_t edit_line_at(EditText *t, uint64_t at)
{
    uint32_t in;
    size_t i = find(t, at < t->len ? at : t->len, &in);
    uint64_t n = 0;
    for (size_t x = 0; x < i; x++) n += t->p[x].lines;
    return in ? n + count(t, t->p[i].off, in) : n;
}

uint64_t edit_line_end(EditText *t, uint64_t at)
{
    size_t n;
    for (;;) {
        const uint8_t *s = edit_chunk(t, at, &n);
        if (!n) return t->len;
        size_t k = os_mem_find_byte(s, n, '\n');
        if (k < n) return at + k;
        at += n;
    }
}
