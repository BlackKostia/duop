/* src/app/app_task_lane.c - several jobs at once: which may start, and which one is in front (freestanding C23; include/duop_lane.h). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_lane.h"
#include "duop_oop.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"

typedef struct {
    TaskSnap snap;
    uint64_t dlg_at, last_ms;
    uint32_t hidden;
} View;

static View g_view[TASK_LANES];                        /* of the lanes that are not chosen */
static TaskClaim g_claim[TASK_LANES];

void App_lane_go(App *app, int lane)
{
    int was = task_lane();
    if (lane == was) return;
    g_view[was] = (View){.dlg_at = app->task_dlg_at, .last_ms = app->task_last_ms, .hidden = app->task_hidden};
    mem_copy(&g_view[was].snap, app->task_snap, sizeof(TaskSnap));
    task_lane_select(lane);
    const View *v = &g_view[lane];
    mem_copy(app->task_snap, &v->snap, sizeof(TaskSnap));
    app->task_dlg_at = v->dlg_at;
    app->task_last_ms = v->last_ms;
    app->task_hidden = v->hidden;
}

void App_lane_claim(const TaskJob *job)
{
    TaskClaim *c = &g_claim[task_lane()];
    if (job) task_claim(job, c);
    else c->all = true;
}

void App_lane_claimed(const TaskClaim *c) { mem_copy(&g_claim[task_lane()], c, sizeof *c); }

const TaskClaim *App_lane_claim_of(int lane) { return &g_claim[lane]; }

/* the window that is open is about the chosen lane: another job that starts may not take its place under the hands of the user */
static bool pinned(const App *app)
{
    const Dialog *d = (const Dialog *)(uintptr_t)app->active_dialog;
    return d && (d->op_tag == OP_CONFLICT || d->op_tag == OP_PROGRESS);
}

void App_lane_front(App *app, int lane)
{
    if (!task_lane_active(lane) && !pinned(app))
        for (int i = 0; i < TASK_LANES; i++)
            if (task_lane_active(i)) {
                lane = i;
                break;
            }
    if (lane == task_lane()) return;
    App_lane_go(app, lane);
    if (task_lane_active(lane)) input_set_wake_fd(fs_task_wake_fd());
    app->need_redraw = 1;
}

void App_lane_begun(App *app, int was)
{
    int lane = task_lane();
    if (lane == was || !task_lane_active(was)) return;
    if (pinned(app)) {
        app->task_hidden = 1;
        App_lane_front(app, was);
    } else {
        g_view[was].hidden = 1;                        /* its window does not open by itself later */
    }
}

void App_task_switch(App *app, int step)
{
    int lane = task_lane();
    if (task_lanes_active() < 2) return;
    do lane = (lane + step + TASK_LANES) % TASK_LANES;
    while (!task_lane_active(lane));
    app->task_hidden = 1;
    App_lane_front(app, lane);
    app->task_hidden = 0;
    fs_task_snapshot((TaskSnap *)(void *)app->task_snap);
}

/* a lane where nothing runs and nothing waits for an answer, or -1 */
static int free_lane(void)
{
    for (int i = 0; i < TASK_LANES; i++)
        if (!task_lane_active(i) && !App_remote_holds(i)) return i;
    return -1;
}

int App_lane_free(void) { return free_lane(); }

static bool fits(const TaskClaim *c)
{
    for (int i = 0; i < TASK_LANES; i++)
        if (task_lane_active(i) && task_claims_clash(c, &g_claim[i])) return false;
    return task_lanes_active() < g_cfg_parallel_jobs;
}

int App_lane_for(const TaskJob *job)
{
    static TaskClaim mine, other;
    if (!task_lanes_active()) return free_lane();
    if (job->op == TASK_OP_ARCOPEN) {                  /* it never waits: the start in a lane that works says so */
        int i = 0;
        while (!task_lane_active(i)) i++;
        return i;
    }
    if (task_lanes_active() >= g_cfg_parallel_jobs) return -1;
    task_claim(job, &mine);
    if (!fits(&mine)) return -1;
    const TaskJob *q;
    for (uint32_t i = 0; (q = task_queue_at(i)); i++) {        /* nor does it overtake one it would have to wait for */
        task_claim(q, &other);
        if (task_claims_clash(&mine, &other)) return -1;
    }
    return free_lane();
}

/* the oldest waiting job that may run now, taken from the queue, and its lane; NULL when all have to wait */
static TaskJob *next(int *lane)
{
    uint32_t n = task_queue_count();
    if (!n || (*lane = free_lane()) < 0) return nullptr;
    if (!task_lanes_active()) return task_queue_take(0);
    if (task_lanes_active() >= g_cfg_parallel_jobs) return nullptr;
    TaskClaim *c = mem_alloc(n * sizeof *c);
    if (!c) return nullptr;                            /* it starts when nothing else runs */
    uint32_t i = 0;
    for (bool ok = false; i < n; i++) {
        task_claim(task_queue_at(i), &c[i]);
        ok = fits(&c[i]);
        for (uint32_t k = 0; ok && k < i; k++) ok = !task_claims_clash(&c[i], &c[k]);
        if (ok) break;
    }
    mem_free(c);
    return i < n ? task_queue_take(i) : nullptr;
}

void App_task_queue_next(App *app)
{
    int lane;
    for (TaskJob *job; (job = next(&lane));) {
        bool runs = App_task_run(app, job, lane);
        if (job->op == TASK_OP_TRASH && !runs) App_trash_not_started();
        mem_free(job);
    }
}
