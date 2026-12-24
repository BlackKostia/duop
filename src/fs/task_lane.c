/* src/fs/task_lane.c - which of the running workers the g_task_* mean (freestanding C23; include/duop_lane.h). */
#include "duop_lane.h"

typedef struct Lane {
    TaskShared *shm;
    int64_t start_ms, pause_ms, pause_at, cancel_at;
    int pid, paused, wake_fd, op;
} Lane;

static Lane g_lanes[TASK_LANES];
static int g_at;

int task_lane(void) { return g_at; }

void task_lane_select(int lane)
{
    if (lane == g_at) return;
    g_lanes[g_at] = (Lane){g_task_shm, g_task_start_ms, g_task_pause_ms, g_task_pause_at, g_task_cancel_at, g_task_pid, g_task_paused, g_task_wake_fd, g_task_op};
    const Lane *l = &g_lanes[g_at = lane];
    g_task_shm = l->shm;
    g_task_start_ms = l->start_ms;
    g_task_pause_ms = l->pause_ms;
    g_task_pause_at = l->pause_at;
    g_task_cancel_at = l->cancel_at;
    g_task_pid = l->pid;
    g_task_paused = l->paused;
    g_task_wake_fd = l->wake_fd;
    g_task_op = l->op;
}

bool task_lane_active(int lane) { return (lane == g_at ? g_task_pid : g_lanes[lane].pid) != 0; }

int task_lanes_active(void)
{
    int n = 0;
    for (int i = 0; i < TASK_LANES; i++) n += task_lane_active(i);
    return n;
}

int task_lane_place(void)
{
    int n = 1;
    for (int i = 0; i < g_at; i++) n += task_lane_active(i);
    return n;
}
