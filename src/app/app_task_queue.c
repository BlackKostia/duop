/* src/app/app_task_queue.c - a task started while another one runs waits its turn (freestanding C23).
 *
 * App_task_launch hands a job here that cannot run beside those that run: a copy waits in the queue of src/fs/task_queue.c and the status line says
 * so. When a task ends (App_task_tick, after its result is shown), the oldest waiting job that may run starts (app_task_lane.c); one that cannot
 * start reports why and the next one is tried. Quitting drops what still waits (App_task_shutdown). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

void App_task_enqueue(App *app, const TaskJob *job)
{
    intptr_t n = task_queue_push(job);
    if (n < 0) {
        if (n == -EBUSY) App_set_status(app, i18n_get()->s[LS_err_busy], MSG_ERR);   /* the queue is full */
        else task_status_errno(app, n);
        return;
    }
    char msg[256];
    size_t at = str_copy(msg, i18n_get()->s[LS_task_queued], sizeof msg - 24);
    (void)u64_to_dec((uint64_t)n, msg + at);
    App_set_status(app, msg, MSG_INFO);
}
