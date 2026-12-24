/* src/ui/sync_dialog.c - what a synchronisation is going to do, row by row, before anything is done (freestanding C23; include/duop_sync.h).
 *
 * The arrows give a row its direction, M all of them at once. Whatever replaces or deletes something is asked about with its numbers, only Enter agrees. */
#include "duop_app.h"
#include "duop_classes.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sync.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

enum { TOP = 4, BELOW = 5, SIDE_W = 20, ACT_W = 5, MARK_X = 2 };

typedef struct SyncDialog {
    Dialog base;
    SyncPlan *plan;                                                    /* App_sync's */
    SyncCount count;
    int32_t cursor, scroll;
    uint32_t mode;
    bool asking;
    const char *note;
    const char *where[2];
} SyncDialog;

static void SyncDialog_layout(Widget *self, int x, int y, int w, int h);
static void SyncDialog_render(Widget *self, void *screen, void *theme);
static int SyncDialog_on_key(Widget *self, void *event);
static int SyncDialog_on_mouse(Widget *self, void *event);
static void SyncDialog_on_confirm(Dialog *self);

DIALOG_VTBL(SyncDialog_vtbl, "SyncDialog", Dialog_vtbl, sizeof(SyncDialog),
            .base.layout = SyncDialog_layout, .base.render = SyncDialog_render, .base.on_key = SyncDialog_on_key, .base.on_mouse = SyncDialog_on_mouse,
            .on_confirm = SyncDialog_on_confirm);

Dialog *SyncDialog_new(App *app, SyncPlan *plan, const char *left, const char *right)
{
    SyncDialog *v = DUOP_NEW(SyncDialog, SyncDialog_vtbl);
    if (!v) return nullptr;
    Dialog_init(&v->base, app, i18n_get()->s[LS_sync_title], OP_SYNC);
    v->plan = plan;
    v->where[0] = left;
    v->where[1] = right;
    v->count = sync_count(plan);
    SyncDialog_layout(&v->base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    return &v->base;
}

static int rows_seen(const SyncDialog *v)
{
    int n = v->base.base.h - TOP - BELOW;
    return n > 1 ? n : 1;
}

static void move_to(SyncDialog *v, int64_t row)
{
    int n = (int)v->plan->head->rows, seen = rows_seen(v);
    if (row >= n) row = n - 1;
    if (row < 0) row = 0;
    v->cursor = (int)row;
    if (v->scroll > v->cursor) v->scroll = v->cursor;
    if (v->scroll <= v->cursor - seen) v->scroll = v->cursor - seen + 1;
}

static void SyncDialog_layout(Widget *self, int x, int y, int w, int h)
{
    int dw = w - 4 > 140 ? 140 : w - 4 < 60 ? w : w - 4, dh = h - 4 < 14 ? h : h - 4;
    const LangStrings *ls = i18n_get();
    Widget_layout(self, x + ((w - dw) >> 1), y + ((h - dh) >> 1), dw, dh);
    SyncDialog *v = (SyncDialog *)(void *)self;
    move_to(v, v->cursor);
    dlg_layout_right_buttons(&v->base, ls->s[LS_sync_start], ls->s[LS_dlg_btn_close]);
}

/* ---- drawing ---- */

static void add(char *msg, size_t cap, uint16_t slot, uint64_t n)
{
    char num[24];
    num[u64_to_dec(n, num)] = 0;
    if (msg[0]) (void)str_cat(msg, "  ", cap);
    (void)str_cat(msg, i18n_get()->s[slot], cap);
    (void)str_cat(msg, num, cap);
}

/* size and time, or how many files a folder has */
static void side_text(const SyncSide *s, char *out, size_t cap)
{
    char part[32];
    out[0] = 0;
    if (!s->mode) return;
    if ((s->mode & S_IFMT) == S_IFDIR) {
        add(out, cap, LS_sync_files, s->files ? s->files - 1 : 0);
        return;
    }
    if ((s->mode & S_IFMT) == S_IFLNK) {
        (void)str_copy(out, i18n_get()->s[LS_sync_link], cap);
        return;
    }
    (void)format_size((int64_t)s->size, part);
    for (size_t n = str_len(part); n < 6; n++) (void)str_cat(out, " ", cap);
    (void)str_cat(out, part, cap);
    (void)str_cat(out, "  ", cap);
    format_datetime(s->mtime, part);
    (void)str_cat(out, part + 5, cap);                                 /* without the year */
}

static void draw_row(const SyncDialog *v, ScreenBuffer *scr, const Theme *th, int i, int y)
{
    static const char *const sign[] = {"·", "─▶", "◀─", "✕"};
    static char name[PATH_MAX + 2];
    const Widget *w = &v->base.base;
    const SyncRow *r = v->plan->row[i];
    const LangStrings *ls = i18n_get();
    char text[128];
    int name_w = w->w - 2 * SIDE_W - ACT_W - 5, at = w->x + MARK_X + name_w + 1;
    bool here = i == v->cursor, stuck = r->kind == SYNC_KIND || r->kind == SYNC_UNREAD;
    uint32_t bg = here ? th->accent : th->dialog_bg, fg = here ? th->accent_fg : r->act == SYNC_SKIP ? th->muted : th->text;
    ScreenBuffer_set_pen(scr, fg, bg, here ? ATTR_BOLD : ATTR_NONE);
    ScreenBuffer_draw_hline(scr, w->x + 1, y, w->w - 2, ' ');
    (void)str_copy(name, r->name, PATH_MAX);
    if (((r->side[0].mode | r->side[1].mode) & S_IFMT) == S_IFDIR) (void)str_cat(name, "/", sizeof name);
    const char *shown = name;                                          /* the end of a long path tells more than its beginning */
    for (int over = utf8_display_width(name) - name_w; over > 0 && *shown; shown++)
        if (((uint8_t)shown[0] & 0xC0) != 0x80 && utf8_display_width(shown) <= name_w) break;
    (void)ScreenBuffer_draw_text(scr, w->x + MARK_X, y, shown, name_w);
    if (stuck) {
        ScreenBuffer_set_pen(scr, here ? fg : th->warn_fg, bg, ATTR_NONE);
        (void)ScreenBuffer_draw_text(scr, at, y, ls->s[r->kind == SYNC_KIND ? LS_sync_kind : LS_sync_unread], 2 * SIDE_W + ACT_W);
        return;
    }
    side_text(&r->side[0], text, sizeof text);
    (void)ScreenBuffer_draw_text(scr, at, y, text, SIDE_W);
    side_text(&r->side[1], text, sizeof text);
    (void)ScreenBuffer_draw_text(scr, at + SIDE_W + ACT_W, y, text, SIDE_W);
    if (!here) ScreenBuffer_set_pen(scr, r->act == SYNC_DELETE ? th->warn_fg : r->act == SYNC_SKIP ? th->muted : th->accent, bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, at + SIDE_W + 1, y, sign[r->act], ACT_W - 1);
}

/* three lines under the list: what will be done, the question or a word about the last key, the keys */
static void draw_state(const SyncDialog *v, ScreenBuffer *scr, const Theme *th)
{
    const LangStrings *ls = i18n_get();
    const Widget *w = &v->base.base;
    const SyncHead *h = v->plan->head;
    char msg[512] = "", size[32];
    if (v->count.copy) {
        add(msg, sizeof msg, LS_sync_copy, v->count.copy);
        (void)format_size((int64_t)v->count.bytes, size);
        (void)str_cat(msg, " (", sizeof msg);
        (void)str_cat(msg, size, sizeof msg);
        (void)str_cat(msg, ")", sizeof msg);
    }
    if (v->count.replace) add(msg, sizeof msg, LS_sync_replace, v->count.replace);
    if (v->count.del) add(msg, sizeof msg, LS_sync_delete, v->count.del);
    if (!msg[0]) (void)str_copy(msg, ls->s[LS_sync_none], sizeof msg);
    ScreenBuffer_set_pen(scr, v->count.del ? th->warn_fg : th->text, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, w->x + 2, w->y + w->h - 5, msg, w->w - 4);
    msg[0] = 0;
    if (v->asking) {
        if (v->count.del) (void)str_cat(msg, ls->s[LS_sync_ask_del], sizeof msg);
        (void)str_cat(msg, ls->s[LS_sync_ask], sizeof msg);
    } else if (v->note) {
        (void)str_copy(msg, v->note, sizeof msg);
    } else {
        add(msg, sizeof msg, LS_sync_same, h->same);
        if (h->odd) add(msg, sizeof msg, LS_sync_odd, h->odd);
    }
    ScreenBuffer_set_pen(scr, v->asking || v->note ? th->warn_fg : th->muted, th->dialog_bg, v->asking ? ATTR_BOLD : ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, w->x + 2, w->y + w->h - 4, msg, w->w - 4);
    ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, w->x + 2, w->y + w->h - 3, ls->s[LS_sync_hint], w->w - 4);
}

static void SyncDialog_render(Widget *self, void *screen, void *theme)
{
    const SyncDialog *v = (const SyncDialog *)(void *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();
    char msg[256];
    Dialog_draw_frame((Dialog *)self, scr, th, ls->s[LS_sync_start], ls->s[LS_dlg_btn_close]);
    int half = (self->w - 8) / 2;
    ScreenBuffer_set_pen(scr, th->dir_fg, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, self->x + 2, self->y + 1, v->where[0], half);
    (void)ScreenBuffer_draw_text(scr, self->x + 6 + half, self->y + 1, v->where[1], half);
    ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, self->x + 3 + half, self->y + 1, "│", 1);
    (void)str_copy(msg, ls->s[LS_sync_m0 + v->mode], sizeof msg);
    (void)str_cat(msg, " · ", sizeof msg);
    (void)str_cat(msg, ls->s[v->plan->head->content ? LS_sync_by_bytes : LS_sync_by_time], sizeof msg);
    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, self->x + 2, self->y + 2, msg, self->w - 4);
    for (int i = 0; i < rows_seen(v) && v->scroll + i < (int)v->plan->head->rows; i++) draw_row(v, scr, th, v->scroll + i, self->y + TOP + i);
    draw_state(v, scr, th);
}

/* ---- what the user does ---- */

static void act(SyncDialog *v, uint32_t what)
{
    SyncRow *r = v->plan->row[v->cursor];
    if (sync_allowed(r, what)) r->act = (uint8_t)what;
    else v->note = i18n_get()->s[LS_sync_cannot];
    v->count = sync_count(v->plan);
}

static void SyncDialog_on_confirm(Dialog *self)
{
    SyncDialog *v = (SyncDialog *)(void *)self;
    ((App *)(uintptr_t)self->app)->need_redraw = 1;
    if (!v->count.copy && !v->count.del) v->note = i18n_get()->s[LS_sync_none];
    else if (!v->asking && (v->count.del || v->count.replace)) v->asking = true;
    else Dialog_on_confirm(self);
}

static int SyncDialog_on_key(Widget *self, void *event)
{
    SyncDialog *v = (SyncDialog *)(void *)self;
    App *app = (App *)(uintptr_t)v->base.app;
    int key = ((const Event *)event)->lat;
    app->need_redraw = 1;
    v->note = nullptr;
    if (v->asking && key != KEY_ENTER) {                               /* only Enter agrees */
        v->asking = false;
        return 1;
    }
    switch (key) {
    case KEY_UP: move_to(v, v->cursor - 1); break;
    case KEY_DOWN: move_to(v, v->cursor + 1); break;
    case KEY_PGUP: move_to(v, v->cursor - rows_seen(v)); break;
    case KEY_PGDN: move_to(v, v->cursor + rows_seen(v)); break;
    case KEY_HOME: move_to(v, 0); break;
    case KEY_END: move_to(v, INT32_MAX); break;
    case KEY_RIGHT: act(v, SYNC_TO_RIGHT); break;
    case KEY_LEFT: act(v, SYNC_TO_LEFT); break;
    case KEY_DELETE: act(v, SYNC_DELETE); break;
    case ' ':
        act(v, SYNC_SKIP);
        move_to(v, v->cursor + 1);
        break;
    case 'm': case 'M':
        v->mode = (v->mode + 1) % SYNC_MODES;
        sync_mode(v->plan, v->mode);
        v->count = sync_count(v->plan);
        break;
    case 'c': case 'C': App_sync_again(app, !v->plan->head->content); break;      /* v may be gone */
    case KEY_ENTER: SyncDialog_on_confirm(&v->base); break;
    case KEY_ESC: case KEY_F10: case 'q': case 'Q': Dialog_on_cancel(&v->base); break;
    default: break;
    }
    return 1;
}

static int SyncDialog_on_mouse(Widget *self, void *event)
{
    SyncDialog *v = (SyncDialog *)(void *)self;
    const Event *e = (const Event *)event;
    int row = e->mouse_y - self->y - TOP, act_x = self->x + self->w - SIDE_W - ACT_W - 2;
    bool in = row >= 0 && row < rows_seen(v) && v->scroll + row < (int)v->plan->head->rows;
    if (e->mouse_kind == MACT_WHEEL) {
        move_to(v, v->cursor + (e->mouse_btn == MOUSE_WHEEL_UP ? -1 : 1));
    } else if (e->mouse_kind == MACT_PRESS && in) {
        v->asking = false;
        v->note = nullptr;
        move_to(v, v->scroll + row);
        if (e->mouse_x >= act_x && e->mouse_x < act_x + ACT_W) {       /* a click on the arrow: the next thing that can be done */
            uint32_t what = v->plan->row[v->cursor]->act;
            do what = (what + 1) % (SYNC_DELETE + 1);
            while (!sync_allowed(v->plan->row[v->cursor], what));
            act(v, what);
        }
    } else {
        return Dialog_on_mouse(self, event);
    }
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
    return 1;
}
