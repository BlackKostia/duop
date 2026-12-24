/* src/ui/edit_dialog.c - the window of the editor: opening, keys and mouse, saving, closing (freestanding C23; include/duop_edit.h).
 *
 * While it is open the terminal marks what is pasted, so that a pasted Enter does not indent and a pasted control character does nothing. */
#include "edit_window.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define PASTE_SHOW_MS 100

static void EditDialog_dtor(Object *self);
static void EditDialog_layout(Widget *self, int x, int y, int w, int h);
static int EditDialog_on_key(Widget *self, void *event);
static int EditDialog_on_mouse(Widget *self, void *event);

DIALOG_VTBL(EditDialog_vtbl, "EditDialog", Dialog_vtbl, sizeof(EditDialog),
            .base.base.dtor = EditDialog_dtor, .base.layout = EditDialog_layout, .base.render = EditDialog_render,
            .base.on_key = EditDialog_on_key, .base.on_mouse = EditDialog_on_mouse);

static void marked_paste(bool on)
{
    (void)sys_write_all(1, on ? "\x1b[?2004h" : "\x1b[?2004l", 8);
    input_paste_keys(on);
}

/* how the file ends its lines and what it indents with: the first line that does decides */
static void habits(EditDialog *v)
{
    uint64_t end = edit_line_end(v->t, 0), at = 0;
    v->crlf = end && end < edit_len(v->t) && edit_char(v->t, end - 1).len == 2;
    v->unit = EDIT_TAB;
    for (int i = 0; i < 1000 && at < edit_len(v->t); i++, at = edit_line_end(v->t, at) + 1) {
        int n = 0;
        while (edit_char(v->t, at + (uint64_t)n).cp == ' ') n++;
        EditChar c = edit_char(v->t, at + (uint64_t)n);
        if (!n && c.cp == '\t') return;
        if (n < 2 || n > 8 || c.cp == '\n' || c.cp == '*') continue;   /* " * " goes on a comment */
        v->spaces = true;
        v->unit = n;
        return;
    }
}

int EditDialog_new(App *app, const char *path, const char *title, void (*done)(App *app), Dialog **out)
{
    char *data;
    size_t len;
    *out = nullptr;
    EditDialog *v = DUOP_NEW(EditDialog, EditDialog_vtbl);
    if (!v) return -ENOMEM;
    int r = edit_file_load(path, &v->f, &data, &len);
    if (!r && !(v->t = edit_text_new(data, len))) {
        mem_free(data);
        r = -ENOMEM;
    }
    if (r) {
        mem_free(v);
        return r;
    }
    Dialog_init(&v->base, app, v->title, 0);
    (void)str_copy(v->title, title, sizeof v->title);
    v->done = done;
    v->mark = EDIT_NONE;
    v->want = -1;
    habits(v);
    EditDialog_layout(&v->base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    marked_paste(true);
    *out = &v->base;
    return 0;
}

static void EditDialog_dtor(Object *self)
{
    EditDialog *v = (EditDialog *)(void *)self;
    marked_paste(false);
    edit_text_free(v->t);
    v->t = nullptr;
}

/* the cursor is on the screen; after a long way it is not at its edge */
static void settle(EditDialog *v)
{
    uint64_t line = edit_line_at(v->t, v->cur), rows = (uint64_t)edit_rows(v);
    if (line < v->top || line >= v->top + rows) {
        uint64_t far = line < v->top ? v->top - line : line - v->top - rows + 1;
        if (far > rows) v->top = line > rows / 3 ? line - rows / 3 : 0;
        else v->top = line < v->top ? line : line - rows + 1;
    }
    int64_t col = edit_col(v->t, edit_line_start(v->t, line), v->cur), cols = v->base.base.w - edit_gutter(v);
    if (cols < 4) cols = 4;
    if (col < cols - 1) v->left = 0;
    else if (col < v->left || col >= v->left + cols - 1) v->left = col - cols / 2;
}

static void EditDialog_layout(Widget *self, int x, int y, int w, int h)
{
    Widget_layout(self, x, y, w, h);
    settle((EditDialog *)(void *)self);
}

void edit_close(EditDialog *v)
{
    App *app = (App *)(uintptr_t)v->base.app;
    void (*done)(App *) = v->done;
    App_close_dialog(app, DLG_CANCEL);
    if (done) done(app);
}

void edit_save(EditDialog *v, bool force)
{
    const LangStrings *ls = i18n_get();
    int r = edit_file_save(&v->f, v->t, force);
    if (r == -ESTALE) {
        edit_ask(v, ASK_STALE);
        return;
    }
    if (!r) {
        edit_say(v, MSG_OK, ls->s[LS_ed_saved]);
        if (v->closing) edit_close(v);
        return;
    }
    v->closing = false;
    edit_say(v, MSG_ERR, ls->s[LS_ed_failed]);
    (void)str_cat(v->note, fs_errno_message(r), sizeof v->note);
    if (!v->f.kept[0]) return;
    (void)str_cat(v->note, ls->s[LS_ed_kept], sizeof v->note);
    (void)str_cat(v->note, v->f.kept, sizeof v->note);
}

/* the keys of the window itself */
static bool command(EditDialog *v, const Event *e)
{
    int key = e->lat;
    bool shift = (e->mods & MOD_SHIFT) != 0;
    if (v->pasting) return false;
    if (e->mods & MOD_CTRL) {
        switch (key) {
        case 's': edit_save(v, false); return true;
        case 'f': edit_ask(v, ASK_FIND); return true;
        case 'r': edit_ask(v, ASK_REPLACE); return true;
        case 'g': edit_ask(v, ASK_LINE); return true;
        case 'n': edit_find_go(v, false); return true;
        case 'q': break;
        default: return false;
        }
        key = KEY_F10;
    }
    switch (key) {
    case KEY_F2: edit_save(v, false); return true;
    case KEY_F7: edit_ask(v, ASK_FIND); return true;
    case KEY_F3: edit_find_go(v, shift); return true;
    case KEY_F4: edit_ask(v, ASK_REPLACE); return true;
    case KEY_ESC:
        if (v->mark != EDIT_NONE) {
            v->mark = EDIT_NONE;
            return true;
        }
        break;
    case KEY_F10: break;
    default: return false;
    }
    if (edit_dirty(v->t)) edit_ask(v, ASK_CLOSE);
    else edit_close(v);
    return true;
}

static int EditDialog_on_key(Widget *self, void *event)
{
    EditDialog *v = (EditDialog *)(void *)self;
    const Event *e = event;
    App *app = (App *)(uintptr_t)v->base.app;
    if (e->key == KEY_PASTE || e->key == KEY_PASTE_END) {
        v->pasting = e->key == KEY_PASTE;
        edit_seal(v->t);
        app->need_redraw = 1;
        settle(v);
        return 1;
    }
    if (!v->pasting) v->note[0] = 0;
    if (!edit_ask_key(v, e) && !command(v, e) && (v->pasting || !edit_move_key(v, e))) (void)edit_type_key(v, e);
    if (app->active_dialog != (uint64_t)(uintptr_t)v) return 1;        /* closed */
    int64_t now = sys_clock_ms();
    if (v->pasting && now - v->drawn < PASTE_SHOW_MS) return 1;
    v->drawn = now;
    settle(v);
    app->need_redraw = 1;
    return 1;
}

static int EditDialog_on_mouse(Widget *self, void *event)
{
    EditDialog *v = (EditDialog *)(void *)self;
    const Event *e = event;
    uint64_t last = edit_lines(v->t);
    int row = e->mouse_y - self->y - 1, rows = edit_rows(v), g = edit_gutter(v);
    if (e->mouse_kind == MACT_WHEEL) {
        if (e->mouse_btn == MOUSE_WHEEL_UP) v->top = v->top > 3 ? v->top - 3 : 0;
        else v->top = v->top + 3 < last ? v->top + 3 : last;
    } else if (e->mouse_btn == MOUSE_LEFT && (e->mouse_kind == MACT_PRESS || e->mouse_kind == MACT_DRAG) && !v->ask) {
        bool drag = e->mouse_kind == MACT_DRAG;
        if (row < 0 || row >= rows) {
            if (!drag) return 1;
            row = row < 0 ? -1 : rows;
        }
        int64_t line = (int64_t)v->top + row, col = e->mouse_x - self->x - g + v->left;
        if (line < 0) line = 0;
        if (line > (int64_t)last) line = (int64_t)last;
        edit_seal(v->t);
        edit_go(v, edit_at_col(v->t, edit_line_start(v->t, (uint64_t)line), col > 0 ? col : 0), drag);
        if (drag) settle(v);
    } else {
        return 1;
    }
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
    return 1;
}

void edit_dialog_rescue(Dialog *d)
{
    static char path[PATH_MAX];
    if (!d || !DUOP_IS_INSTANCE(d, EditDialog_vtbl)) return;
    marked_paste(false);
    EditDialog *v = (EditDialog *)(void *)d;
    if (edit_dirty(v->t)) (void)edit_file_rescue(&v->f, v->t, path);
}
