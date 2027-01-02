/* src/app/app_start.c - the start of the interface: raw mode, the App and its two listings (freestanding C23). A start that cannot
 * go on gives the terminal back and says why on stderr; a folder that cannot be read is an error on the status line, not an empty pane. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_cli.h"
#include "duop_config.h"
#include "duop_keymap.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

enum { ENOTTY_ = 25 };

static void start_refused(int slot, char **envp, int lang)
{
    term_exit_raw();                                                   /* first: the alternate screen would take the message with it */
    const char *part[3] = {"duop: ", i18n_set_lang(lang >= 0 ? lang : i18n_detect_env(envp))->s[slot], "\n"};
    for (int i = 0; i < 3; i++) (void)sys_write_all(STDERR_FD, part[i], str_len(part[i]));
}

/* The constructor drops the result of the first load: one that failed is tried again, and what fails twice is said. */
static void start_listing(App *app, uint64_t pane)
{
    DirModel *m = (DirModel *)(uintptr_t)((FilePane *)(uintptr_t)pane)->model;
    if (m->is_loading || (m->raw_count && !m->load_aborted)) return;
    int r = DirModel_reload(m);
    if (r < 0) task_status_errno(app, r);
}

/* the first thing wrong in duoprc or its keymap, on the status line; an over-long file was already said by App_new */
static void start_config(App *app, char **envp)
{
    keymap_load(envp);
    if (!cfg_diag_count() || g_cfg_warn) return;
    char text[256];
    cli_config_text(text, sizeof text, cfg_diag_get(0));
    (void)str_cat(text, i18n_get()->s[LS_cfg_see_check], sizeof text);
    App_set_status(app, text, MSG_WARN);
}

App *app_start(const char *left, const char *right, char **envp, int lang)
{
    int r = term_enter_raw();
    if (r < 0 && r != -ENOTTY_) {                                      /* keys piped into stdin stay possible */
        start_refused(LS_start_term, envp, lang);
        return nullptr;
    }
    App *app = App_new(left, right, envp, lang);
    if (!app) {
        start_refused(LS_start_nomem, envp, lang);
        return nullptr;
    }
    term_mouse(g_cfg_mouse);                                           /* App_new has read duoprc */
    start_config(app, envp);
    start_listing(app, app->left_pane);
    start_listing(app, app->right_pane);
    return app;
}
