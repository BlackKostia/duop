/* src/ui/edit_prompt.c - the line under the text of the editor: what to look for, by what to replace it, which line, and the questions before
 * something is lost (freestanding C23; include/duop_edit.h). */
#include "edit_window.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

void edit_ask(EditDialog *v, int what)
{
    uint64_t from, to;
    v->ask = what;
    v->note[0] = 0;
    v->in[0] = 0;
    if (what == ASK_WITH) (void)str_copy(v->in, v->with, sizeof v->in);
    if (what != ASK_FIND && what != ASK_REPLACE) return;
    (void)str_copy(v->in, v->find, sizeof v->in);                      /* what is selected in one line, else the last one */
    if (!edit_selection(v, &from, &to) || to - from >= sizeof v->in || edit_line_end(v->t, from) < to) return;
    v->in[edit_read(v->t, from, v->in, (size_t)(to - from))] = 0;
}

/* the place is shown as if it were selected */
static void show(EditDialog *v, uint64_t at)
{
    v->cur = at;
    edit_go(v, at + str_len(v->find), true);
    v->mark = at;
}

static uint64_t look(EditDialog *v, uint64_t from, bool back)
{
    EditFind *f = edit_find_new(v->t, v->find);
    v->wrapped = false;
    if (!f) {
        edit_say_error(v, -ENOMEM);
        return EDIT_NONE;
    }
    uint64_t at = back ? edit_find_prev(f, from) : edit_find_next(f, from);
    if (at == EDIT_NONE && (v->wrapped = back ? from <= edit_len(v->t) : from > 0)) at = back ? edit_find_prev(f, edit_len(v->t) + 1) : edit_find_next(f, 0);
    edit_find_free(f);
    if (at == EDIT_NONE) edit_say(v, MSG_WARN, i18n_get()->s[LS_ed_none]);
    else if (v->wrapped) edit_say(v, MSG_INFO, i18n_get()->s[LS_ed_wrapped]);
    return at;
}

void edit_find_go(EditDialog *v, bool back)
{
    uint64_t from = v->cur, to = v->cur;
    if (!v->find[0]) {
        edit_ask(v, ASK_FIND);
        return;
    }
    (void)edit_selection(v, &from, &to);
    uint64_t at = look(v, back ? from : to, back);
    if (at != EDIT_NONE) show(v, at);
}

/* the next one to be asked about; none left: the end of it */
static void each(EditDialog *v, uint64_t from, bool first)
{
    uint64_t at = look(v, from, false);
    v->ask = ASK_NOTHING;
    if (at == EDIT_NONE) return;
    if (!first && v->wrapped) {
        v->note[0] = 0;
        return;
    }
    v->ask = ASK_EACH;
    show(v, at);
}

static void every(EditDialog *v)
{
    uint64_t n, end = 0;
    v->ask = ASK_NOTHING;
    int r = edit_replace_all(v->t, v->mark, v->find, v->with, &n, &end);
    if (r) {
        edit_say_error(v, r);
        return;
    }
    edit_go(v, end, false);
    edit_say_number(v, LS_ed_replaced, n);
}

static bool each_key(EditDialog *v, int key)
{
    switch (key) {
    case KEY_ENTER: case 'y': case 'Y': case ' ':
        edit_seal(v->t);
        edit_put(v, v->with, str_len(v->with), false);
        edit_seal(v->t);
        each(v, v->cur, false);
        return true;
    case 'n': case 'N': case KEY_DOWN: case KEY_RIGHT: each(v, v->cur, false); return true;
    case 'a': case 'A': every(v); return true;
    case KEY_ESC: case 'q': case 'Q': case KEY_F10: v->ask = ASK_NOTHING; return true;
    default: return true;
    }
}

static void to_line(EditDialog *v)
{
    uint64_t n = 0, last = edit_lines(v->t);
    for (const char *p = v->in; *p >= '0' && *p <= '9' && n <= last; p++) n = n * 10 + (uint64_t)(*p - '0');
    if (!n) return;
    edit_go(v, edit_line_start(v->t, n - 1 < last ? n - 1 : last), false);
}

static void answered(EditDialog *v)
{
    int what = v->ask;
    v->ask = ASK_NOTHING;
    if (what == ASK_LINE) {
        to_line(v);
    } else if (what == ASK_WITH) {
        uint64_t from = v->cur, to;
        (void)str_copy(v->with, v->in, sizeof v->with);
        (void)edit_selection(v, &from, &to);
        each(v, from, true);
    } else if (v->in[0]) {
        (void)str_copy(v->find, v->in, sizeof v->find);
        if (what == ASK_FIND) edit_find_go(v, false);
        else edit_ask(v, ASK_WITH);
    }
}

/* a line is being typed */
static void typed(EditDialog *v, const Event *e)
{
    size_t n = str_len(v->in);
    if (e->key == KEY_ENTER) {
        if (!v->pasting) answered(v);
    } else if (e->key == KEY_ESC || e->key == KEY_F10) {
        v->ask = ASK_NOTHING;
    } else if (e->key == KEY_BACKSPACE) {
        while (n && ((uint8_t)v->in[--n] & 0xC0) == 0x80) {}
        v->in[n] = 0;
    } else if ((e->mods & MOD_CTRL) && e->lat == 'u') {
        v->in[0] = 0;
    } else if ((e->key >= 0x20 && e->key < KEY_UP && !(e->mods & (MOD_CTRL | MOD_ALT))) || e->key == KEY_TAB) {
        char s[8];
        size_t k = (size_t)utf8_encode(e->key == KEY_TAB ? '\t' : (uint32_t)e->key, s);
        if (n + k >= sizeof v->in || (v->ask == ASK_LINE && (e->key < '0' || e->key > '9'))) return;
        mem_copy(v->in + n, s, k);
        v->in[n + k] = 0;
    }
}

/* saving, or not */
static void decide(EditDialog *v, int key)
{
    bool stale = v->ask == ASK_STALE;
    if (key == KEY_ENTER || key == 'y' || key == 'Y' || key == 's' || key == 'S') {
        v->ask = ASK_NOTHING;
        v->closing = v->closing || !stale;
        edit_save(v, stale);
    } else if (!stale && (key == 'n' || key == 'N' || key == 'd' || key == 'D')) {
        edit_close(v);
    } else if (key == KEY_ESC || (stale && (key == 'n' || key == 'N'))) {
        v->ask = ASK_NOTHING;
        v->closing = false;
    }
}

bool edit_ask_key(EditDialog *v, const Event *e)
{
    if (!v->ask) return false;
    if (v->ask == ASK_CLOSE || v->ask == ASK_STALE) {
        if (!v->pasting) decide(v, e->lat);
        return true;
    }
    if (v->ask == ASK_EACH) return v->pasting || each_key(v, e->lat);
    typed(v, e);
    return true;
}

void edit_ask_draw(const EditDialog *v, ScreenBuffer *scr, const Theme *th, int y)
{
    static const uint16_t slot[] = {[ASK_FIND] = LS_ed_find, [ASK_REPLACE] = LS_ed_find, [ASK_WITH] = LS_ed_with, [ASK_EACH] = LS_ed_each,
                                    [ASK_LINE] = LS_ed_line, [ASK_CLOSE] = LS_ed_close, [ASK_STALE] = LS_ed_stale};
    const Widget *w = &v->base.base;
    const uint32_t fg[] = {[MSG_INFO] = th->text, [MSG_OK] = th->ok_fg, [MSG_WARN] = th->warn_fg, [MSG_ERR] = th->err_fg};
    bool line = v->ask && v->ask != ASK_EACH && v->ask != ASK_CLOSE && v->ask != ASK_STALE;
    ScreenBuffer_set_pen(scr, v->ask ? line ? th->text : th->warn_fg : fg[v->note_kind], th->surface, ATTR_BOLD);
    ScreenBuffer_draw_hline(scr, w->x, y, w->w, ' ');
    int x = w->x + 1, room = w->w - 2;
    int k = ScreenBuffer_draw_text(scr, x, y, v->ask ? i18n_get()->s[slot[v->ask]] : v->note, room);
    if (!line) return;
    const char *s = v->in;
    while (*s && (((uint8_t)*s & 0xC0) == 0x80 || utf8_display_width(s) >= room - k)) s++;
    ScreenBuffer_set_pen(scr, th->accent, th->surface, ATTR_NONE);
    k += ScreenBuffer_draw_text(scr, x + k, y, s, room - k);
    ScreenBuffer_set_cell(scr, x + k, y, ' ', th->accent_fg, th->accent);
}
