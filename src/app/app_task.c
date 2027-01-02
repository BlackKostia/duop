/* src/app/app_task.c - App Background Task Controller
 * (freestanding C23; replaces src/app/app_task.s and src/app/app_task_tick.s,
 * kept as tests/harness/app_task{,_tick}_reference.s). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arc.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_fs.h"
#include "duop_keep.h"
#include "duop_lane.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "duop_undo.h"
#include "i18n_slots.h"

#define TASK_DLG_DELAY_MS 300
#define TASK_TICK_MS 100

static inline TaskSnap *app_snap(App *app) { return (TaskSnap *)(void *)app->task_snap; }

void task_status_errno(App *app, int64_t neg_errno)
{
    const char *msg = fs_errno_message((int)neg_errno);
    int kind = (neg_errno == -ECANCELED) ? MSG_WARN : MSG_ERR;
    App_set_status(app, msg, kind);
}

static size_t sum_marked_names(DirModel *m)
{
    size_t total = 0;
    for (uint64_t i = 0; i < m->count; i++) {
        FileEntry *fe = DirModel_get_entry(m, (intptr_t)i);
        if (!fe || !(fe->flags & FE_SELECTED)) continue;
        total += str_len(DirModel_entry_name(m, fe)) + 1;
    }
    return total;
}

static void fill_job_names(App *app, DirModel *m, TaskJob *job, size_t sel_count, size_t names_len)
{
    if (sel_count == 0) {
        FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
        FileEntry *fe = FilePane_get_selected_entry(pane);
        if (fe) (void)str_copy(job->names, DirModel_entry_name(m, fe), names_len);
        return;
    }
    char *dst = job->names;
    for (uint64_t i = 0; i < m->count; i++) {
        FileEntry *fe = DirModel_get_entry(m, (intptr_t)i);
        if (!fe || !(fe->flags & FE_SELECTED)) continue;
        const char *name = DirModel_entry_name(m, fe);
        size_t sz = str_len(name) + 1;
        (void)str_copy(dst, name, sz);
        dst += sz;
    }
}

static int setup_job_dst(App *app, TaskJob *job, int op, const char *dst_input, size_t count, size_t sel_count)
{
    if (op == TASK_OP_DELETE) return 0;
    (void)str_copy(job->dst, dst_input, PATH_MAX);
    job->join_dst = 1;
    if (count == 1 && sel_count == 0) {
        FileStat st;
        intptr_t sr = os_statat(AT_FDCWD, dst_input, &st, 1);
        if (sr == -EACCES) {
            job->join_dst = TASK_JOIN_LOOK;                        /* the worker ends with it, and root can look */
        } else if (sr < 0) {
            if (sr != -ENOENT) {
                task_status_errno(app, sr);
                return -1;
            }
            job->join_dst = 0;
        } else {
            job->join_dst = ((st.mode & S_IFMT) == S_IFDIR) ? 1u : 0u;
        }
    }
    return 0;
}

void App_task_start(App *app, int op, const char *dst_input)
{
    if (op != TASK_OP_DELETE && (!dst_input || dst_input[0] == '\0')) return;

    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    char full[PATH_MAX];
    if (op != TASK_OP_DELETE && dst_input[0] != '/' && m->path[0] == '/' && !App_is_address(dst_input)) {     /* a name is one in the folder of the pane */
        if (path_join(full, m->path, dst_input, sizeof full) < 0) {
            task_status_errno(app, -ENAMETOOLONG);
            return;
        }
        dst_input = full;
    }
    if (m->virtual_mode == DM_STACK) {                             /* one job for every folder its entries lie in (app_stack_task.c) */
        App_stack_task(app, op, dst_input);
        return;
    }
    if (op != TASK_OP_COPY) dm_unmark_nested(m);                   /* search results: it goes with its folder */
    size_t sel_count = DirModel_count_selected(m, nullptr);
    size_t count = sel_count;
    size_t names_len = 0;

    if (sel_count == 0) {
        FileEntry *fe = FilePane_get_selected_entry(pane);
        if (!fe) return;
        if (fe->flags & FE_IS_PARENT) {
            App_set_status(app, i18n_get()->s[LS_app_err_parent], MSG_WARN);
            return;
        }
        names_len = str_len(DirModel_entry_name(m, fe)) + 1;
        count = 1;
    } else {
        names_len = sum_marked_names(m);
    }

    TaskJob *job = mem_alloc(sizeof(TaskJob) + names_len + 16);
    if (!job) {
        task_status_errno(app, -ENOMEM);
        return;
    }
    job->op = (uint32_t)op;
    job->count = (uint32_t)count;
    (void)str_copy(job->src_dir, m->path, PATH_MAX);
    if (setup_job_dst(app, job, op, dst_input, count, sel_count) < 0) {
        mem_free(job);
        return;
    }
    fill_job_names(app, m, job, sel_count, names_len);
    job->names_len = (uint64_t)names_len;
    if (App_remote_adopt(app, job)) App_task_launch(app, job);
    mem_free(job);
}

/* starts the worker for job (the caller frees it) and sets up the UI state of a running task. When the job cannot run beside those that run
 * (app_task_lane.c), a copy of it waits its turn (app_task_queue.c) - except an archive open, which the pane does in the UI instead */
void App_task_launch(App *app, const TaskJob *job)
{
    int lane = App_lane_for(job);
    if (lane < 0) App_task_enqueue(app, job);
    else (void)App_task_run(app, job, lane);
}

/* the job in the chosen lane */
static bool task_run(App *app, const TaskJob *job)
{
    if (!App_remote_ready(app, job)) return false;
    g_copy_verify = g_cfg_verify_copy ? fs_verify_same : nullptr;    /* verify_copy: the worker forked below inherits it */
    App_undo_record(job);
    intptr_t rc = fs_task_start(job);
    App_undo_recording(rc >= 0);
    if (rc < 0) {
        if (rc == -EBUSY) App_set_status(app, i18n_get()->s[LS_err_busy], MSG_ERR);   /* another task, not the file */
        else task_status_errno(app, rc);
        return false;
    }
    App_secret_task_started(job);
    App_root_keep(job);
    App_task_begun(app, job->op);
    return true;
}

bool App_task_run(App *app, const TaskJob *job, int lane)
{
    int was = task_lane();
    App_lane_go(app, lane);
    bool runs = task_run(app, job);
    if (runs) {
        App_lane_claim(job);
        App_lane_begun(app, was);
    } else {
        App_lane_front(app, was);
    }
    return runs;
}

void App_task_begun(App *app, uint32_t op)
{
    TaskSnap *snap = app_snap(app);
    mem_zero(snap, sizeof *snap);
    snap->op = op;
    snap->phase = TASK_PHASE_SCAN;
    snap->eta_sec = UINT64_MAX;
    app->task_active = 1;
    app->task_hidden = 0;
    app->task_last_ms = 0;
    app->task_dlg_at = (uint64_t)(os_clock_ms() + TASK_DLG_DELAY_MS);
    input_set_wake_fd(fs_task_wake_fd());
    app->need_redraw = 1;
}

/* the status line after an unpack or a test: what failed as a whole, or how many members were left out */
static void task_finish_archive(App *app, uint32_t op, int64_t result)
{
    const LangStrings *lang = i18n_get();
    if (op != TASK_OP_PACK && App_secret_task_done(app, result)) return;
    if (op == TASK_OP_PACK && result == -EEXIST) {
        App_set_status(app, lang->s[LS_pack_exists], MSG_WARN);
        return;
    }
    if (op == TASK_OP_PACK && result != 0) {
        task_status_errno(app, result);
        return;
    }
    if (result == -EFBIG) {
        App_set_status(app, lang->s[LS_arc_bomb], MSG_ERR);
    } else if (result == -EINVAL || result == -EOPNOTSUPP) {
        App_set_status(app, lang->s[LS_arc_not_archive], MSG_ERR);
    } else if (result != 0) {
        task_status_errno(app, result);
    } else if (g_task_skipped) {
        char msg[512];
        size_t n = str_copy(msg, lang->s[LS_arc_issues_pfx], sizeof msg);
        n += u64_to_dec(g_task_skipped, msg + n);
        (void)str_copy(msg + n, lang->s[LS_arc_issues_sfx], sizeof msg - n);
        App_set_status(app, msg, MSG_WARN);
    } else {
        App_set_status(app, op == TASK_OP_ARCTEST ? lang->s[LS_app_ok_arctest] : op == TASK_OP_PACK ? lang->s[LS_app_ok_pack] : lang->s[LS_app_ok_unpack], MSG_OK);
    }
}

/* the job of the chosen lane has ended; `front`: the windows were about it */
static void task_finalize(App *app, int64_t result, bool front)
{
    app->task_active = task_lanes_active() != 0;
    input_set_wake_fd(-1);
    Dialog *ad = (Dialog *)(uintptr_t)app->active_dialog;
    if (ad && front && (ad->op_tag == OP_PROGRESS || ad->op_tag == OP_CONFLICT)) {      /* a question nobody waits for any more must not answer another job */
        app->active_dialog = 0;
        Object_free((Object *)ad);
    }
    uint32_t op = app_snap(app)->op;
    App_undo_recorded();
    if (App_keep_finished(app)) return;
    if (op == TASK_OP_UNDO) {                                      /* app_undo.c: what could not be undone yet stays on the stack */
        App_reload_panes(app, nullptr);
        App_undo_done(app, result);
        app->need_redraw = 1;
        return;
    }
    if (op == TASK_OP_ARCOPEN) {                                   /* the pane shows the folder already: enter the unpacked archive, no reload */
        App_arc_open_done(app, result);
        app->need_redraw = 1;
        return;
    }
    if (op == TASK_OP_ARCEDIT) {                                   /* app_arc_edit.c: the panes open the rewritten archive again */
        App_arc_edit_done(app, result);
        app->need_redraw = 1;
        return;
    }
    if (op == TASK_OP_TRASH) {                                     /* app_trash.c: the undo entry, or what a failure left */
        App_reload_panes(app, nullptr);
        App_trash_done(app, result);
        app->need_redraw = 1;
        return;
    }
    App_reload_panes(app, nullptr);
    if (App_root_done(app, result)) {
        app->need_redraw = 1;
        return;
    }
    if (App_remote_done(app, op, result)) {                        /* app_remote.c: the panes of the server are asked for again */
        app->need_redraw = 1;
        return;
    }
    if (op == TASK_OP_UNPACK || op == TASK_OP_ARCTEST || op == TASK_OP_PACK) {
        task_finish_archive(app, op, result);
    } else if (result != 0) {
        task_status_errno(app, result);
    } else {
        const LangStrings *lang = i18n_get();
        const char *msg = lang->s[LS_app_ok_copy];
        if (op == TASK_OP_DELETE) msg = lang->s[LS_app_ok_delete];
        else if (op == TASK_OP_MOVE) msg = lang->s[LS_app_ok_move];
        App_set_status(app, msg, MSG_OK);
    }
    app->need_redraw = 1;
}

/* what has ended, in any lane: true when something has */
static bool reap(App *app)
{
    int front = task_lane();
    bool ended = false;
    for (int i = 0; i < TASK_LANES; i++) {
        if (!task_lane_active(i)) continue;
        App_lane_go(app, i);
        int64_t res = 0;
        if (!fs_task_poll(&res)) continue;
        task_finalize(app, res, i == front);
        App_keep_ended(app, res);
        ended = true;
    }
    App_lane_front(app, front);
    return ended;
}

/* the window for a worker that found something in its way; its lane comes to the front. True when it opened */
static bool ask_conflict(App *app)
{
    const Dialog *d = (const Dialog *)(uintptr_t)app->active_dialog;
    if (d && d->op_tag != OP_PROGRESS) return false;
    int front = task_lane();
    for (int i = 0; i < TASK_LANES; i++) {
        int lane = (front + i) % TASK_LANES;
        char cname[TASK_NAME_MAX + 1];
        uint64_t src_sz = 0, dst_sz = 0;
        if (!task_lane_active(lane)) continue;
        App_lane_front(app, lane);
        if (!fs_task_check_conflict(cname, &src_sz, &dst_sz)) continue;
        if (d) {
            app->active_dialog = 0;
            Object_free((Object *)(uintptr_t)d);
        }
        app->active_dialog = (uint64_t)(uintptr_t)ConflictDialog_new(app, cname, src_sz, dst_sz);
        app->need_redraw = 1;
        return true;
    }
    App_lane_front(app, front);
    return false;
}

void App_task_tick(App *app)
{
    if (!app->task_active) return;
    if (reap(app)) {
        App_root_tick(app);
        if (!App_remote_asking() && !App_root_asking()) App_task_queue_next(app);
        if (!app->task_active) return;
    }
    uint64_t now = (uint64_t)os_clock_ms();
    if (now - app->task_last_ms >= (uint64_t)(TASK_TICK_MS - 20)) {
        app->task_last_ms = now;
        fs_task_snapshot(app_snap(app));
        app->need_redraw = 1;
    }
    if (ask_conflict(app)) return;
    if (app->active_dialog == 0 && app->task_hidden == 0 && now >= app->task_dlg_at)
        App_task_show(app);
}

void App_task_show(App *app)
{
    if (!app->task_active) App_keep_look(app);                       /* perhaps another Duop has left some meanwhile */
    if (!app->task_active || app->active_dialog != 0) return;
    fs_task_snapshot(app_snap(app));
    app->active_dialog = (uint64_t)(uintptr_t)ProgressDialog_new(app);
    app->task_hidden = 0;
    app->need_redraw = 1;
}

void App_task_hide(App *app)
{
    app->task_hidden = 1;
    App_close_dialog(app, DLG_CANCEL);
}

void App_task_toggle_pause(App *app)
{
    app_snap(app)->paused = (uint32_t)fs_task_toggle_pause();
    app->need_redraw = 1;
}

void App_task_cancel(App *app)
{
    fs_task_cancel();
    TaskSnap *snap = app_snap(app);
    snap->canceling = 1;
    snap->paused = 0;
    app->need_redraw = 1;
}

void App_task_confirm_quit(App *app)
{
    if (app->active_dialog != 0) return;
    char detail[256];
    ProgressDialog_format_summary(app_snap(app), detail);
    int more = task_lanes_active() - 1;
    if (more > 0) {                                                /* one digit */
        char num[] = "  (+0)";
        num[4] = (char)('0' + more);
        (void)str_cat(detail, num, sizeof detail);
    }
    app->active_dialog = (uint64_t)(uintptr_t)QuitDialog_new(app, detail, task_queue_count() + App_keep_waiting(), logout_kills((char **)(uintptr_t)app->envp));
    app->need_redraw = 1;
}

void App_task_shutdown(App *app)
{
    App_keep_leave(app, false);                                     /* those of a keeper are not ours to stop */
    task_queue_clear();
    arc_nest_cleanup_all();                                         /* the temp files of nested archives still open (archive_vfs.c) */
    int front = task_lane();
    for (int i = 0; task_lanes_active() > 1 && i < TASK_LANES; i++) {      /* all are told to stop before the first one is waited for */
        App_lane_go(app, i);
        fs_task_cancel();
    }
    for (int i = 0; i < TASK_LANES; i++) {
        if (i == front) continue;
        App_lane_go(app, i);
        if (task_lane_active(i)) fs_task_shutdown();
    }
    App_lane_go(app, front);
    fs_task_shutdown();
    app->task_active = 0;
    input_set_wake_fd(-1);
}

void App_task_conflict_done(App *app, int result, ConflictDialog *dlg)
{
    if (result == DLG_OK) {
        fs_task_reply_conflict((int)dlg->action, (int)dlg->for_all);
        return;
    }
    fs_task_reply_conflict(CONFLICT_ACT_SKIP, 1);
    App_task_cancel(app);
}
