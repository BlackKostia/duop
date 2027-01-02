/* src/app/app_remote.c - F5, F6, F7, F8, new files, names and rights when a pane shows a server (freestanding C23).
 *
 * Whatever changes something there is a job of the background worker (src/fs/sftp_task.c): the interface never waits for a server. Panes of other
 * providers are for reading only. When ssh has to ask something the job is kept, the user is asked, and it starts again. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_lane.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

enum { CALM, WANTS, ASKED };               /* no question; there is one, but another window is open; its window is open */

static struct Waits {
    TaskJob *job;                          /* what runs now, for a second start after a login */
    const SftpReport *report;
    uint32_t state;
    bool other;                            /* the question is about a file that changed on the server, not about a login */
    char why[512];
} g_of[TASK_LANES];
#define g g_of[task_lane()]

static char g_focus[256];                  /* the new name in the pane */

static DirModel *model_of(uint64_t pane) { return (DirModel *)(uintptr_t)((FilePane *)(uintptr_t)pane)->model; }

/* text begins as an address does: "scheme://" */
bool App_is_address(const char *text)
{
    const char *p = text;
    while (*p && *p != ':' && *p != '/') p++;
    return p != text && str_starts_with(p, "://");
}

/* a folder or a file of a server; "sftp://" alone is the list of them */
static bool on_server(const char *text) { return str_starts_with(text, "sftp://") && text[7]; }

/* the place an address names can do all of `want` (VFS_CAN_*): a server everything, a package what its manifest says */
static bool able(App *app, const char *text, uint32_t want)
{
    return on_server(text) || (vfs_caps((char **)(uintptr_t)app->envp, text) & want) == want;
}

static bool active_able(App *app, uint32_t want) { return able(app, (const char *)model_of(app->active_pane)->path, want); }

static bool read_only(App *app)
{
    App_set_status(app, i18n_get()->s[LS_remote_ro], MSG_WARN);
    return true;
}

bool App_remote_adopt(App *app, TaskJob *job)
{
    bool from = App_is_address(job->src_dir), to = false;
    if (job->op != TASK_OP_DELETE) {
        if (from && !App_is_address(job->dst) && job->dst[0] != '/') {        /* a name alone means one next to the entry, as the pane has it */
            static char text[PATH_MAX];
            (void)str_copy(text, job->dst, PATH_MAX);
            if (path_join(job->dst, job->src_dir, text, PATH_MAX) < 0) {
                task_status_errno(app, -ENAMETOOLONG);
                return false;
            }
            job->join_dst = job->count > 1;
        }
        to = App_is_address(job->dst);
    }
    if (!from && !to) return true;
    if (from && to && str_starts_with(job->src_dir, "sftp://") != str_starts_with(job->dst, "sftp://")) {
        App_set_status(app, i18n_get()->s[LS_remote_mixed], MSG_WARN);
        return false;
    }
    if ((from && !able(app, job->src_dir, job->op == TASK_OP_COPY ? VFS_CAN_READ : VFS_CAN_REMOVE)) || (to && !able(app, job->dst, VFS_CAN_WRITE))) return !read_only(app);
    job->op += TASK_OP_SFTP;
    return true;
}

bool App_remote_ready(App *app, const TaskJob *job)
{
    if (job->op < TASK_OP_SFTP) return true;
    TaskJob *copy = mem_alloc(sizeof *job + job->names_len + 16);
    g.report = sftp_task_prepare((char **)(uintptr_t)app->envp);
    if (!copy || !g.report) {
        mem_free(copy);
        task_status_errno(app, -ENOMEM);
        return false;
    }
    mem_copy(copy, job, sizeof *job + job->names_len);
    mem_free(g.job);
    g.job = copy;
    return true;
}

static void forget(void)
{
    mem_free(g.job);
    g.job = nullptr;
    g.state = CALM;
}

/* ---- what the windows ask for ---- */

/* one step on the server: src is the address, dst goes with it: a text, SftpRights for CHMOD, or NULL */
void App_remote_single(App *app, uint32_t op, const char *src, const void *dst, const char *names, const char *focus)
{
    size_t names_n = str_len(names) + 1;
    TaskJob *job = mem_alloc(sizeof *job + names_n + 16);
    if (!job) {
        task_status_errno(app, -ENOMEM);
        return;
    }
    mem_zero(job, sizeof *job + 16);
    mem_copy(job->names, names, names_n);
    job->names_len = names_n;
    job->op = TASK_OP_SFTP + op;
    (void)str_copy(job->src_dir, src, PATH_MAX);
    if (op == SFTP_OP_CHMOD) mem_copy(job->dst, dst, sizeof(SftpRights));
    else if (dst) (void)str_copy(job->dst, dst, PATH_MAX);
    (void)str_copy(g_focus, focus, sizeof g_focus);
    App_task_launch(app, job);
    mem_free(job);
}

/* text typed in the pane of m as an address: a name in its folder, or a path of the same server */
static bool resolve(App *app, const DirModel *m, const char *text, char *out)
{
    size_t n = 7;
    const char *here = (const char *)m->path;
    if (App_is_address(text)) return str_copy(out, text, PATH_MAX) + 1 < PATH_MAX;
    if (text[0] != '/') {
        if (path_join(out, here, text, PATH_MAX) >= 0) return true;
    } else {
        while (here[n] && here[n] != '/') n++;
        (void)str_copy(out, here, n + 1);
        if (str_cat(out, text, PATH_MAX) + 1 < PATH_MAX) return true;
    }
    task_status_errno(app, -ENAMETOOLONG);
    return false;
}

static void rename_entry(App *app, const DirModel *m, const char *text)
{
    char from[PATH_MAX];
    static char to[PATH_MAX];
    const FileEntry *fe = FilePane_get_selected_entry((FilePane *)(uintptr_t)app->active_pane);
    if (!fe || (fe->flags & FE_IS_PARENT) || !str_cmp(text, DirModel_entry_name(m, fe))) return;
    if (resolve(app, m, DirModel_entry_name(m, fe), from) && resolve(app, m, text, to)) App_remote_single(app, SFTP_OP_RENAME, from, to, "", path_basename(text));
}

static bool parse_id(const char **p, uint32_t *v)
{
    const char *from = *p;
    uint64_t n = 0;
    for (; (uint8_t)(**p - '0') <= 9; ++*p)
        if ((n = n * 10 + (uint64_t)(**p - '0')) > UINT32_MAX) return false;
    *v = (uint32_t)n;
    return *p != from;
}

static void set_rights(App *app, const ChmodDialog *d)
{
    SftpRights r = {.mode = d->mode};
    const char *p = (const char *)d->owner_buf;
    if (*p) {                                                          /* nobody said who owns it now: empty means as it is */
        r.own = parse_id(&p, &r.uid) && *p == ':' && (p++, parse_id(&p, &r.gid)) && !*p;
        if (!r.own) {
            task_status_errno(app, -EINVAL);
            return;
        }
    }
    App_remote_single(app, SFTP_OP_CHMOD, (const char *)d->target_path, &r, "", path_basename((const char *)d->target_path));
}

/* the lane whose window is open, or was a moment ago */
static int asked(void)
{
    for (int i = 0; i < TASK_LANES; i++)
        if (g_of[i].state == ASKED) return i;
    return task_lane();
}

bool App_remote_dialog(App *app, Dialog *dlg)
{
    static char path[PATH_MAX];
    const DirModel *m = model_of(app->active_pane);
    const char *text = (const char *)((InputDialog *)dlg)->buf;
    if (dlg->op_tag == OP_SFTP_JOB || dlg->op_tag == OP_SFTP_SAVE) App_lane_go(app, asked());
    if (dlg->op_tag == OP_SFTP_JOB) {
        App_remote_login(app);
        return true;
    }
    if (dlg->op_tag == OP_SYNC) {
        App_sync_start(app);
        return true;
    }
    if (dlg->op_tag == OP_SFTP_SAVE) {                                 /* yes: replace whatever is there now */
        TaskJob *job = g.job;
        g.job = nullptr;
        g.state = CALM;
        if (!job) return true;
        if (job->names[0]) (void)os_unlinkat(AT_FDCWD, job->names, 0);        /* the copy as it was opened is of no more use */
        job->names[0] = 0;
        App_task_launch(app, job);
        mem_free(job);
        if (!App_remote_asking()) App_task_queue_next(app);
        return true;
    }
    if (m->virtual_mode != 3) return false;
    switch (dlg->op_tag) {
    case OP_MKDIR: case OP_NEWFILE: case OP_RENAME: case OP_CHMOD: break;
    default: return false;
    }
    uint32_t want = dlg->op_tag == OP_MKDIR ? VFS_CAN_MKDIR : dlg->op_tag == OP_NEWFILE ? VFS_CAN_WRITE : VFS_CAN_RENAME;
    if (dlg->op_tag == OP_CHMOD ? !on_server((const char *)m->path) : !active_able(app, want)) return read_only(app);
    if (dlg->op_tag == OP_CHMOD) set_rights(app, (const ChmodDialog *)dlg);
    else if (!text[0]) return true;
    else if (dlg->op_tag == OP_RENAME) rename_entry(app, m, text);
    else if (resolve(app, m, text, path)) App_remote_single(app, dlg->op_tag == OP_MKDIR ? SFTP_OP_MKDIR : SFTP_OP_NEWFILE, path, nullptr, "", path_basename(text));
    return true;
}

bool App_remote_refuse(App *app, bool both)
{
    bool there = model_of(app->active_pane)->virtual_mode == 3 || (both && model_of((uint64_t)(uintptr_t)get_inactive_pane(app))->virtual_mode == 3);
    if (there) App_set_status(app, i18n_get()->s[LS_remote_not_here], MSG_WARN);
    return there;
}

bool App_remote_trash(App *app)
{
    const DirModel *m = model_of(app->active_pane);
    if (m->virtual_mode != 3) return false;
    if (!active_able(app, VFS_CAN_REMOVE)) return read_only(app);
    App_cmd_delete(app);                                               /* a server has no trash: the window says that it is for good */
    return true;
}

bool App_remote_keeps(App *app)
{
    return model_of(app->active_pane)->virtual_mode == 3 && !active_able(app, VFS_CAN_REMOVE) && read_only(app);
}

bool App_remote_chmod(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    const FileEntry *fe = FilePane_get_selected_entry(pane);
    char path[PATH_MAX];
    if (m->virtual_mode != 3) return false;
    if (!on_server((const char *)m->path)) return read_only(app);
    if (!fe || (fe->flags & FE_IS_PARENT) || !resolve(app, m, DirModel_entry_name(m, fe), path)) return true;
    ChmodDialog *d = ChmodDialog_new(app, path);
    if (!d) return true;
    d->mode = fe->mode & 07777;
    d->owner_len = 0;
    d->owner_buf[0] = 0;
    app->active_dialog = (uint64_t)(uintptr_t)d;
    app->need_redraw = 1;
    return true;
}

/* ---- the end of a job ---- */

static void ask(App *app)
{
    const LangStrings *ls = i18n_get();
    app->active_dialog = (uint64_t)(uintptr_t)(g.other ? ConfirmDialog_new(app, ls->s[LS_edit_title], ls->s[LS_edit_ask], g.why, OP_SFTP_SAVE)
                                                       : ConfirmDialog_new(app, ls->s[LS_sftp_login_title], ls->s[LS_sftp_login_ask], g.why, OP_SFTP_JOB));
    app->need_redraw = 1;
    g.state = app->active_dialog ? ASKED : CALM;
}

static uint16_t done_text(uint32_t op)
{
    switch (op) {
    case TASK_OP_MOVE: return LS_app_ok_move;
    case TASK_OP_DELETE: return LS_app_ok_delete;
    case SFTP_OP_MKDIR: return LS_app_ok_mkdir;
    case SFTP_OP_NEWFILE: return LS_app_ok_newfile;
    case SFTP_OP_RENAME: return LS_app_ok_rename;
    default: return LS_app_ok_copy;
    }
}

/* keeper: the job waits for a user, without the entries that are done */
static bool hand_back(void)
{
    TaskJob *job = g.job;
    size_t at = 0;
    if (job->op <= TASK_OP_SFTP + TASK_OP_DELETE) {
        for (uint32_t i = 0; i < g_task_item && job->count > 1; i++, job->count--) at += str_len(job->names + at) + 1;
        job->names_len -= at;
        mem_move(job->names, job->names + at, (size_t)job->names_len);
    }
    bool kept = App_keep_hand_back(job);
    if (kept) forget();
    return kept;
}

void App_remote_hand_back(void)
{
    int was = task_lane();
    for (int i = 0; i < TASK_LANES; i++) {
        task_lane_select(i);
        if (g.state != CALM && g.job && !App_keep_hand_back(g.job)) continue;
        if (g.state != CALM) forget();
    }
    task_lane_select(was);
}

bool App_remote_done(App *app, uint32_t op, int64_t result)
{
    if (op < TASK_OP_SFTP) return false;
    char num[24];
    const LangStrings *ls = i18n_get();
    const char *focus = op > TASK_OP_SFTP + TASK_OP_DELETE ? g_focus : "";
    SftpWhy why = result == 0 || result == -EREMOTEIO ? sftp_say(g.report->line, g.why, sizeof g.why) : SFTP_OK;
    if (result == -EREMOTEIO && !why && str_starts_with(g.report->line, "vfs:")) {      /* the words of a package */
        (void)str_copy(g.why, g.report->line + 4, sizeof g.why);
        why = SFTP_REFUSED;
    }
    bool save = op == TASK_OP_SFTP + SFTP_OP_SAVE;
    g.other = false;
    if (result && why != SFTP_LOGIN && save && !App_remote_edit_done(app, g.job, result, why, g.why)) {
        App_vfs_again(app, focus);
        forget();
        return true;
    }
    if (g_keeper && result && (why == SFTP_LOGIN || why == SFTP_ENDED || why == SFTP_PART || save) && hand_back()) return true;
    if (result && (why == SFTP_LOGIN || save)) {
        g.other = why != SFTP_LOGIN;
        g.state = WANTS;
        if (!app->active_dialog && asked() == task_lane()) ask(app);
        return true;
    }
    if (op >= TASK_OP_SFTP + SFTP_OP_COMPARE) {
        if (op == TASK_OP_SFTP + SFTP_OP_SYNC) App_vfs_again(app, "");
        App_sync_done(app, op - TASK_OP_SFTP, result, g.report, why ? g.why : "");
        forget();
        return true;
    }
    App_vfs_again(app, focus);
    if (save) {
        (void)App_remote_edit_done(app, g.job, result, why, g.why);
        forget();
        return true;
    }
    if (result && !why) {
        task_status_errno(app, result);
    } else if (result || why) {
        App_set_status(app, g.why, result ? MSG_ERR : MSG_WARN);
    } else if (g_task_skipped) {
        (void)str_copy(g.why, ls->s[LS_sftp_left], sizeof g.why);
        num[u64_to_dec(g_task_skipped, num)] = 0;
        (void)str_cat(g.why, num, sizeof g.why);
        App_set_status(app, g.why, MSG_WARN);
    } else if (op != TASK_OP_SFTP + SFTP_OP_CHMOD) {
        App_set_status(app, ls->s[done_text(op - TASK_OP_SFTP)], MSG_OK);
    }
    forget();
    return true;
}

bool App_remote_holds(int lane) { return g_of[lane].state != CALM; }

bool App_remote_asking(void)
{
    for (int i = 0; i < TASK_LANES; i++)
        if (App_remote_holds(i)) return true;
    return false;
}

/* no login, or no to the question */
static void dropped(App *app)
{
    if (g.job && g.job->op == TASK_OP_SFTP + SFTP_OP_SAVE) App_remote_edit_kept(app, g.job, g.why);
    else App_set_status(app, g.why, MSG_ERR);
    forget();
    App_task_queue_next(app);
}

void App_remote_login(App *app)
{
    const LangStrings *ls = i18n_get();
    TaskJob *job = g.job;
    g.state = CALM;
    if (!job) return;
    bool in = sftp_login((char **)(uintptr_t)app->envp, g.report->side ? job->dst : job->src_dir, ls->s[LS_sftp_login_hello], ls->s[LS_sftp_login_bye]);
    ((ScreenBuffer *)(uintptr_t)app->screen)->force_full = 1;
    app->need_redraw = 1;
    if (!in) {
        dropped(app);
        return;
    }
    g.job = nullptr;
    App_task_launch(app, job);
    mem_free(job);
    if (!App_remote_asking()) App_task_queue_next(app);
}

void App_remote_tick(App *app)
{
    App_sync_tick(app);
    for (uint32_t state = ASKED; state != CALM; state--)              /* first the window that was closed without a yes, then the next question */
        for (int i = 0; i < TASK_LANES && !app->active_dialog; i++) {
            int was = task_lane();
            if (g_of[i].state != state) continue;
            App_lane_go(app, i);
            if (state == WANTS) ask(app);
            else dropped(app);
            if (task_lane() == i) App_lane_front(app, was);
        }
}
