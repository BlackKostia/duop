/* src/fs/task_queue.c - the jobs that wait while the background worker runs (freestanding C23).
 *
 * The worker runs one job at a time (one fork, one shared page). A job started meanwhile is no longer refused with -EBUSY: a copy of it waits
 * here, first in first out, and the app starts the oldest one when the running job ends. The queue is bounded (TASK_QUEUE_MAX jobs, each a
 * single heap block of its fixed part plus the names it uses), so a key held down cannot exhaust memory. */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_task.h"

static TaskJob *g_queue[TASK_QUEUE_MAX];
static uint32_t g_head, g_count;

intptr_t task_queue_push(const TaskJob *job)
{
    if (g_count >= TASK_QUEUE_MAX) return -EBUSY;
    size_t size = sizeof *job + (size_t)job->names_len;
    TaskJob *copy = mem_alloc(size + 16);                              /* the slack every producer of a job allocates too */
    if (!copy) return -ENOMEM;
    mem_zero(copy, size + 16);
    mem_copy(copy, job, size);
    uint32_t at = (g_head + g_count) % TASK_QUEUE_MAX;
    g_queue[at] = copy;
    g_count++;
    return (intptr_t)g_count;
}

TaskJob *task_queue_pop(void)
{
    if (!g_count) return nullptr;
    TaskJob *j = g_queue[g_head];
    g_queue[g_head] = nullptr;
    g_head = (g_head + 1) % TASK_QUEUE_MAX;
    g_count--;
    return j;
}

uint32_t task_queue_count(void) { return g_count; }

void task_queue_clear(void)
{
    for (uint32_t i = 0; i < TASK_QUEUE_MAX; i++) {
        TaskJob *j = g_queue[i];
        g_queue[i] = nullptr;
        mem_free(j);
    }
    g_head = g_count = 0;
}
