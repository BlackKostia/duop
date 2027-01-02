/* src/ui/attr_dialogs.c - ChmodDialog (clickable rwx, setuid, setgid and sticky bits, octal mode, uid:gid)
 * (freestanding C23; replaces src/ui/attr_dialogs{,_input}.s, kept as
 * tests/harness/attr_dialogs{,_input}_reference.s). */
#include "duop_classes.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

static void ChmodDialog_layout(Widget *self, int x, int y, int w, int h);
static void ChmodDialog_render(Widget *self, void *screen, void *theme);
static int ChmodDialog_on_key(Widget *self, void *event);
static int ChmodDialog_on_mouse(Widget *self, void *event);

DIALOG_VTBL(ChmodDialog_vtbl, "ChmodDialog", Dialog_vtbl, sizeof(ChmodDialog),
            .base.layout = ChmodDialog_layout, .base.render = ChmodDialog_render,
            .base.on_key = ChmodDialog_on_key, .base.on_mouse = ChmodDialog_on_mouse);

ChmodDialog *ChmodDialog_new(App *app, const char *path)
{
    ChmodDialog *d = DUOP_NEW(ChmodDialog, ChmodDialog_vtbl);
    if (!d) return nullptr;

    Dialog_init(&d->base, app, i18n_get()->s[LS_dlg_title_chmod], OP_CHMOD);
    (void)str_copy((char *)d->target_path, path, sizeof d->target_path);

    FileStat st;
    if (os_statat(AT_FDCWD, path, &st, 0) >= 0) {
        d->mode = st.mode & 07777U;
        d->uid = st.uid;
        d->gid = st.gid;
    } else {
        d->mode = 0644U;
    }

    uint64_t n = u64_to_dec(d->uid, (char *)d->owner_buf);
    d->owner_buf[n] = ':';
    n += 1 + u64_to_dec(d->gid, (char *)d->owner_buf + n + 1);
    d->owner_len = (uint32_t)n;

    int tw = app ? (int)app->term_w : 80;
    int th = app ? (int)app->term_h : 24;
    ChmodDialog_layout(&d->base.base, 0, 0, tw, th);
    return d;
}

static void ChmodDialog_layout(Widget *self, int x, int y, int w, int h)
{
    (void)x;
    (void)y;
    int dw = w - 4;
    if (dw > 56) dw = 56;
    if (dw < 40) dw = 40;

    self->w = dw;
    self->h = 10;
    self->x = (w - dw) >> 1;
    self->y = (h - 10) >> 1;

    const LangStrings *ls = i18n_get();
    dlg_layout_right_buttons((Dialog *)self, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
}

static void cd_format_octal(uint32_t mode, char out[5])
{
    out[0] = (char)('0' + ((mode >> 9) & 7));                          /* setuid, setgid, sticky */
    out[1] = (char)('0' + ((mode >> 6) & 7));
    out[2] = (char)('0' + ((mode >> 3) & 7));
    out[3] = (char)('0' + (mode & 7));
    out[4] = '\0';
}

/* Cells 0-8 are rwx of owner, group and others; 9, 10 and 11, one row below, are setuid, setgid and sticky, named on the right of the cell */
enum { CD_RWX = 9, CD_CELLS = 12, CD_SPECIAL_W = 11 };

static uint32_t cd_bit(uint32_t cell) { return 1U << (cell < CD_RWX ? 8 - cell : 20 - cell); }

static int cd_cell_x(const ChmodDialog *d, int i)
{
    return d->base.base.x + 3 + (i < CD_RWX ? i * 2 + (i / 3) * 2 : (i - CD_RWX) * CD_SPECIAL_W);
}

static void cd_draw_bits(const ChmodDialog *d, ScreenBuffer *scr, const Theme *th)
{
    static const char letter[CD_CELLS] DUOP_NOT_STR = "rwxrwxrwxsst";
    static const char *const special[] = {"setuid", "setgid", "sticky"};
    char oct[5];
    cd_format_octal(d->mode, oct);

    ScreenBuffer_set_pen(scr, th->accent, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 35, d->base.base.y + 4, oct, 5);

    for (int i = 0; i < CD_CELLS; i++) {
        int xpos = cd_cell_x(d, i), ypos = d->base.base.y + (i < CD_RWX ? 4 : 5);
        uint32_t ch = (d->mode & cd_bit((uint32_t)i)) ? (uint32_t)(uint8_t)letter[i] : (uint32_t)'-';
        if (i == (int)d->cursor && !d->edit_owner)
            ScreenBuffer_set_pen(scr, th->text, th->cursor_active_bg, ATTR_BOLD);
        else
            ScreenBuffer_set_pen(scr, th->text, th->surface_alt, ATTR_NONE);
        ScreenBuffer_set_cell_pen(scr, xpos, ypos, ch);
        if (i < CD_RWX) continue;
        ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_NONE);
        (void)ScreenBuffer_draw_text(scr, xpos + 2, ypos, special[i - CD_RWX], 6);
    }
}

static void ChmodDialog_render(Widget *self, void *screen, void *theme)
{
    ChmodDialog *d = (ChmodDialog *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();

    Dialog_draw_frame(&d->base, scr, th, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);

    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_NONE);
    const char *base = path_basename((const char *)d->target_path);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 3, d->base.base.y + 2, base, d->base.base.w - 6);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 3, d->base.base.y + 3,
                                 "Owner   Group   Other     Octal:", 36);

    cd_draw_bits(d, scr, th);

    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 3, d->base.base.y + 6, "uid:gid: ", 9);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 12, d->base.base.y + 6,
                                 (const char *)d->owner_buf, 24);
    if (d->edit_owner) {
        ScreenBuffer_set_pen(scr, th->text, th->cursor_active_bg, ATTR_BOLD);
        ScreenBuffer_set_cell_pen(scr, d->base.base.x + 12 + (d->owner_len < 24 ? (int)d->owner_len : 24), d->base.base.y + 6, ' ');
    }

    ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 2, d->base.base.y + d->base.base.h - 2,
                                 ls->s[LS_chm_hint], d->base.base.w - 24);
}

static int cd_edit_owner_key(ChmodDialog *d, uint32_t key)
{
    if (key == KEY_BACKSPACE) {
        if (d->owner_len > 0) {
            d->owner_len--;
            d->owner_buf[d->owner_len] = '\0';
            return 1;
        }
        return 0;
    }
    if (key == ':' || (key >= '0' && key <= '9')) {
        if (d->owner_len < 30) {
            d->owner_buf[d->owner_len++] = (uint8_t)key;
            d->owner_buf[d->owner_len] = '\0';
            return 1;
        }
    }
    return 0;
}

static void cd_toggle(ChmodDialog *d, uint32_t cell)
{
    d->mode ^= cd_bit(cell);
    d->cursor = cell;
    d->edit_owner = 0;
}

/* Up and Down go between the rows: rwx, the special bits, uid:gid */
static int cd_move(ChmodDialog *d, uint32_t key)
{
    if (key == KEY_UP && d->edit_owner) d->edit_owner = 0;
    else if (d->edit_owner) return 0;
    else if (key == KEY_LEFT && d->cursor > 0) d->cursor--;
    else if (key == KEY_RIGHT && d->cursor < CD_CELLS - 1) d->cursor++;
    else if (key == KEY_UP && d->cursor >= CD_RWX) d->cursor = (d->cursor - CD_RWX) * 3;
    else if (key == KEY_DOWN && d->cursor >= CD_RWX) d->edit_owner = 1;
    else if (key == KEY_DOWN) d->cursor = CD_RWX + d->cursor / 3;
    else return 0;
    return 1;
}

static int ChmodDialog_on_key(Widget *self, void *event)
{
    ChmodDialog *d = (ChmodDialog *)self;
    App *app = (App *)(uintptr_t)d->base.app;
    const Event *ev = event;
    uint32_t key = ev->key, lat = ev->mods & (MOD_CTRL | MOD_ALT) ? 0 : ev->lat | 0x20U;     /* lat: the same keys in every layout */

    if (key == KEY_ENTER) { Dialog_on_confirm(&d->base); return 1; }
    if (key == KEY_ESC) { Dialog_on_cancel(&d->base); return 1; }

    int redraw = 1;
    if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) redraw = cd_move(d, key);
    else if (lat == 'u') cd_toggle(d, 9);
    else if (lat == 'g') cd_toggle(d, 10);
    else if (lat == 't') cd_toggle(d, 11);
    else if (lat == 'o') d->edit_owner ^= 1;
    else if (d->edit_owner) redraw = cd_edit_owner_key(d, key);
    else if (key == ' ') cd_toggle(d, d->cursor);
    else if (key >= '1' && key <= '9') cd_toggle(d, key - '1');
    else redraw = 0;

    if (redraw) app->need_redraw = 1;
    return 1;
}

static int ChmodDialog_on_mouse(Widget *self, void *event)
{
    ChmodDialog *d = (ChmodDialog *)self;
    const Event *ev = event;
    int row = ev->mouse_y - d->base.base.y, x = ev->mouse_x;

    if (ev->mouse_kind != MACT_PRESS || ev->mouse_btn != MOUSE_LEFT) return Dialog_on_mouse(self, event);
    for (int i = 0; i < CD_CELLS; i++) {
        int from = cd_cell_x(d, i), w = i < CD_RWX ? 1 : 8;            /* a special bit takes a click on its name too */
        if (row != (i < CD_RWX ? 4 : 5) || x < from || x >= from + w) continue;
        cd_toggle(d, (uint32_t)i);
        ((App *)(uintptr_t)d->base.app)->need_redraw = 1;
        return 1;
    }
    if (row == 6 && x >= d->base.base.x + 3 && x < d->base.base.x + 36) {
        d->edit_owner = 1;
        ((App *)(uintptr_t)d->base.app)->need_redraw = 1;
        return 1;
    }
    return Dialog_on_mouse(self, event);
}
