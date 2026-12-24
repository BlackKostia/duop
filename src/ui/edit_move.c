/* src/ui/edit_move.c - the cursor of the editor: characters, columns, words, pages and what is selected (freestanding C23; include/duop_edit.h).
 *
 * The cursor stands between characters as they are seen: a letter with its accents, or both bytes of CR LF, is one. A byte that is no UTF-8 is a
 * character of its own and stays as it is in the file. */
#include "edit_window.h"
#include "duop_string.h"

int utf8_char_width(uint32_t cp);

/* the character s begins with, strictly: 0 when it is none */
static uint32_t decode(const uint8_t *s, size_t n, uint32_t *cp)
{
    uint8_t c = s[0];
    uint32_t len = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    if (!len || len > n) return 0;
    uint32_t v = len == 1 ? c : c & (0x7Fu >> len);
    for (uint32_t i = 1; i < len; i++) {
        if ((s[i] & 0xC0) != 0x80) return 0;
        v = v << 6 | (s[i] & 0x3Fu);
    }
    if ((len == 3 && v < 0x800) || (len == 4 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v < 0xE000)) return 0;
    *cp = v;
    return len;
}

EditChar edit_char(EditText *t, uint64_t at)
{
    uint8_t few[4];
    size_t n;
    const uint8_t *s = edit_chunk(t, at, &n);
    if (!n) return (EditChar){0};
    if (n < 4 && s[0] != '\n') {
        n = edit_read(t, at, few, 4);
        s = few;
    }
    if (s[0] == '\n') return (EditChar){'\n', 1, 0};
    if (s[0] == '\r' && n > 1 && s[1] == '\n') return (EditChar){'\n', 2, 0};
    if (s[0] == '\t') return (EditChar){'\t', 1, -1};
    if (s[0] >= 0x20 && s[0] < 0x7F) return (EditChar){s[0], 1, 1};
    uint32_t cp = 0, len = decode(s, n, &cp);
    if (!len || cp < 0xA0) return (EditChar){0, len ? len : 1, 1};
    return (EditChar){cp, len, utf8_char_width(cp)};
}

uint64_t edit_next(EditText *t, uint64_t at)
{
    EditChar c = edit_char(t, at);
    at += c.len;
    if (c.cp == '\n') return at;
    while ((c = edit_char(t, at)).len && !c.w && c.cp != '\n') at += c.len;
    return at;
}

uint64_t edit_prev(EditText *t, uint64_t at)
{
    uint8_t s[4];
    while (at) {
        size_t n = at < 4 ? (size_t)at : 4, k = 1;
        uint32_t cp = 0;
        (void)edit_read(t, at - n, s, n);
        if (s[n - 1] == '\n') return at - (n > 1 && s[n - 2] == '\r' ? 2 : 1);
        while (k <= n && decode(s + n - k, k, &cp) != k) k++;
        if (k > n) return at - 1;
        at -= k;
        if (cp < 0xA0 || utf8_char_width(cp)) break;
    }
    return at;
}

static int64_t after(int64_t col, EditChar c) { return c.w < 0 ? col + EDIT_TAB - col % EDIT_TAB : col + c.w; }

int64_t edit_col(EditText *t, uint64_t begin, uint64_t at)
{
    int64_t col = 0;
    while (begin < at) {
        EditChar c = edit_char(t, begin);
        if (!c.len) break;
        col = after(col, c);
        begin += c.len;
    }
    return col;
}

uint64_t edit_at_col(EditText *t, uint64_t begin, int64_t col)
{
    int64_t x = 0;
    for (;;) {
        EditChar c = edit_char(t, begin);
        if (!c.len || c.cp == '\n') return begin;
        x = after(x, c);
        if (x > col) return begin;
        begin += c.len;
    }
}

bool edit_selection(const EditDialog *v, uint64_t *from, uint64_t *to)
{
    if (v->mark == EDIT_NONE || v->mark == v->cur) return false;
    *from = v->mark < v->cur ? v->mark : v->cur;
    *to = v->mark < v->cur ? v->cur : v->mark;
    return true;
}

int edit_rows(const EditDialog *v)
{
    int n = v->base.base.h - 3;
    return n > 1 ? n : 1;
}

void edit_go(EditDialog *v, uint64_t at, bool select)
{
    if (!select) v->mark = EDIT_NONE;
    else if (v->mark == EDIT_NONE) v->mark = v->cur;
    v->cur = at;
    v->want = -1;
}

/* the same column n lines further */
static void by_lines(EditDialog *v, int64_t n, bool select)
{
    uint64_t line = edit_line_at(v->t, v->cur), last = edit_lines(v->t);
    int64_t col = v->want >= 0 ? v->want : edit_col(v->t, edit_line_start(v->t, line), v->cur), to = (int64_t)line + n;
    if (to < 0) to = 0;
    if (to > (int64_t)last) to = (int64_t)last;
    edit_go(v, edit_at_col(v->t, edit_line_start(v->t, (uint64_t)to), col), select);
    v->want = col;
}

/* 0 blanks, 1 signs, 2 letters and digits, 3 the end of a line */
static int kind_of(EditChar c)
{
    if (!c.len || c.cp == '\n') return 3;
    if (c.cp == ' ' || c.cp == '\t') return 0;
    uint32_t low = c.cp | 0x20;
    return c.cp >= 0x80 || c.cp == '_' || (c.cp >= '0' && c.cp <= '9') || (low >= 'a' && low <= 'z') ? 2 : 1;
}

static uint64_t word_right(EditText *t, uint64_t at)
{
    int k = kind_of(edit_char(t, at));
    if (k == 3) return edit_next(t, at);
    while (k && kind_of(edit_char(t, at)) == k) at = edit_next(t, at);
    while (!kind_of(edit_char(t, at))) at = edit_next(t, at);
    return at;
}

static uint64_t word_left(EditText *t, uint64_t at)
{
    uint64_t p = edit_prev(t, at);
    if (kind_of(edit_char(t, p)) == 3) return p;
    while (p && !kind_of(edit_char(t, p))) p = edit_prev(t, p);
    int k = kind_of(edit_char(t, p));
    if (k == 3) return edit_next(t, p);
    while (p) {
        uint64_t q = edit_prev(t, p);
        if (kind_of(edit_char(t, q)) != k) break;
        p = q;
    }
    return p;
}

/* the first letter of the line, or its beginning when the cursor is there already */
static uint64_t home(EditDialog *v)
{
    uint64_t begin = edit_line_start(v->t, edit_line_at(v->t, v->cur)), at = begin;
    while (!kind_of(edit_char(v->t, at))) at++;
    return v->cur == at ? begin : at;
}

static uint64_t line_tail(EditText *t, uint64_t at)
{
    uint64_t end = edit_line_end(t, at);
    return end > at && end < edit_len(t) && edit_char(t, end - 1).len == 2 && edit_char(t, end - 1).cp == '\n' ? end - 1 : end;
}

bool edit_move_key(EditDialog *v, const Event *e)
{
    bool sel = (e->mods & MOD_SHIFT) != 0, ctrl = (e->mods & MOD_CTRL) != 0;
    uint64_t from, to;
    EditText *t = v->t;
    switch (e->key) {
    case KEY_LEFT:
        if (!sel && !ctrl && edit_selection(v, &from, &to)) edit_go(v, from, false);
        else edit_go(v, ctrl ? word_left(t, v->cur) : edit_prev(t, v->cur), sel);
        return true;
    case KEY_RIGHT:
        if (!sel && !ctrl && edit_selection(v, &from, &to)) edit_go(v, to, false);
        else edit_go(v, ctrl ? word_right(t, v->cur) : edit_next(t, v->cur), sel);
        return true;
    case KEY_UP: by_lines(v, -1, sel); return true;
    case KEY_DOWN: by_lines(v, 1, sel); return true;
    case KEY_PGUP: by_lines(v, 1 - (int64_t)edit_rows(v), sel); return true;
    case KEY_PGDN: by_lines(v, (int64_t)edit_rows(v) - 1, sel); return true;
    case KEY_HOME: edit_go(v, ctrl ? 0 : home(v), sel); return true;
    case KEY_END: edit_go(v, ctrl ? edit_len(t) : line_tail(t, v->cur), sel); return true;
    default: return false;
    }
}
