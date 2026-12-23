/* src/ui/password_dialog.c - the password of an encrypted archive (freestanding C23; include/duop_ui.h).
 *
 * An InputDialog that draws an asterisk for every character, so the text never reaches the screen buffer, and wipes its line when it goes.
 * OP_PASSWORD hands the text to src/app/app_secret.c. */
#include "duop_classes.h"
#include "duop_crypto.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct PasswordDialog {
    InputDialog in;
    char name[256];                    /* the archive */
    bool wrong, may_skip;
} PasswordDialog;

static void PasswordDialog_dtor(Object *self);
static void PasswordDialog_render(Widget *self, void *screen, void *theme);
static void PasswordDialog_layout(Widget *self, int x, int y, int w, int h);

DIALOG_VTBL(PasswordDialog_vtbl, "PasswordDialog", InputDialog_vtbl, sizeof(PasswordDialog),
            .base.base.dtor = PasswordDialog_dtor, .base.layout = PasswordDialog_layout, .base.render = PasswordDialog_render,
            .base.on_key = InputDialog_on_key);

InputDialog *PasswordDialog_new(App *app, const char *name, bool wrong, bool may_skip)
{
    PasswordDialog *d = DUOP_NEW(PasswordDialog, PasswordDialog_vtbl);
    if (!d) return nullptr;
    Dialog_init(&d->in.base, app, i18n_get()->s[LS_pw_title], OP_PASSWORD);
    (void)str_copy(d->name, name, sizeof d->name);
    d->wrong = wrong;
    d->may_skip = may_skip;
    PasswordDialog_layout(&d->in.base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    return &d->in;
}

static void PasswordDialog_dtor(Object *self)
{
    InputDialog *in = &((PasswordDialog *)(void *)self)->in;
    secret_wipe(in->buf, sizeof in->buf);
    in->len = in->cursor = 0;
}

static void PasswordDialog_layout(Widget *self, int x, int y, int w, int h)
{
    int dw = w - 6 > 68 ? 68 : w - 6 < 36 ? w : w - 6, dh = h < 10 ? h : 10;
    Widget_layout(self, x + ((w - dw) >> 1), y + ((h - dh) >> 1), dw, dh);
    const LangStrings *ls = i18n_get();
    dlg_layout_center_buttons((Dialog *)self, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
}

/* the characters in the first n bytes */
static int chars(const uint8_t *s, uint32_t n)
{
    int c = 0;
    for (uint32_t i = 0; i < n; i++) c += (s[i] & 0xC0) != 0x80;
    return c;
}

static void PasswordDialog_render(Widget *self, void *screen, void *theme)
{
    PasswordDialog *d = (PasswordDialog *)(void *)self;
    InputDialog *in = &d->in;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();
    Dialog_draw_frame(&in->base, scr, th, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
    int x = self->x + 3, y = self->y + 5, w = self->w - 6;
    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, x, self->y + 2, d->name, w);
    ScreenBuffer_set_pen(scr, d->wrong ? th->err_fg : th->text, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, x, self->y + 4, ls->s[d->wrong ? LS_pw_wrong : LS_pw_prompt], w);
    if (d->may_skip) {
        ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
        (void)ScreenBuffer_draw_text(scr, x, self->y + 6, ls->s[LS_pw_skip], w);
    }
    int all = chars(in->buf, in->len), cur = chars(in->buf, in->cursor), first = cur >= w ? cur - w + 1 : 0;
    ScreenBuffer_set_pen(scr, th->text, th->surface_alt, ATTR_NONE);
    ScreenBuffer_draw_hline(scr, x, y, w, ' ');
    if (all > first) ScreenBuffer_draw_hline(scr, x, y, all - first < w ? all - first : w, '*');
    ScreenBuffer_set_pen(scr, th->accent_fg, th->accent, ATTR_BOLD);
    ScreenBuffer_set_cell_pen(scr, x + cur - first, y, cur < all ? '*' : ' ');
}
