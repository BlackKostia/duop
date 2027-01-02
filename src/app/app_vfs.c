/* src/app/app_vfs.c - the panes of provider packages (virtual_mode 3): folders and files are asked for in the background (freestanding C23).
 *
 * One request at a time, of either pane: a new one takes the place of the old one, the same one again changes nothing, Esc gives it up. Until
 * the answer is there the panes keep what they show and everything else goes on; the status line says what is waited for. An answer is used when
 * no window is open (a question asked about one folder must not be answered about another), and only by a pane that has not moved since. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define VFS_AUX 5                          /* input_set_aux_fd slot */
#define FIRST_WORD_MS 200                  /* a quick answer needs no message */

static struct {
    VfsJob job;
    FilePane *pane;                        /* LIST: who asked */
    void (*done)(App *app, const char *tmp, int err);      /* READ: who gets the file */
    int64_t began, say_at;
    int32_t from_mode;
    bool asking;                           /* the server wants a login and the user is asked: the request waits */
    char uri[PATH_MAX], from[PATH_MAX];    /* what is asked for; what the pane showed */
    char why[512];                         /* the provider's own reason, if it gave one */
    char focus[256];                       /* the entry to put the cursor on */
    bool again[2];                         /* the left, the right pane is out of date */
    char again_focus[256];                 /* for the active one */
} g;

static StatusBar *bar(App *app) { return (StatusBar *)(uintptr_t)app->status_bar; }

static bool our_word(App *app) { return str_starts_with((const char *)bar(app)->msg, i18n_get()->s[LS_vfs_wait]); }

static void unsay(App *app)
{
    if (our_word(app)) bar(app)->msg_expire_ms = 0;
    app->need_redraw = 1;
}

/* "Waiting for the provider, 3 s (Esc gives up): sftp://host/path", over nothing but its own older self */
static void say(App *app, int64_t now)
{
    char msg[512], num[24];
    const LangStrings *ls = i18n_get();
    g.say_at = now + 1000;
    if (bar(app)->msg_expire_ms && !our_word(app)) return;
    num[u64_to_dec((uint64_t)(now - g.began) / 1000, num)] = 0;
    (void)str_copy(msg, ls->s[LS_vfs_wait], sizeof msg);
    (void)str_cat(msg, num, sizeof msg);
    (void)str_cat(msg, ls->s[LS_vfs_wait_end], sizeof msg);
    (void)str_cat(msg, g.uri, sizeof msg);
    App_set_status(app, msg, MSG_INFO);
}

/* the request is over without a result */
static void give_up(App *app, int err)
{
    void (*done)(App *, const char *, int) = g.done;
    input_set_aux_fd(VFS_AUX, -1);
    vfs_job_stop(&g.job);
    g.done = nullptr;
    unsay(app);
    if (done) done(app, nullptr, err);
}

static bool start(App *app, bool read)
{
    g.began = os_clock_ms();
    g.say_at = g.began + FIRST_WORD_MS;
    if (vfs_job_start(&g.job, (char **)(uintptr_t)app->envp, g.uri, read) < 0) {
        App_set_status(app, i18n_get()->s[LS_vfs_err], MSG_ERR);
        return false;
    }
    input_set_aux_fd(VFS_AUX, g.job.fd);
    return true;
}

static bool ask(App *app, const char *uri, bool read)
{
    if (g.job.state != VFS_IDLE) give_up(app, -ECANCELED);
    (void)str_copy(g.uri, uri, PATH_MAX);
    return start(app, read);
}

void App_vfs_list(App *app, FilePane *pane, const char *uri, const char *focus)
{
    const DirModel *m = (const DirModel *)(uintptr_t)pane->model;
    if (g.job.state != VFS_IDLE && !g.done && g.pane == pane && !str_cmp(g.uri, uri)) return;
    NavTab *tab = fp_get_active_tab(pane);
    if (tab) tab->waits = 0;                                       /* what it waited for is not asked for any more; fp_show_tab sets it after this */
    if (!ask(app, uri, false)) return;
    g.pane = pane;
    g.from_mode = (int32_t)m->virtual_mode;
    (void)str_copy(g.from, (const char *)m->path, PATH_MAX);
    (void)str_copy(g.focus, focus ? focus : "", sizeof g.focus);
}

void App_vfs_read(App *app, const char *uri, void (*done)(App *app, const char *tmp, int err))
{
    if (g.job.state != VFS_IDLE && g.done == done && !str_cmp(g.uri, uri)) return;
    if (ask(app, uri, true)) g.done = done;
    else done(app, nullptr, -EIO);
}

static void view(App *app, const char *tmp, int err)
{
    if (err) return;
    App_open_viewer(app, tmp);
    App_view_is_copy(app);
}

void App_vfs_view(App *app, const char *uri) { App_vfs_read(app, uri, view); }

bool App_vfs_goto(App *app, FilePane *pane, const char *text)
{
    const char *p = text;
    while (*p && *p != ':' && *p != '/') p++;
    if (p == text || !str_starts_with(p, "://") || !vfs_job_known((char **)(uintptr_t)app->envp, text)) return false;
    App_vfs_list(app, pane, text, nullptr);
    return true;
}

void App_vfs_refresh(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (m->virtual_mode != 3) return;
    const FileEntry *fe = FilePane_get_selected_entry(pane);
    App_vfs_list(app, pane, (const char *)m->path, fe ? DirModel_entry_name(m, fe) : nullptr);
}

bool App_vfs_cancel(App *app)
{
    g.again[0] = g.again[1] = false;
    if (g.job.state == VFS_IDLE) return false;
    give_up(app, -ECANCELED);
    task_status_errno(app, -ECANCELED);
    return true;
}

static void show_folder(App *app)
{
    FilePane *pane = g.pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if ((int32_t)m->virtual_mode != g.from_mode || str_cmp((const char *)m->path, g.from)) return;      /* it shows something else by now */
    bool same = !str_cmp((const char *)m->path, g.uri);
    const NavTab *tab = FilePane_tab_due(pane);
    if (pkg_vfs_fill(m, g.uri, g.job.buf, g.job.len) < 0) {
        task_status_errno(app, -ENOMEM);
        return;
    }
    if (tab) FilePane_tab_came(pane, tab);
    intptr_t at = g.focus[0] ? DirModel_find_by_name(m, g.focus) : 0;
    if (at > 0) pane->cursor = (uint32_t)at;
    else if (!same || !m->count) pane->cursor = 0;
    else if (pane->cursor >= m->count) pane->cursor = (uint32_t)m->count - 1;      /* the entry is gone: the cursor stays where it was */
    if (!same) pane->scroll = 0;
    FilePane_ensure_visible(pane);
    App_sync_preview(app);
}

/* the server would have asked for something: may ssh ask here? */
static void offer_login(App *app)
{
    const LangStrings *ls = i18n_get();
    g.asking = true;
    app->active_dialog = (uint64_t)(uintptr_t)ConfirmDialog_new(app, ls->s[LS_sftp_login_title], ls->s[LS_sftp_login_ask], g.why, OP_SFTP_LOGIN);
    unsay(app);
}

static void refused(App *app)
{
    g.asking = false;
    give_up(app, -EIO);
    App_set_status(app, g.why, MSG_ERR);
}

void App_vfs_login(App *app)
{
    const LangStrings *ls = i18n_get();
    bool read = g.done != nullptr;
    bool in = sftp_login((char **)(uintptr_t)app->envp, g.uri, ls->s[LS_sftp_login_hello], ls->s[LS_sftp_login_bye]);
    ((ScreenBuffer *)(uintptr_t)app->screen)->force_full = 1;
    app->need_redraw = 1;
    if (!in) {
        refused(app);
        return;
    }
    g.asking = false;
    if (!start(app, read)) give_up(app, -EIO);
}

/* the answer is there and nobody else has the screen */
static void finish(App *app)
{
    if (g.job.state == VFS_FAILED) {
        SftpWhy why = sftp_say(g.job.why, g.why, sizeof g.why);
        if (!why) (void)str_copy(g.why, g.job.why[0] ? g.job.why : i18n_get()->s[LS_vfs_err], sizeof g.why);
        if (why == SFTP_LOGIN) offer_login(app);
        else refused(app);
        return;
    }
    if (!g.done) {
        char note[512];
        bool less = sftp_say(g.job.why, note, sizeof note) == SFTP_HIDDEN;
        show_folder(app);
        give_up(app, 0);
        if (less) App_set_status(app, note, MSG_WARN);
        return;
    }
    void (*done)(App *, const char *, int) = g.done;
    char tmp[PATH_MAX];
    (void)str_copy(tmp, g.job.tmp, PATH_MAX);
    g.job.tmp[0] = 0;                                              /* theirs now */
    g.done = nullptr;
    give_up(app, 0);
    done(app, tmp, 0);
}

void App_vfs_again(App *app, const char *focus)
{
    (void)app;
    g.again[0] = g.again[1] = true;
    (void)str_copy(g.again_focus, focus, sizeof g.again_focus);
}

void App_vfs_swap(void)
{
    bool left = g.again[0];
    g.again[0] = g.again[1];
    g.again[1] = left;
}

/* the panes that show a server, one after the other */
static void next_again(App *app)
{
    for (int i = 0; i < 2; i++) {
        if (!g.again[i]) continue;
        g.again[i] = false;
        FilePane *pane = (FilePane *)(uintptr_t)(i ? app->right_pane : app->left_pane);
        const DirModel *m = (const DirModel *)(uintptr_t)pane->model;
        if (m->virtual_mode != 3) continue;
        if (!str_starts_with((const char *)m->path, "sftp://") && !(vfs_caps((char **)(uintptr_t)app->envp, (const char *)m->path) & ~VFS_CAN_READ)) continue;
        const FileEntry *fe = FilePane_get_selected_entry(pane);
        bool named = g.again_focus[0] && pane == (FilePane *)(uintptr_t)app->active_pane;
        char focus[256];
        (void)str_copy(focus, named ? g.again_focus : fe ? DirModel_entry_name(m, fe) : "", sizeof focus);
        App_vfs_list(app, pane, (const char *)m->path, focus);
        return;
    }
}

void App_vfs_tick(App *app)
{
    App_remote_tick(app);
    App_root_tick(app);
    if (g.job.state == VFS_IDLE) next_again(app);
    if (g.job.state == VFS_IDLE) return;
    if (g.asking) {
        if (!app->active_dialog) refused(app);                     /* the window was closed without a yes */
        return;
    }
    (void)vfs_job_poll(&g.job);
    if (g.job.fd < 0) input_set_aux_fd(VFS_AUX, -1);
    if (app->active_dialog) return;                                /* its last key brings us here again */
    if (g.job.state != VFS_RUNNING) {
        finish(app);
        return;
    }
    int64_t now = os_clock_ms();
    if (now >= g.say_at) say(app, now);
}

int App_vfs_timeout(App *app, int timeout_ms)
{
    int t = vfs_job_timeout(&g.job);
    if (t < 0) return timeout_ms;
    if (!app->active_dialog) {
        int64_t word = g.say_at - os_clock_ms();
        if (word < t) t = word > 0 ? (int)word : 0;
    }
    return timeout_ms >= 0 && timeout_ms < t ? timeout_ms : t;
}

void App_vfs_shutdown(void)
{
    input_set_aux_fd(VFS_AUX, -1);
    vfs_job_stop(&g.job);
}
