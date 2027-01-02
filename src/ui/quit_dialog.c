/* src/ui/quit_dialog.c - F10 while jobs run: stay, go on in the background, or cancel them (freestanding C23; include/duop_ui.h).
 *
 * Three lines, one below the other, the harmless one chosen first. OP_QUIT hands the choice to App_quit_done. */
#include "duop_classes.h"
#include "duop_keys.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define LINES 3

typedef struct QuitDialog {
    Dialog base;
    char detail[256];
    bool kills;
} QuitDialog;

static void QuitDialog_layout(Widget *self, int x, int y, int w, int h);
static void QuitDialog_render(Widget *self, void *screen, void *theme);
static int QuitDialog_on_key(Widget *self, void *event);
static int QuitDialog_on_mouse(Widget *self, void *event);

DIALOG_VTBL(QuitDialog_vtbl, "QuitDialog", Dialog_vtbl, sizeof(QuitDialog),
            .base.layout = QuitDialog_layout, .base.render = QuitDialog_render,
            .base.on_key = QuitDialog_on_key, .base.on_mouse = QuitDialog_on_mouse);

Dialog *QuitDialog_new(App *app, const char *detail, uint32_t waiting, bool kills)
{
    QuitDialog *d = DUOP_NEW(QuitDialog, QuitDialog_vtbl);
    if (!d) return nullptr;
    Dialog_init(&d->base, app, i18n_get()->s[LS_app_title_quit_task], OP_QUIT);
    (void)str_copy(d->detail, detail, sizeof d->detail);
    if (waiting) {
        char num[24];
        num[u64_to_dec(waiting, num)] = 0;
        (void)str_cat(d->detail, i18n_get()->s[LS_quit_waiting], sizeof d->detail);
        (void)str_cat(d->detail, num, sizeof d->detail);
    }
    d->kills = kills;
    d->base.focus_btn = QUIT_STAY;
    QuitDialog_layout(&d->base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    return &d->base;
}

uint32_t QuitDialog_choice(const Dialog *d) { return d->focus_btn; }

static const char *label(int i)
{
    static const uint16_t slot[LINES] = {LS_quit_stay, LS_quit_keep, LS_quit_stop};
    return i18n_get()->s[slot[i]];
}

static void QuitDialog_layout(Widget *self, int x, int y, int w, int h)
{
    Dialog *d = (Dialog *)self;
    const int lines = ((const QuitDialog *)self)->kills ? 12 : 10;
    int dw = w - 6 > 68 ? 68 : w - 6 < 34 ? w : w - 6, dh = h < lines ? h : lines;
    Widget_layout(self, x + ((w - dw) >> 1), y + ((h - dh) >> 1), dw, dh);
    HitZone *z = (HitZone *)d->btns;
    d->btn_count = LINES;
    for (int i = 0; i < LINES; i++) {
        int bx = self->x + 3, by = self->y + 5 + i, bw = (int)utf8_display_width(label(i)) + 2;
        if (bw > dw - 6) bw = dw - 6;
        z[i] = (HitZone){(uint16_t)bx, (uint16_t)(bx + bw), (uint16_t)by, (uint16_t)i};
    }
}

static void QuitDialog_render(Widget *self, void *screen, void *theme)
{
    QuitDialog *q = (QuitDialog *)self;
    Dialog *d = &q->base;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();
    const HitZone *z = (const HitZone *)d->btns;
    int x = self->x + 3, w = self->w - 6;

    d->btn_count = 0;                                                  /* the frame alone: it knows two buttons side by side */
    Dialog_draw_frame(d, scr, th, nullptr, nullptr);
    d->btn_count = LINES;
    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, x, self->y + 2, ls->s[LS_app_msg_quit_task], w);
    ScreenBuffer_set_pen(scr, th->warn_fg, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, x, self->y + 3, q->detail, w);
    for (int i = 0; i < LINES; i++) {
        bool on = i == (int)d->focus_btn;
        if (on) ScreenBuffer_set_pen(scr, th->accent_fg, th->accent, ATTR_BOLD);
        else ScreenBuffer_set_pen(scr, th->badge_fg, i == (int)d->hovered_btn ? th->badge_hover_bg : th->badge_bg, ATTR_NONE);
        int bx = (int16_t)z[i].x1, bw = (int16_t)z[i].x2 - bx;
        ScreenBuffer_draw_text_pad(scr, bx, (int16_t)z[i].y, "", bw);
        (void)ScreenBuffer_draw_text(scr, bx + 1, (int16_t)z[i].y, label(i), bw - 2);
    }
    if (!q->kills) return;
    ScreenBuffer_set_pen(scr, th->warn_fg, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, x, self->y + 9, ls->s[LS_quit_kills], w);
    (void)ScreenBuffer_draw_text(scr, x, self->y + 10, ls->s[LS_quit_kills2], w);
}

static void go(Dialog *d, int i)
{
    d->focus_btn = (uint32_t)((i + LINES) % LINES);
    ((App *)(uintptr_t)d->app)->need_redraw = 1;
}

static int QuitDialog_on_key(Widget *self, void *event)
{
    Dialog *d = (Dialog *)self;
    switch (((const Event *)event)->key) {
    case KEY_ESC: DIALOG_CALL(d, on_cancel); break;
    case KEY_ENTER:
        if (d->focus_btn == QUIT_STAY) DIALOG_CALL(d, on_cancel);
        else DIALOG_CALL(d, on_confirm);
        break;
    case KEY_UP: case KEY_LEFT: case KEY_BTAB: go(d, (int)d->focus_btn - 1); break;
    case KEY_DOWN: case KEY_RIGHT: case KEY_TAB: go(d, (int)d->focus_btn + 1); break;
    default: break;
    }
    return 1;
}

static int QuitDialog_on_mouse(Widget *self, void *event)
{
    Dialog *d = (Dialog *)self;
    const Event *e = event;
    const HitZone *z = (const HitZone *)d->btns;
    int hit = -1;
    for (int i = 0; i < LINES; i++)
        if (e->mouse_y == (int16_t)z[i].y && e->mouse_x >= (int16_t)z[i].x1 && e->mouse_x < (int16_t)z[i].x2) hit = i;
    if (e->mouse_kind == MACT_MOVE && (uint32_t)hit != d->hovered_btn) {
        d->hovered_btn = (uint32_t)hit;
        ((App *)(uintptr_t)d->app)->need_redraw = 1;
    } else if (e->mouse_kind == MACT_PRESS && e->mouse_btn == MOUSE_LEFT && hit >= 0) {
        d->focus_btn = (uint32_t)hit;
        if (hit == QUIT_STAY) DIALOG_CALL(d, on_cancel);
        else DIALOG_CALL(d, on_confirm);
    }
    return 1;
}
