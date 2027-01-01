/* src/app/app_search.c - Ctrl+F and Alt+P: where they work, a search that is watched and can be stopped, and what its end means (freestanding C23).
 *
 * The search itself (src/fs/dir_search.c) runs in the interface: about every 100 ms it asks here. Esc stops it; after a moment the status line
 * counts what was found. Keys other than Esc are dropped meanwhile, as in the disk usage scan. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_keys.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define FIRST_WORD_MS 300

static App *g_app;
static int64_t g_began;

bool App_search_refuse(App *app, bool archives)
{
    const DirModel *m = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->active_pane)->model;
    if (m->virtual_mode != 3 && !(archives && m->virtual_mode == 2)) return false;
    App_set_status(app, i18n_get()->s[LS_search_not_here], MSG_WARN);
    return true;
}

static void say(App *app, int slot, int hits, int kind)
{
    char msg[256];
    size_t n = str_copy(msg, i18n_get()->s[slot], sizeof msg - 24);
    msg[n + u64_to_dec((uint64_t)hits, msg + n)] = 0;
    App_set_status(app, msg, kind);
}

static int watch(int hits)
{
    Event evt;
    bool stop = false;
    while (input_poll_event(&evt, 0)) {
        if (evt.type == EVT_RESIZE) App_resized(g_app);
        else if (evt.type == EVT_KEY && evt.key == KEY_ESC) stop = true;
    }
    if (stop) return 1;
    if (os_clock_ms() - g_began >= FIRST_WORD_MS) {
        say(g_app, LS_search_runs, hits, MSG_INFO);
        App_render(g_app);
    }
    return 0;
}

void App_search_begin(App *app)
{
    g_app = app;
    g_began = os_clock_ms();
    g_search_poll = watch;
}

bool App_search_said(App *app, int hits)
{
    g_search_poll = nullptr;
    if (hits < 0) {
        task_status_errno(app, hits);
        return true;
    }
    switch (g_search_end) {
    case SEARCH_STOPPED: say(app, LS_search_stopped, hits, MSG_WARN); return true;
    case SEARCH_FULL: say(app, LS_search_full, hits, MSG_WARN); return true;
    case SEARCH_PARTLY: say(app, LS_search_partly, hits, MSG_WARN); return true;
    default: break;
    }
    if (!hits) return false;
    say(app, LS_search_found, hits, MSG_INFO);
    return true;
}
