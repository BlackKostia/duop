/* src/app/app_quick.c - Alt+F: the cursor jumps to the name that begins with what is typed (freestanding C23).
 *
 * The line stands on the lower border of the active pane, and nothing leaves the list, unlike with the filter. Only the keys of the line are
 * taken here. Any other key, or a click, ends the search and then does what it always does, so Enter opens what was found and F5 copies it. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_line.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define QS_MAX 255                                                     /* a name has no more bytes */

static struct {
    uint8_t text[QS_MAX + 2];                                          /* and the '*' that qs_go puts behind it */
    uint32_t len;
    bool on, missed;                                                   /* missed: no name goes on with the letter that was typed last */
    bool again;                                                        /* this key has ended the search: when it is Alt+F, it goes on with the next name */
} g_qs;

static bool qs_fits(const DirModel *m, int32_t i)
{
    const FileEntry *e = DirModel_get_entry((DirModel *)(uintptr_t)m, i);
    if (!e || e->flags & FE_IS_PARENT) return false;
    return ds_glob_ci(path_basename(DirModel_entry_name(m, e)), (const char *)g_qs.text) != 0;     /* a list of results has whole paths */
}

/* the cursor on the first name that fits, from entry `from` on in this direction and round the end: false when there is none */
static bool qs_go(App *app, int32_t from, int dir)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    const DirModel *m = (const DirModel *)(uintptr_t)pane->model;
    int32_t n = (int32_t)m->count, i = from;
    bool found = false;
    g_qs.text[g_qs.len] = '*';
    g_qs.text[g_qs.len + 1] = 0;
    for (int32_t k = 0; k < n && !found; k++, i += dir) {
        i = i < 0 ? n - 1 : i >= n ? 0 : i;
        if (!(found = qs_fits(m, i))) continue;
        pane->cursor = (uint32_t)i;
        FilePane_ensure_visible(pane);
        App_sync_preview(app);
    }
    g_qs.text[g_qs.len] = 0;
    return found;
}

static void qs_next(App *app, int dir)
{
    const FilePane *pane = (const FilePane *)(uintptr_t)app->active_pane;
    (void)qs_go(app, (int32_t)pane->cursor + dir, dir);
}

/* one more letter: the first name for the first one, then on from the cursor. A letter no name goes on with is not taken. */
static void qs_type(App *app, uint32_t key)
{
    const FilePane *pane = (const FilePane *)(uintptr_t)app->active_pane;
    uint32_t was = g_qs.len;
    g_qs.missed = !line_key(g_qs.text, &g_qs.len, QS_MAX, key) || !qs_go(app, was ? (int32_t)pane->cursor : 0, 1);
    if (!g_qs.missed) return;
    g_qs.len = was;
    g_qs.text[was] = 0;
}

void App_cmd_quick_search(App *app)
{
    app->need_redraw = 1;
    if (g_qs.again) {
        g_qs.on = g_qs.len != 0;                                       /* an empty line: Alt+F closes it */
        if (g_qs.on) qs_next(app, 1);
        return;
    }
    g_qs.on = true;
    g_qs.missed = false;
    g_qs.len = 0;
    g_qs.text[0] = 0;
}

void App_quick_end(App *app)
{
    if (g_qs.on) app->need_redraw = 1;
    g_qs.on = false;
}

bool App_quick_key(App *app, const Event *evt)
{
    g_qs.again = false;
    if (!g_qs.on || app->active_dialog) return false;
    uint32_t key = (uint32_t)evt->key;
    bool missed = g_qs.missed;
    app->need_redraw = 1;
    g_qs.missed = false;
    if (line_is_text(key, evt->mods)) qs_type(app, key);
    else if (key == KEY_BACKSPACE && !evt->mods) (void)line_key(g_qs.text, &g_qs.len, QS_MAX, key);
    else if ((key == KEY_DOWN || key == KEY_UP) && !evt->mods && g_qs.len) qs_next(app, key == KEY_DOWN ? 1 : -1);
    else {
        g_qs.on = false;
        g_qs.missed = missed;
        g_qs.again = true;
        return key == KEY_ESC;
    }
    return true;
}

void App_quick_draw(const App *app, ScreenBuffer *scr, const Theme *th)
{
    if (!g_qs.on) return;
    const Widget *w = &((const FilePane *)(uintptr_t)app->active_pane)->base;
    int x = w->x + 2, y = w->y + w->h - 1, room = w->w - 4;
    if (room < 4 || w->h < 6) return;
    ScreenBuffer_set_pen(scr, th->accent_fg, g_qs.missed ? th->err_fg : th->accent, ATTR_BOLD);
    ScreenBuffer_draw_hline(scr, x, y, room, ' ');
    const char *tag = i18n_get()->s[LS_qs_tag];
    int at = utf8_display_width(tag);
    if (at > room / 2) at = 1;                                         /* a narrow pane: the letters are what counts */
    else (void)ScreenBuffer_draw_text(scr, x, y, tag, at);
    at += ScreenBuffer_draw_text(scr, x + at, y, line_end((const char *)g_qs.text, room - at - 1), room - at - 1);
    ScreenBuffer_set_cell_pen(scr, x + at, y, CH_BLOCK_FULL);
}
