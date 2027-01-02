/* src/app/app_keep_view.c - the jobs of a keeper, shown in this Duop (freestanding C23; include/duop_keep.h).
 *
 * Such a job takes a lane like one of our own. A child stands for it that ends when the keeper reports its end, so progress, pause, cancel and conflicts
 * work through the page as they do for the process of root. What the keeper could not do without a user starts here, as if it had been asked for now. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arcunpack.h"
#include "duop_classes.h"
#include "duop_keep.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define KEEPERS 4
#define WATCH_MS 50
#define LOOK_MS 250

static struct Seen {
    Keep *k;
    uint32_t gen[TASK_LANES];          /* the jobs that have been looked at */
} g_seen[KEEPERS];

static struct Mine {
    const Keep *k;                     /* whose job runs in this lane of ours, or NULL */
    int at;
    uint32_t gen;
} g_mine[TASK_LANES];

static const struct Mine *g_watch;

bool App_keep_foreign(int lane) { return g_mine[lane].k != nullptr; }

uint32_t App_keep_waiting(void)
{
    uint32_t n = 0;
    for (int i = 0; i < KEEPERS; i++)
        if (g_seen[i].k) n += g_seen[i].k->queued;
    return n;
}

int App_keep_timeout(int ms)
{
    for (int i = 0; i < KEEPERS; i++)
        if (g_seen[i].k && (ms < 0 || ms > LOOK_MS)) return LOOK_MS;
    return ms;
}

/* the child: until the keeper has reported the end, or one of the three processes is gone */
static void watch(int line)
{
    (void)line;
    const struct Mine *w = g_watch;
    while (os_parent_alive(g_task_parent_pid) && keep_alive(w->k) && __atomic_load_n(&w->k->lane[w->at].gen, __ATOMIC_ACQUIRE) == w->gen) (void)os_poll_in(-1, WATCH_MS);
}

/* the job at `at` of the keeper into the free lane `lane`; false when it has ended already */
static bool adopt(App *app, const Keep *k, int at, int lane)
{
    const KeepLane *l = &k->lane[at];
    TaskShared *shm = keep_page(l);
    if (!shm) return false;
    int was = task_lane();
    App_lane_go(app, lane);
    g_mine[lane] = (struct Mine){k, at, __atomic_load_n(&l->gen, __ATOMIC_ACQUIRE)};
    g_watch = &g_mine[lane];
    bool ok = fs_task_adopt(l->op, shm, -1, watch) >= 0;
    if (ok) {
        int64_t now = os_clock_ms();
        g_task_start_ms = l->start_ms;
        g_task_pause_ms = l->pause_ms;
        if ((g_task_paused = shm->paused != 0)) g_task_pause_at = now;
        App_root_keep(nullptr);
        App_undo_adopt(keep_undo(k, l), l->op, l->count, l->name);
        App_lane_claimed(&l->claim);
        App_task_begun(app, l->op);
        app->task_hidden = 1;
    } else {
        g_mine[lane].k = nullptr;
        task_page_drop(shm);
    }
    App_lane_front(app, was);
    return ok;
}

static void look_at(App *app, struct Seen *s)
{
    Keep *k = s->k;
    for (int i = 0; i < TASK_LANES; i++) {
        uint32_t gen = __atomic_load_n(&k->lane[i].gen, __ATOMIC_ACQUIRE);
        int lane = App_lane_free();
        if (!gen || gen == s->gen[i] || lane < 0) continue;
        (void)adopt(app, k, i, lane);
        s->gen[i] = gen;
    }
    if (app->active_dialog || App_remote_asking() || App_root_asking()) return;
    TaskJob *job = keep_take_back(k);
    if (!job) return;
    if (job->op == TASK_OP_UNPACK || job->op == TASK_OP_ARCTEST) g_task_run_hook = arc_task_run;       /* as the commands for them do */
    App_task_launch(app, job);
    mem_free(job);
}

static bool still_shown(const Keep *k)
{
    for (int i = 0; i < TASK_LANES; i++)
        if (g_mine[i].k == k) return true;
    return false;
}

void App_keep_tick(App *app)
{
    for (int i = 0; i < KEEPERS; i++) {
        struct Seen *s = &g_seen[i];
        if (!s->k) continue;
        if (keep_alive(s->k)) {
            look_at(app, s);
        } else if (!still_shown(s->k)) {
            keep_release(s->k);
            *s = (struct Seen){};
        }
    }
}

bool App_keep_finished(App *app)
{
    struct Mine *w = &g_mine[task_lane()];
    if (!w->k) return false;
    if (w->k->said[0]) App_set_status(app, w->k->said, (int)w->k->said_kind);
    w->k = nullptr;
    App_reload_panes(app, nullptr);
    App_vfs_again(app, "");
    app->need_redraw = 1;
    return true;
}

/* "Background jobs: 2 running ... " and "... ended: 3, failed: 1 (why)" */
static void say(App *app, uint32_t runs, uint32_t done, uint32_t failed, const char *why)
{
    const LangStrings *ls = i18n_get();
    char msg[768] = "", num[24];
    const struct { uint32_t n; uint16_t slot; } part[] = {{runs, LS_keep_running}, {done, LS_keep_done}, {failed, LS_keep_failed}};
    for (size_t i = 0; i < sizeof part / sizeof *part; i++) {
        if (!part[i].n) continue;
        if (msg[0]) (void)str_cat(msg, "  ·  ", sizeof msg);
        (void)str_cat(msg, ls->s[part[i].slot], sizeof msg);
        num[u64_to_dec(part[i].n, num)] = 0;
        (void)str_cat(msg, num, sizeof msg);
    }
    if (!msg[0]) return;
    if (failed && why[0]) {
        (void)str_cat(msg, ": ", sizeof msg);
        (void)str_cat(msg, why, sizeof msg);
    }
    StatusBar_set_message((StatusBar *)(uintptr_t)app->status_bar, msg, failed ? MSG_ERR : MSG_INFO, 15000);
    app->need_redraw = 1;
}

void App_keep_look(App *app)
{
    Keep *found[KEEPERS];
    char why[512] = "";
    uint32_t runs = 0, done = 0, failed = 0;
    int n = 0, room = 0;
    for (int i = 0; i < KEEPERS; i++) room += !g_seen[i].k;
    (void)keep_past(&done, &failed, why, sizeof why);
    n = keep_find(found, room);
    for (int i = 0, k = 0; i < KEEPERS && k < n; i++) {
        if (g_seen[i].k) continue;
        Keep *rec = g_seen[i].k = found[k++];
        for (int j = 0; j < TASK_LANES; j++) runs += rec->lane[j].gen != 0;
        for (int j = 0; j < KEEP_BACK; j++) runs += rec->back[j] == BACK_READY;
        runs += rec->queued;
        done += rec->done;
        failed += rec->failed;
        if (rec->failed) (void)str_copy(why, rec->said, sizeof why);
        rec->done = rec->failed = 0;
    }
    say(app, runs, done, failed, why);
    App_keep_tick(app);
}

void App_keep_leave(App *app, bool stop)
{
    int was = task_lane();
    for (int i = 0; i < TASK_LANES; i++) {
        if (!g_mine[i].k) continue;
        App_lane_go(app, i);
        (void)os_kill(g_task_pid, SIGKILL);                            /* only the child that stands for the job */
        while (os_wait4(g_task_pid, nullptr, 0, nullptr) == -EINTR) {}
        App_undo_dropped();
        fs_task_forget();
        g_mine[i].k = nullptr;
    }
    App_lane_go(app, was);
    for (int i = 0; i < KEEPERS; i++) {
        if (!g_seen[i].k) continue;
        if (stop) __atomic_store_n(&g_seen[i].k->stop, 1, __ATOMIC_RELEASE);
        keep_release(g_seen[i].k);
        g_seen[i] = (struct Seen){};
    }
    app->task_active = task_lanes_active() != 0;
}
