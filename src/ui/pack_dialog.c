/* src/ui/pack_dialog.c - the Pack dialog of Alt+F5 (freestanding C23; include/duop_ui.h): the archive to create, the compression level and the
 * patterns to leave out.
 *
 * It is an InputDialog (the archive name is its line, so OP_PACK hands its text to App_pack_confirm as before) with two more rows: the level
 * (store / fast / normal / best: Left / Right or a click steps it) and a second edit line for the patterns, kept in an embedded InputDialog that
 * is only ever used as an edit buffer. Tab / Down and Shift+Tab / Up move between the rows, Enter packs, Esc cancels; a click on a row focuses
 * it. PackDialog_choice finds the dialog again from the confirmed text and reads the two rows back. */
#include "duop_classes.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

enum { ROW_NAME = 3, ROW_LEVEL = 5, ROW_EX_LABEL = 7, ROW_EX = 8, DLG_H = 13, LEVELS = 4 };

typedef struct PackDialog {
    InputDialog in;                    /* the archive name: its buf is the text OP_PACK confirms */
    InputDialog ex;                    /* the patterns: an edit buffer, never a widget of its own */
    uint32_t focus;                    /* 0 name, 1 level, 2 patterns */
    uint32_t level;                    /* 0 store, 1 fast, 2 normal, 3 best */
} PackDialog;

static void PackDialog_layout(Widget *self, int x, int y, int w, int h);
static void PackDialog_render(Widget *self, void *screen, void *theme);
static int PackDialog_on_key(Widget *self, void *event);
static int PackDialog_on_mouse(Widget *self, void *event);

DIALOG_VTBL(PackDialog_vtbl, "PackDialog", InputDialog_vtbl, sizeof(PackDialog),
            .base.layout = PackDialog_layout, .base.render = PackDialog_render,
            .base.on_key = PackDialog_on_key, .base.on_mouse = PackDialog_on_mouse);

static void set_text(InputDialog *e, const char *text)
{
    uint64_t n = text ? str_copy((char *)e->buf, text, INPUT_MAX) : 0;
    e->len = e->cursor = (uint32_t)n;
}

InputDialog *PackDialog_new(App *app, const char *title, const char *prompt, const char *name, uint32_t level, const char *exclude)
{
    PackDialog *d = DUOP_NEW(PackDialog, PackDialog_vtbl);
    if (!d) return nullptr;
    Dialog_init(&d->in.base, app, title, OP_PACK);
    (void)str_copy((char *)d->in.prompt, prompt, sizeof d->in.prompt);
    set_text(&d->in, name);
    set_text(&d->ex, exclude);
    d->ex.base.app = d->in.base.app;
    d->level = level < LEVELS ? level : 2;
    PackDialog_layout(&d->in.base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    return &d->in;
}

bool PackDialog_choice(const char *text, uint32_t *level, const char **exclude)
{
    if (!text) return false;
    const PackDialog *d = (const PackDialog *)(const void *)(text - offsetof(PackDialog, in.buf));
    if (!DUOP_IS_INSTANCE(d, PackDialog_vtbl)) return false;
    *level = d->level;
    *exclude = (const char *)d->ex.buf;
    return true;
}

static void PackDialog_layout(Widget *self, int x, int y, int w, int h)
{
    int dw = w - 6 > 68 ? 68 : w - 6;
    if (dw < 36) dw = w;
    int dh = DLG_H > h ? h : DLG_H;
    Widget_layout(self, x + ((w - dw) >> 1), y + ((h - dh) >> 1), dw, dh);
    const LangStrings *ls = i18n_get();
    dlg_layout_center_buttons((Dialog *)self, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
}

/* one edit line: scrolled so the cursor shows, the cursor drawn when the row has the focus */
static void draw_field(InputDialog *e, ScreenBuffer *scr, const Theme *th, int fx, int fy, int fw, bool focused)
{
    ScreenBuffer_set_pen(scr, th->text, th->surface_alt, ATTR_NONE);
    ScreenBuffer_draw_hline(scr, fx, fy, fw, ' ');
    int cur = (int)e->cursor, scroll = (int)e->scroll;
    if (cur < scroll) scroll = cur;
    else if (cur >= scroll + fw - 1) scroll = cur - fw + 2;
    e->scroll = (uint32_t)(scroll < 0 ? 0 : scroll);
    (void)ScreenBuffer_draw_text(scr, fx, fy, (const char *)(e->buf + e->scroll), fw);
    int rel = cur - (int)e->scroll;
    if (!focused || rel < 0 || rel >= fw) return;
    uint32_t ch = e->buf[e->cursor];
    ScreenBuffer_set_pen(scr, th->accent_fg, th->accent, ATTR_BOLD);
    ScreenBuffer_set_cell_pen(scr, fx + rel, fy, ch ? ch : ' ');
}

static void PackDialog_render(Widget *self, void *screen, void *theme)
{
    PackDialog *d = (PackDialog *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();
    static const uint32_t names[LEVELS] = {LS_pack_lvl_store, LS_pack_lvl_fast, LS_pack_lvl_normal, LS_pack_lvl_best};
    Dialog_draw_frame(&d->in.base, scr, th, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
    int fw = self->w - 6, fx = self->x + 3, y = self->y;
    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, fx, y + ROW_NAME - 1, (const char *)d->in.prompt, fw);
    int lw = ScreenBuffer_draw_text(scr, fx, y + ROW_LEVEL, ls->s[LS_pack_lbl_level], fw);
    (void)ScreenBuffer_draw_text(scr, fx, y + ROW_EX_LABEL, ls->s[LS_pack_lbl_exclude], fw);
    bool lf = d->focus == 1;
    ScreenBuffer_set_pen(scr, lf ? th->accent_fg : th->text, lf ? th->accent : th->surface_alt, lf ? ATTR_BOLD : ATTR_NONE);
    int vx = fx + lw;
    vx += ScreenBuffer_draw_text(scr, vx, y + ROW_LEVEL, "\xe2\x97\x82 ", fw - lw);      /* ◂ value ▸ */
    vx += ScreenBuffer_draw_text(scr, vx, y + ROW_LEVEL, ls->s[names[d->level]], fx + fw - vx);
    (void)ScreenBuffer_draw_text(scr, vx, y + ROW_LEVEL, " \xe2\x96\xb8", fx + fw - vx);
    draw_field(&d->in, scr, th, fx, y + ROW_NAME, fw, d->focus == 0);
    draw_field(&d->ex, scr, th, fx, y + ROW_EX, fw, d->focus == 2);
}

static int PackDialog_on_key(Widget *self, void *event)
{
    PackDialog *d = (PackDialog *)self;
    const Event *e = (const Event *)event;
    uint32_t key = (uint32_t)e->key;
    App *app = (App *)(uintptr_t)d->in.base.app;
    if (key == KEY_ESC || (key == KEY_ENTER && d->in.base.focus_btn == 1)) {
        DIALOG_CALL(d, on_cancel);
        return 1;
    }
    if (key == KEY_ENTER) {
        DIALOG_CALL(d, on_confirm);
        return 1;
    }
    if (key == KEY_TAB || key == KEY_DOWN || key == KEY_BTAB || key == KEY_UP) {
        d->focus = (d->focus + (key == KEY_TAB || key == KEY_DOWN ? 1 : 2)) % 3;
    } else if (d->focus == 1) {
        if (key == KEY_LEFT) d->level = (d->level + LEVELS - 1) % LEVELS;
        else if (key == KEY_RIGHT || key == ' ') d->level = (d->level + 1) % LEVELS;
        else return 1;
    } else {
        return InputDialog_on_key(d->focus ? &d->ex.base.base : self, event);
    }
    app->need_redraw = 1;
    return 1;
}

static int PackDialog_on_mouse(Widget *self, void *event)
{
    PackDialog *d = (PackDialog *)self;
    const Event *e = (const Event *)event;
    int row = e->mouse_y - self->y;
    bool inside = e->mouse_x > self->x && e->mouse_x < self->x + self->w - 1;
    if (e->mouse_kind == MACT_PRESS && e->mouse_btn == MOUSE_LEFT && inside && (row == ROW_NAME || row == ROW_LEVEL || row == ROW_EX)) {
        if (row == ROW_LEVEL) d->level = (d->level + 1) % LEVELS;
        d->focus = row == ROW_NAME ? 0 : row == ROW_LEVEL ? 1 : 2;
        ((App *)(uintptr_t)d->in.base.app)->need_redraw = 1;
        return 1;
    }
    return Dialog_on_mouse(self, event);
}
