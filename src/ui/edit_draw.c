/* src/ui/edit_draw.c - the picture of the editor (freestanding C23; include/duop_edit.h).
 *
 * A line is highlighted from its beginning also when only a later part of it is seen: it is drawn at a place left of the window and the numbers go over it.
 * Only in a very long line the highlighting begins at the first column shown. What is selected, and the cursor, are put on the finished cells. */
#include "edit_window.h"
#include "duop_string.h"

#define TEXT_ROOM 16384
#define FROM_START 2000                                                /* columns: further right the beginning is skipped */

int edit_gutter(const EditDialog *v)
{
    char num[24];
    int n = (int)u64_to_dec(edit_lines(v->t) + 1, num);
    return (n < 3 ? 3 : n) + 2;
}

static int64_t step(int64_t col, EditChar c) { return c.w < 0 ? col + EDIT_TAB - col % EDIT_TAB : col + c.w; }

/* the columns from v->left on, `cols` of them, of the line at `at`; where the text put into out begins */
static int64_t line_text(const EditDialog *v, uint64_t at, int64_t cols, char out[TEXT_ROOM])
{
    int64_t col = 0, end = v->left + cols;
    size_t n = 0;
    EditChar c = edit_char(v->t, at);
    while (end > FROM_START && c.len && c.cp != '\n' && step(col, c) <= v->left) {
        col = step(col, c);
        c = edit_char(v->t, at += c.len);
    }
    int64_t begin = col;
    while (c.len && c.cp != '\n' && col < end && n < TEXT_ROOM - 8) {
        int64_t to = step(col, c);
        if (c.w < 0) while (col < to) out[n++] = ' ', col++;
        else n += (size_t)utf8_encode(c.cp ? c.cp : 0xB7, out + n);    /* a control character, a byte that is no UTF-8 */
        col = to;
        c = edit_char(v->t, at += c.len);
    }
    out[n] = 0;
    return begin;
}

static void paint(ScreenBuffer *scr, int y, int64_t from, int64_t to, uint32_t fg, uint32_t bg)
{
    if (y < 0 || y >= scr->height) return;
    for (int64_t x = from < 0 ? 0 : from; x < to && x < scr->width; x++) {
        Cell *c = &scr->back[(int64_t)y * scr->width + x];
        if (fg) c->fg = fg;
        c->bg = bg;
    }
}

/* what is selected in the line [at, end], and the cursor when it is there; x: where column 0 would be */
static void marks(const EditDialog *v, ScreenBuffer *scr, const Theme *th, uint64_t at, uint64_t end, int y, int x0, int64_t x)
{
    uint64_t from, to;
    if (edit_selection(v, &from, &to) && from <= end && to > at) {
        int64_t a = from > at ? edit_col(v->t, at, from) : 0, b = edit_col(v->t, at, to < end ? to : end) + (to > end);
        paint(scr, y, x + a > x0 ? x + a : x0, x + b, 0, th->selected_bg);
    }
    if (v->cur < at || v->cur > end) return;
    int64_t c = x + edit_col(v->t, at, v->cur);
    EditChar ch = edit_char(v->t, v->cur);
    if (c >= x0) paint(scr, y, c, c + (ch.w == 2 ? 2 : 1), th->accent_fg, th->accent);
}

static void draw_text(const EditDialog *v, ScreenBuffer *scr, const Theme *th)
{
    static char text[TEXT_ROOM];
    const Widget *w = &v->base.base;
    int g = edit_gutter(v), x0 = w->x + g, cols = w->w - g;
    uint64_t line = v->top, last = edit_lines(v->t), at = edit_line_start(v->t, line);
    char num[24];
    for (int row = 0; row < edit_rows(v); row++, line++) {
        int y = w->y + 1 + row;
        ScreenBuffer_set_pen(scr, th->text, th->bg, ATTR_NONE);
        ScreenBuffer_draw_hline(scr, w->x, y, w->w, ' ');
        if (line > last) continue;
        uint64_t end = edit_line_end(v->t, at);
        int64_t begin = line_text(v, at, cols, text);
        syntax_draw_line(scr, (int)(x0 + begin - v->left), y, text, (int)(v->left + cols - begin), v->title, th, th->bg);
        marks(v, scr, th, at, end, y, x0, x0 - v->left);
        bool here = v->cur >= at && v->cur <= end;
        ScreenBuffer_set_pen(scr, here ? th->accent : th->muted, th->surface, here ? ATTR_BOLD : ATTR_NONE);
        ScreenBuffer_draw_hline(scr, w->x, y, g, ' ');
        int n = (int)u64_to_dec(line + 1, num);
        num[n] = 0;
        (void)ScreenBuffer_draw_text(scr, w->x + g - 1 - n, y, num, n);
        at = end + 1;
    }
}

/* the name and what is special about the file; at the right the place of the cursor */
static void draw_head(const EditDialog *v, ScreenBuffer *scr, const Theme *th)
{
    const Widget *w = &v->base.base;
    char pos[128];
    uint64_t line = edit_line_at(v->t, v->cur);
    size_t n = str_copy(pos, v->f.readonly ? i18n_get()->s[LS_ed_readonly] : "", 64);
    if (v->crlf) n += str_copy(pos + n, " CRLF ", sizeof pos - n);
    n += str_copy(pos + n, " ", sizeof pos - n);
    n += u64_to_dec(line + 1, pos + n);
    pos[n++] = ':';
    n += u64_to_dec((uint64_t)edit_col(v->t, edit_line_start(v->t, line), v->cur) + 1, pos + n);
    (void)str_copy(pos + n, " ", sizeof pos - n);
    int room = w->w - utf8_display_width(pos) - 3;
    ScreenBuffer_set_pen(scr, th->header_fg, th->header_bg, ATTR_BOLD);
    ScreenBuffer_draw_hline(scr, w->x, w->y, w->w, ' ');
    (void)ScreenBuffer_draw_text(scr, w->x + w->w - utf8_display_width(pos), w->y, pos, w->w);
    ScreenBuffer_set_pen(scr, edit_dirty(v->t) ? th->warn_fg : th->header_fg, th->header_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, w->x + 1, w->y, edit_dirty(v->t) ? "*" : " ", 1);
    const char *s = v->title;                                          /* the end of a long path tells more than its beginning */
    while (*s && (((uint8_t)*s & 0xC0) == 0x80 || utf8_display_width(s) > room)) s++;
    ScreenBuffer_set_pen(scr, th->header_fg, th->header_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, w->x + 2, w->y, s, room);
}

void EditDialog_render(Widget *self, void *screen, void *theme)
{
    const EditDialog *v = (const EditDialog *)(void *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    int foot = self->y + self->h - 1;
    draw_text(v, scr, th);
    draw_head(v, scr, th);
    edit_ask_draw(v, scr, th, foot - 1);
    ScreenBuffer_set_pen(scr, th->muted, th->surface_alt, ATTR_NONE);
    ScreenBuffer_draw_text_pad(scr, self->x, foot, i18n_get()->s[LS_ed_hint], self->w);
}
