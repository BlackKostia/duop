/* src/ui/diff_dialog.c - two texts side by side (freestanding C23; include/duop_diff.h).
 *
 * Left the first file, right the second; '-', '+' mark lines only one of them has, '~' a line that was changed. N / P go to the next and the
 * previous difference, counted from what is on the screen; the arrows, pages, Home / End and the wheel scroll, Left / Right move both texts. What
 * looks equal but is not stays visible: a carriage return is shown as U+240D, a last line without '\n' ends in U+2403. */
#include "duop_classes.h"
#include "duop_diff.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct { uint64_t cp, len; } Utf8Dec;
Utf8Dec utf8_decode(const char *s);
int utf8_char_width(uint32_t cp);

enum { TAB = 4, H_STEP = 8, H_MAX = 4096, SHOWN = 1024, ABOVE = 2 };

typedef struct DiffDialog {
    Dialog base;
    TextDiff d;
    uint64_t top;                                                      /* first row on the screen */
    uint32_t cur;                                                      /* the difference N / P went to last */
    int32_t left;                                                      /* columns scrolled to the right */
    char name[2][PATH_MAX];
} DiffDialog;

static void DiffDialog_dtor(Object *self);
static void DiffDialog_layout(Widget *self, int x, int y, int w, int h);
static void DiffDialog_render(Widget *self, void *screen, void *theme);
static int DiffDialog_on_key(Widget *self, void *event);
static int DiffDialog_on_mouse(Widget *self, void *event);

DIALOG_VTBL(DiffDialog_vtbl, "DiffDialog", Dialog_vtbl, sizeof(DiffDialog),
            .base.base.dtor = DiffDialog_dtor, .base.layout = DiffDialog_layout, .base.render = DiffDialog_render,
            .base.on_key = DiffDialog_on_key, .base.on_mouse = DiffDialog_on_mouse,
            .on_confirm = Dialog_on_cancel, .on_cancel = Dialog_on_cancel);

static uint64_t rows_seen(const DiffDialog *v) { return v->base.base.h > 5 ? (uint64_t)(v->base.base.h - 4) : 1; }

static void scroll_to(DiffDialog *v, uint64_t top)
{
    uint64_t seen = rows_seen(v), last = v->d.rows > seen ? v->d.rows - seen : 0;
    v->top = top > last ? last : top;
}

static void go_to(DiffDialog *v, uint32_t hunk)
{
    if (hunk >= v->d.hn) return;
    uint64_t row = v->d.h[hunk].row;
    v->cur = hunk;
    scroll_to(v, row > ABOVE ? row - ABOVE : 0);
}

/* N / P: from the difference they went to last while it is on the screen, else the first / last one that is not above / below the screen */
static void step(DiffDialog *v, bool next)
{
    const DiffHunk *h = &v->d.h[v->cur];
    uint64_t len = h->an > h->bn ? h->an : h->bn;
    if (h->row < v->top + rows_seen(v) && h->row + len > v->top) {
        if (next) go_to(v, v->cur + 1);
        else if (v->cur) go_to(v, v->cur - 1);
        return;
    }
    uint32_t i = 0;
    uint64_t edge = next ? v->top : v->top + rows_seen(v);
    while (i < v->d.hn && v->d.h[i].row < edge) i++;
    if (next) go_to(v, i < v->d.hn ? i : v->d.hn - 1);
    else go_to(v, i ? i - 1 : 0);
}

Dialog *DiffDialog_new(App *app, TextDiff *d, const char *name_a, const char *name_b)
{
    DiffDialog *v = DUOP_NEW(DiffDialog, DiffDialog_vtbl);
    if (!v) {
        text_diff_close(d);
        return nullptr;
    }
    Dialog_init(&v->base, app, i18n_get()->s[LS_diff_title], OP_INFO);
    v->d = *d;
    *d = (TextDiff){};
    (void)str_copy(v->name[0], name_a, PATH_MAX);
    (void)str_copy(v->name[1], name_b, PATH_MAX);
    DiffDialog_layout(&v->base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    go_to(v, 0);
    return &v->base;
}

static void DiffDialog_dtor(Object *self) { text_diff_close(&((DiffDialog *)(void *)self)->d); }

static void DiffDialog_layout(Widget *self, int x, int y, int w, int h)
{
    int dw = w - 2 < 40 ? w : w - 2, dh = h - 2 < 12 ? h : h - 2;
    Widget_layout(self, x + ((w - dw) >> 1), y + ((h - dh) >> 1), dw, dh);
    DiffDialog *v = (DiffDialog *)(void *)self;
    scroll_to(v, v->top);
    dlg_layout_right_buttons(&v->base, i18n_get()->s[LS_dlg_btn_close], nullptr);
}

/* the columns skip .. skip + cols of a line as text for the screen */
static void visible_part(const uint8_t *p, uint64_t n, int skip, int cols, char out[SHOWN])
{
    int col = 0;
    size_t o = 0;
    bool open = !n || p[n - 1] != '\n';                                /* the file ends here, without '\n' */
    if (!open) n--;
    for (uint64_t i = 0; i < n + open && col < skip + cols && o < SHOWN - 8;) {
        uint32_t cp = 0x2403;
        uint64_t used = 1;
        if (i < n) {
            char four[5] = {};
            for (int k = 0; k < 4 && i + (uint64_t)k < n; k++) four[k] = (char)p[i + (uint64_t)k];
            Utf8Dec u = utf8_decode(four);
            cp = u.len ? (uint32_t)u.cp : '.';                         /* a NUL far into the file */
            used = u.len ? u.len : 1;
        }
        i += used;
        int w = 1, tab = cp == '\t' ? TAB - col % TAB : 0;
        if (cp == '\r') cp = 0x240D;
        else if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) cp = '.';
        else w = utf8_char_width(cp);
        if (tab) w = tab;
        if (!w) continue;                                              /* a combining mark: the screen has no place for it */
        if (!tab && col >= skip) {
            o += (size_t)utf8_encode(cp, out + o);
            col += w;
            continue;
        }
        for (; w > 0 && o < SHOWN - 8; w--, col++)                     /* a tab, or a wide character cut by the left edge */
            if (col >= skip) out[o++] = ' ';
    }
    out[o] = 0;
}

typedef struct { int x, w, numw, y; } Column;

static void draw_side(const DiffDialog *v, ScreenBuffer *scr, const Theme *th, int k, const Column *c, const DiffRow *r)
{
    char text[SHOWN], num[24];
    bool changed = r->hunk >= 0;
    int64_t line = r->line[k];
    uint32_t bg = changed ? th->surface_alt : th->dialog_bg, fg = !changed ? th->text : k ? th->ok_fg : th->err_fg;
    ScreenBuffer_set_pen(scr, fg, bg, ATTR_NONE);
    ScreenBuffer_draw_hline(scr, c->x, c->y, c->w, ' ');
    if (line < 0) return;
    size_t nl = u64_to_dec((uint64_t)line + 1, num);
    ScreenBuffer_set_pen(scr, th->muted, bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, c->x + c->numw - (int)nl, c->y, num, c->w);
    if (changed) {
        bool here = r->hunk == (int64_t)v->cur;
        ScreenBuffer_set_pen(scr, here ? th->accent_fg : fg, here ? th->accent : bg, ATTR_BOLD);
        ScreenBuffer_set_cell_pen(scr, c->x + c->numw + 1, c->y, r->line[!k] >= 0 ? '~' : k ? '+' : '-');
    }
    const DiffSide *s = &v->d.s[k];
    int room = c->w - c->numw - 3;
    visible_part(s->p + s->off[line], s->off[line + 1] - s->off[line], v->left, room, text);
    ScreenBuffer_set_pen(scr, fg, bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, c->x + c->numw + 3, c->y, text, room);
}

static void draw_status(const DiffDialog *v, ScreenBuffer *scr, const Theme *th)
{
    const Widget *w = &v->base.base;
    const LangStrings *ls = i18n_get();
    char msg[128];
    size_t at = str_copy(msg, ls->s[LS_diff_count], sizeof msg - 48);
    at += u64_to_dec((uint64_t)v->cur + 1, msg + at);
    msg[at++] = '/';
    (void)u64_to_dec(v->d.hn, msg + at);
    const HitZone *bz = (const HitZone *)(const void *)v->base.btns;
    int x = w->x + 2, y = w->y + w->h - 2, room = (int16_t)bz[0].x1 - x - 1;
    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_BOLD);
    int used = ScreenBuffer_draw_text(scr, x, y, msg, room) + 3;
    ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, x + used, y, ls->s[LS_diff_hint], room - used);
}

static void DiffDialog_render(Widget *self, void *screen, void *theme)
{
    const DiffDialog *v = (const DiffDialog *)(void *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    char num[24];
    Dialog_draw_frame((Dialog *)self, scr, th, i18n_get()->s[LS_dlg_btn_close], nullptr);
    int numw = (int)u64_to_dec(v->d.s[0].n > v->d.s[1].n ? v->d.s[0].n : v->d.s[1].n, num);
    if (numw < 3) numw = 3;
    int half = (self->w - 3) / 2;
    Column c[2] = {{self->x + 1, half, numw, 0}, {self->x + 2 + half, self->w - 3 - half, numw, 0}};
    ScreenBuffer_set_pen(scr, th->dir_fg, th->dialog_bg, ATTR_BOLD);
    for (int k = 0; k < 2; k++) {                                      /* the end of a long path says more than its start */
        const char *name = v->name[k];
        int over = utf8_display_width(name) - (c[k].w - 2);
        while (over > 0 && *name) {
            Utf8Dec u = utf8_decode(name);
            over -= utf8_char_width((uint32_t)u.cp);
            name += u.len;
        }
        (void)ScreenBuffer_draw_text(scr, c[k].x + 1, self->y + 1, name, c[k].w - 2);
    }
    uint64_t seen = rows_seen(v);
    for (uint64_t i = 0; i < seen; i++) {
        int y = self->y + 2 + (int)i;
        if (v->top + i < v->d.rows) {
            DiffRow r = text_diff_row(&v->d, v->top + i);
            for (int k = 0; k < 2; k++) {
                c[k].y = y;
                draw_side(v, scr, th, k, &c[k], &r);
            }
        }
        ScreenBuffer_set_pen(scr, th->border_inactive, th->dialog_bg, ATTR_NONE);
        ScreenBuffer_set_cell_pen(scr, self->x + 1 + half, y, 0x2502);
    }
    draw_status(v, scr, th);
}

static void scroll_by(DiffDialog *v, int64_t rows)
{
    if (rows < 0 && v->top < (uint64_t)-rows) v->top = 0;
    else scroll_to(v, v->top + (uint64_t)rows);
}

static int DiffDialog_on_key(Widget *self, void *event)
{
    DiffDialog *v = (DiffDialog *)(void *)self;
    int64_t page = (int64_t)rows_seen(v);
    switch (((const Event *)event)->lat) {
    case 'n': case 'N': step(v, true); break;
    case 'p': case 'P': step(v, false); break;
    case KEY_UP: scroll_by(v, -1); break;
    case KEY_DOWN: scroll_by(v, 1); break;
    case KEY_PGUP: scroll_by(v, -page); break;
    case KEY_PGDN: case ' ': scroll_by(v, page); break;
    case KEY_HOME: v->top = 0; break;
    case KEY_END: scroll_to(v, v->d.rows); break;
    case KEY_LEFT: v->left = v->left > H_STEP ? v->left - H_STEP : 0; break;
    case KEY_RIGHT: if (v->left < H_MAX) v->left += H_STEP; break;
    case KEY_ESC: case KEY_ENTER: case KEY_F10: case 'q': case 'Q': Dialog_on_cancel(&v->base); return 1;
    default: return 0;
    }
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
    return 1;
}

static int DiffDialog_on_mouse(Widget *self, void *event)
{
    DiffDialog *v = (DiffDialog *)(void *)self;
    const Event *e = (const Event *)event;
    if (e->mouse_kind != MACT_WHEEL) return Dialog_on_mouse(self, event);
    scroll_by(v, e->mouse_btn == MOUSE_WHEEL_UP ? -3 : 3);
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
    return 1;
}
