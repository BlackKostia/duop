/* src/ui/dialog_input.c - InputDialog subclass of Dialog (text entry modal)
 * (freestanding C23; replaces src/ui/dialogs_input.s, kept as tests/harness/dialogs_input_reference.s). */
#include "duop_classes.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct { uint64_t cp, len; } Utf8Dec;
Utf8Dec utf8_decode(const char *s);
int utf8_char_width(uint32_t cp);

static void InputDialog_layout(Widget *self, int x, int y, int w, int h);
static void InputDialog_render(Widget *self, void *screen, void *theme);

DIALOG_VTBL(InputDialog_vtbl, "InputDialog", Dialog_vtbl, sizeof(InputDialog),
            .base.layout = InputDialog_layout, .base.render = InputDialog_render,
            .base.on_key = InputDialog_on_key);

InputDialog *InputDialog_new(App *app, const char *title, const char *prompt,
                             const char *initial_text, uint32_t op_tag)
{
    InputDialog *id = DUOP_NEW(InputDialog, InputDialog_vtbl);
    if (!id) return nullptr;

    Dialog_init(&id->base, app, title, op_tag);
    (void)str_copy((char *)id->prompt, prompt, sizeof id->prompt);

    if (initial_text) {
        uint64_t n = str_copy((char *)id->buf, initial_text, INPUT_MAX);
        id->len = (uint32_t)n;
        id->cursor = (uint32_t)n;
    }

    InputDialog_layout(&id->base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    return id;
}

static void InputDialog_layout(Widget *self, int x, int y, int w, int h)
{
    int dw = w - 6;
    if (dw > 68) dw = 68;
    if (dw < 36) dw = w;

    int dh = 9;
    if (dh > h) dh = h;

    int dx = x + ((w - dw) >> 1);
    int dy = y + ((h - dh) >> 1);

    Widget_layout(self, dx, dy, dw, dh);
    const LangStrings *ls = i18n_get();
    dlg_layout_center_buttons((Dialog *)self, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
}

/* the screen columns of buf[from .. to) */
static int id_cols(const InputDialog *id, uint32_t from, uint32_t to)
{
    int cols = 0;
    while (from < to) {
        Utf8Dec c = utf8_decode((const char *)id->buf + from);
        if (!c.len) break;
        from += (uint32_t)c.len;
        cols += utf8_char_width((uint32_t)c.cp);
    }
    return cols;
}

/* the line that is typed, scrolled so that the cursor shows; the cursor itself when the line has the focus */
void InputDialog_draw_field(InputDialog *id, ScreenBuffer *scr, const Theme *th, int fx, int fy, int field_w, bool focused)
{
    ScreenBuffer_set_pen(scr, th->text, th->surface_alt, ATTR_NONE);
    ScreenBuffer_draw_hline(scr, fx, fy, field_w, ' ');

    if (id->cursor < id->scroll) id->scroll = id->cursor;
    while (id_cols(id, id->scroll, id->cursor) > field_w - 2 && id->scroll < id->cursor)
        do id->scroll++; while (id->scroll < id->cursor && (id->buf[id->scroll] & 0xC0) == 0x80);

    (void)ScreenBuffer_draw_text(scr, fx, fy, (const char *)(id->buf + id->scroll), field_w);

    if (!focused) return;
    Utf8Dec under = utf8_decode((const char *)id->buf + id->cursor);
    char ch[8] = " ";
    if (under.len) mem_copy(ch, id->buf + id->cursor, (size_t)under.len);
    ScreenBuffer_set_pen(scr, th->accent_fg, th->accent, ATTR_BOLD);
    int rel = id_cols(id, id->scroll, id->cursor);
    if (rel < field_w) (void)ScreenBuffer_draw_text(scr, fx + rel, fy, ch, field_w - rel);
}

static void InputDialog_render(Widget *self, void *screen, void *theme)
{
    InputDialog *id = (InputDialog *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();

    Dialog_draw_frame(&id->base, scr, th, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);

    int field_w = id->base.base.w - 6;
    int fx = id->base.base.x + 3;
    int fy = id->base.base.y + 4;

    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, fx, id->base.base.y + 2,
                                 (const char *)id->prompt, field_w);

    InputDialog_draw_field(id, scr, th, fx, fy, field_w, true);
}
