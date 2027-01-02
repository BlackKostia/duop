/* src/app/app_keep.c - jobs go on after Duop has ended: the keeper (freestanding C23; include/duop_keep.h).
 *
 * "Quit and go on in the background", or a terminal that closes, forks the interface. The copy gives up the terminal and becomes the keeper: it has the
 * lanes, the queue, the records for Ctrl+Z and the passwords in its memory already, so the code that looks after the jobs is the one of the interface.
 * A window that stays open in it for good keeps every question back. A job that only a user can help is handed back: it waits in the record for the next
 * Duop. The keeper ends with its last job. The workers are told who looks after them now before the interface ends. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arc.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_fs.h"
#include "duop_keep.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"

#define TICK_MS 100
#define LOOSE_MS 1000                   /* how long a worker may take to notice its new boss */

bool g_keeper;
static Keep *g_rec;
static uint32_t g_gen;
static int g_pids[TASK_LANES];          /* of the jobs that are in the record */
static bool g_back;                     /* the job that is being reported was handed back */

void App_keep_arm(const App *app)
{
    if (g_hup_state == 2) return;
    bool ours = task_queue_count() != 0;
    for (int i = 0; i < TASK_LANES && app->task_active; i++) ours |= task_lane_active(i) && !App_keep_foreign(i);
    g_hup_state = ours && g_cfg_keep_jobs;
}

bool App_keep_hangup(void) { return g_hup_state == 2 || input_is_eof(); }

/* ---- the keeper ---- */

bool App_keep_hand_back(const TaskJob *job)
{
    return g_back = keep_hand_back(g_rec, job);
}

static bool watched(void) { return g_rec->viewer > 0 && os_kill(g_rec->viewer, 0) >= 0; }

void App_keep_ended(App *app, int64_t result)
{
    if (!g_keeper) return;
    const StatusBar *sb = (const StatusBar *)(uintptr_t)app->status_bar;
    (void)str_copy(g_rec->said, g_back ? "" : (const char *)sb->msg, sizeof g_rec->said);
    g_rec->said_kind = sb->msg_kind;
    if (!g_back && !watched()) {
        if (!result) g_rec->done++;
        else if (result != -ECANCELED) g_rec->failed++;
    }
    g_back = false;
    g_pids[task_lane()] = 0;
    __atomic_store_n(&g_rec->lane[task_lane()].gen, 0, __ATOMIC_RELEASE);
}

/* the job of the chosen lane, as a new Duop has to know it */
static void publish(int i)
{
    KeepLane *l = &g_rec->lane[i];
    const char *name;
    l->op = (uint32_t)g_task_op;
    l->start_ms = g_task_start_ms;
    l->pause_ms = g_task_pause_ms;
    l->undo = App_undo_fd(i, &l->count, &name);
    (void)str_copy(l->name, l->undo < 0 ? "" : name, sizeof l->name);
    (void)str_copy(l->page, g_task_shm->file, sizeof l->page);
    mem_copy(&l->claim, App_lane_claim_of(i), sizeof l->claim);
    g_pids[i] = g_task_pid;
    __atomic_store_n(&l->gen, ++g_gen, __ATOMIC_RELEASE);
}

/* what a Duop that looks on has written into the page of the chosen lane */
static void obey(int64_t now)
{
    TaskShared *s = g_task_shm;
    uint32_t paused = __atomic_load_n(&s->paused, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&s->cancel, __ATOMIC_ACQUIRE) && !g_task_cancel_at) fs_task_cancel();
    else if (paused && !g_task_paused) g_task_pause_at = now;
    else if (!paused && g_task_paused) g_task_pause_ms += now - g_task_pause_at;
    g_task_paused = s->paused != 0;
}

static void tick(App *app)
{
    int64_t now = os_clock_ms();
    for (int i = 0; i < TASK_LANES; i++) {
        if (!task_lane_active(i)) continue;
        App_lane_go(app, i);
        obey(now);
        if (g_pids[i] != g_task_pid) publish(i);
        g_rec->lane[i].pause_ms = g_task_pause_ms + (g_task_paused ? now - g_task_pause_at : 0);
    }
    App_task_tick(app);
    if (!task_lanes_active()) App_task_queue_next(app);
    g_rec->queued = task_queue_count();
}

static bool waits_for_user(void)
{
    for (int i = 0; i < KEEP_BACK; i++)
        if (__atomic_load_n(&g_rec->back[i], __ATOMIC_ACQUIRE) == BACK_READY) return true;
    return false;
}

static void keep_open(void)
{
    int fds[TASK_LANES * 2 + 1], n = 0, was = task_lane();
    uint32_t count;
    const char *name;
    for (int i = 0; i < TASK_LANES; i++) {
        task_lane_select(i);
        fds[n++] = fs_task_wake_fd();
        fds[n++] = App_undo_fd(i, &count, &name);
    }
    task_lane_select(was);
    fds[n++] = App_undo_back_fd();
    keep_drop_fds(fds, n);
}

[[noreturn]] static void keeper_main(App *app)
{
    os_mark_child_forked();
    os_uring_atfork_reset();
    os_signals_worker_mode();
    signals_install();                                                 /* SIGTERM: everything is cancelled, as in the interface */
    g_hup_state = 1;
    g_sigterm = 0;
    g_keeper = true;
    task_quiet();
    keep_open();
    app->active_dialog = (uint64_t)(uintptr_t)ConfirmDialog_new(app, "", "", "", OP_QUIT);       /* never answered: no other window opens */
    if (!app->active_dialog) os_exit(1);
    App_remote_hand_back();
    App_root_hand_back();
    App_secret_hand_back();
    keep_ready(g_rec);
    while (!g_sigterm && !__atomic_load_n(&g_rec->stop, __ATOMIC_ACQUIRE)) {
        tick(app);
        if (!task_lanes_active() && !task_queue_count() && !waits_for_user()) break;
        (void)os_poll_in(-1, TICK_MS);
    }
    App_task_shutdown(app);
    TaskJob *j;
    while ((j = keep_take_back(g_rec))) mem_free(j);
    keep_end(g_rec);
    tmp_cleanup_dir();
    os_exit(0);                                                        /* fault-checked: the keeper ends */
}

/* ---- the interface ---- */

/* jobs whose result only this interface could use */
static bool useless(uint32_t op) { return op == TASK_OP_ARCOPEN || op == TASK_OP_SFTP + SFTP_OP_COMPARE; }

/* ends those, and counts the others */
static int sort_out(App *app)
{
    int n = 0;
    for (int i = 0; i < TASK_LANES; i++) {
        if (!task_lane_active(i)) continue;
        App_lane_go(app, i);
        if (useless((uint32_t)g_task_op)) fs_task_shutdown();
        else n++;
    }
    for (uint32_t i = task_queue_count(); i-- > 0;)
        if (useless(task_queue_at(i)->op)) mem_free(task_queue_take(i));
    return n + (int)task_queue_count();
}

/* the workers of all lanes have a new boss: until each of them knows, this process must not end */
static void hand_over(App *app, int boss)
{
    for (int i = 0; i < TASK_LANES; i++) {
        if (!task_lane_active(i)) continue;
        App_lane_go(app, i);
        __atomic_store_n(&g_task_shm->boss, boss, __ATOMIC_RELEASE);
    }
    int64_t until = os_clock_ms() + LOOSE_MS;
    for (int i = 0; i < TASK_LANES; i++) {
        if (!task_lane_active(i)) continue;
        App_lane_go(app, i);
        while (!__atomic_load_n(&g_task_shm->loose, __ATOMIC_ACQUIRE) && __atomic_load_n(&g_task_shm->phase, __ATOMIC_ACQUIRE) != TASK_PHASE_DONE && os_clock_ms() < until)
            (void)os_poll_in(-1, 10);
        fs_task_forget();
    }
}

intptr_t App_keep_start(App *app)
{
    intptr_t err = 0;
    App_keep_leave(app, false);
    if (!sort_out(app) && !App_remote_asking() && !App_root_asking()) return 0;
    if (!(g_rec = keep_create(&err))) return err;
    intptr_t pid = os_fork();
    if (!pid) keeper_main(app);
    if (pid < 0) {
        keep_end(g_rec);
        return pid;
    }
    hand_over(app, (int)pid);
    while (task_queue_count()) mem_free(task_queue_pop());
    app->task_active = 0;
    input_set_wake_fd(-1);
    arc_nest_forget();                                                 /* the keeper removes them: a job may read from one */
    return 0;
}

void App_quit_done(App *app, uint32_t how)
{
    if (how == QUIT_KEEP) {
        intptr_t r = App_keep_start(app);
        if (r < 0) {
            task_status_errno(app, r);
            return;
        }
    } else if (how == QUIT_STOP) {
        App_keep_leave(app, true);
    } else {
        return;
    }
    app->running = 0;
}
