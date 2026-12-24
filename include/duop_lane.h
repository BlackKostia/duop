/* include/duop_lane.h - several jobs of the background worker at the same time (src/fs/task_lane.c, task_claim.c, src/app/app_task_lane.c).
 *
 * Everything the interface knows of a running job is the state of one lane: the g_task_* of duop_task.h are those of the chosen lane, and every module that
 * keeps something for a job keeps it once for each lane. So the code for one job works for the chosen one. Between two ticks the lane in front is chosen,
 * the one that the window and the status line show.
 *
 * A job may start beside others when it has no disk or host in common with them, and changes nothing that another one reads or changes. */
#pragma once
#include "duop_task.h"

#define TASK_LANES 4

int task_lane(void);                                           /* the chosen one */
void task_lane_select(int lane);
bool task_lane_active(int lane);                               /* a worker runs in it */
int task_lanes_active(void);                                   /* in how many */
int task_lane_place(void);                                     /* the chosen one among those that run, from 1 */

/* what a job needs for itself */
#define CLAIM_KEYS 4
#define CLAIM_NAMES 16
typedef struct TaskClaim {
    uint64_t key[CLAIM_KEYS];                                  /* disks, or hosts */
    uint32_t keys;
    bool all;                                                  /* nothing may run beside it */
    bool archive;                                              /* one job with an archive at a time: the interface asks for its password */
    bool takes;                                                /* src does not stay as it is */
    bool into;                                                 /* the names go into the folder dst */
    uint64_t name[CLAIM_NAMES];                                /* a bit for each name, by its hash */
    char src[PATH_MAX], dst[PATH_MAX];                         /* on this computer, behind symbolic links; "" when there is none */
} TaskClaim;

void task_claim(const TaskJob *job, TaskClaim *out);
bool task_claims_clash(const TaskClaim *a, const TaskClaim *b);
