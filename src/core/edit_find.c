/* src/core/edit_find.c - finding and replacing in the text of the editor (freestanding C23; include/duop_edit.h).
 *
 * The text is looked through a window of it. When what is looked for has no capital letter, the window is turned into small letters first: Latin,
 * Cyrillic and the letters of Latin-1, all of which keep their length, so places in the window are places in the text. */
#include "duop_edit.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define WINDOW 65536u

struct EditFind {
    EditText *t;
    uint64_t base;                                                     /* what is in the window */
    size_t got, n;
    bool nocase, end;                                                  /* end: the window reaches the end of the text */
    char what[EDIT_WORD];
    char win[WINDOW];
};

static void small(char *text, size_t n)
{
    uint8_t *s = (uint8_t *)text;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = s[i], d = i + 1 < n ? s[i + 1] : 0;
        if (c >= 'A' && c <= 'Z') s[i] = (uint8_t)(c + 32);
        if (c < 0xC3 || (d & 0xC0) != 0x80) continue;
        if (c == 0xC3 && d <= 0x9E && d != 0x97) s[i + 1] = (uint8_t)(d + 32);
        if (c == 0xD0 && d < 0xB0) {
            s[i] = d >= 0x90 && d < 0xA0 ? 0xD0 : 0xD1;
            s[i + 1] = (uint8_t)(d < 0x90 ? d + 16 : d < 0xA0 ? d + 32 : d - 32);
        }
        if (c == 0xD2 && d == 0x90) s[i + 1] = 0x91;
        i++;
    }
}

EditFind *edit_find_new(EditText *t, const char *what)
{
    EditFind *f = mem_alloc(sizeof *f);
    if (!f) return nullptr;
    f->t = t;
    f->base = f->got = 0;
    f->end = false;
    f->n = str_copy(f->what, what, sizeof f->what);
    small(f->what, f->n);
    f->nocase = !str_cmp(f->what, what);
    if (!f->nocase) f->n = str_copy(f->what, what, sizeof f->what);
    return f;
}

void edit_find_free(EditFind *f) { mem_free(f); }

static void look(EditFind *f, uint64_t base)
{
    f->base = base;
    f->got = edit_read(f->t, base, f->win, WINDOW);
    f->end = f->got < WINDOW;
    if (f->nocase) small(f->win, f->got);
}

/* the first place in the window from `i` on, or SIZE_MAX */
static size_t in_window(const EditFind *f, size_t i)
{
    while (i + f->n <= f->got) {
        i += os_mem_find_byte(f->win + i, f->got - f->n + 1 - i, f->what[0]);
        if (i + f->n > f->got) break;
        if (!os_mem_cmp_fast(f->win + i, f->what, f->n)) return i;
        i++;
    }
    return SIZE_MAX;
}

uint64_t edit_find_next(EditFind *f, uint64_t from)
{
    if (!f->n) return EDIT_NONE;
    if (!f->got || from < f->base || from >= f->base + f->got) look(f, from);
    for (;;) {
        size_t i = in_window(f, (size_t)(from - f->base));
        if (i != SIZE_MAX) return f->base + i;
        if (f->end || f->got < f->n) return EDIT_NONE;
        uint64_t next = f->base + f->got - f->n;                       /* a letter cut in two at the end was not made small */
        if (next > from) from = next;
        look(f, from);
    }
}

uint64_t edit_find_prev(EditFind *f, uint64_t before)
{
    if (!f->n) return EDIT_NONE;
    while (before) {
        uint64_t base = before > WINDOW / 2 ? before - WINDOW / 2 : 0, last = EDIT_NONE;
        look(f, base);
        for (size_t i = 0; (i = in_window(f, i)) != SIZE_MAX && f->base + i < before; i++) last = f->base + i;
        if (last != EDIT_NONE) return last;
        before = base;
    }
    return EDIT_NONE;
}

typedef struct Out { char *s; size_t n, cap; } Out;

static bool more(Out *o, size_t n)
{
    if (o->n + n <= o->cap) return true;
    size_t cap = (o->n + n) * 2;
    char *s = mem_realloc(o->s, cap);
    if (!s) return false;
    o->s = s;
    o->cap = cap;
    return true;
}

/* everything from the first place to the last is written anew, which is one step however many there are */
int edit_replace_all(EditText *t, uint64_t from, const char *what, const char *with, uint64_t *count, uint64_t *end)
{
    EditFind *f = edit_find_new(t, what);
    Out o = {mem_alloc(WINDOW), 0, WINDOW};
    size_t m = str_len(with);
    uint64_t first = EDIT_NONE, at = from;
    int r = f && o.s ? 0 : -ENOMEM;
    *count = 0;
    while (!r) {
        uint64_t hit = edit_find_next(f, at);
        if (hit == EDIT_NONE) break;
        if (first == EDIT_NONE) first = at = hit;
        size_t gap = (size_t)(hit - at);
        if (!more(&o, gap + m)) {
            r = -ENOMEM;
            break;
        }
        o.n += edit_read(t, at, o.s + o.n, gap);
        mem_copy(o.s + o.n, with, m);
        o.n += m;
        at = hit + f->n;
        (*count)++;
    }
    if (!r && *count) {
        edit_seal(t);
        r = edit_replace(t, first, at - first, o.s, o.n, false);
        edit_seal(t);
        *end = first + o.n;
    }
    mem_free(o.s);
    edit_find_free(f);
    return r;
}
