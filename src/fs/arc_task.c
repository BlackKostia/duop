/* src/fs/arc_task.c - the TaskWorker's entry for unpacking, testing and packing archives (freestanding C23).
 *
 * TASK_OP_UNPACK: job->src_dir is the archive file, job->dst the destination folder, job->names "<folder>\0<member>\0..." with job->count
 * members (0: the whole archive), job->join_dst bit 1 = smart unpack, bit 2 = without a password. TASK_OP_ARCTEST needs only the archive. The totals and progress
 * go to the shared page (TaskShared, via the fs_progress_* hooks of the engine); the number of members skipped for being unsafe,
 * unsupported or damaged is published for the UI to report after the worker is reaped. TASK_OP_PACK: job->src_dir is the base folder, job->names the
 * count entries and after them the exclude patterns (to names_len), job->dst the archive to create, job->join_dst its format (ARC_PACK_*, bits 0-1)
 * and level + 1 (bits 4-7; 0: the default 6); see arc_pack.c. TASK_OP_ARCOPEN: see arc_open_task.c. */
#include "duop_arclimits.h"
#include "duop_arcpack.h"
#include "duop_arcedit.h"
#include "duop_arcunpack.h"
#include "duop_arcvfs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_string.h"

#define JOB_SMART 2u
#define JOB_SKIP_LOCKED 4u                 /* the user has no password: leave the encrypted members out */

intptr_t arc_task_run(const TaskJob *job, TaskShared *shm)
{
    ArcUnpackReport r;
    intptr_t rc;
    if (job->op == TASK_OP_PACK) {                                   /* names for the engine: "<base folder>\0<entry>\0..." */
        size_t bl = str_len(job->src_dir) + 1, used = 0;
        char *names = mem_alloc(bl + job->names_len + 2);             /* zero-filled: the patterns end with two NULs */
        if (!names) return -ENOMEM;
        __builtin_memcpy(names, job->src_dir, bl);
        __builtin_memcpy(names + bl, job->names, job->names_len);
        for (uint32_t k = 0; k < job->count && used < job->names_len; k++) used += str_len(job->names + used) + 1;
        uint32_t lv = (job->join_dst >> 4) & 15;
        ArcPackOpts po = {job->join_dst & 3, lv ? lv - 1 : 6, 0, 0, 0, used < job->names_len ? names + bl + used : nullptr, nullptr, nullptr};
        ArcPackReport pr;
        rc = arc_pack(job->dst, names, job->count, &po, &pr);
        shm->skipped = pr.skipped;
        mem_free(names);
        return rc;
    }
    secret_after_fork();
    if (job->op == TASK_OP_ARCOPEN) return arc_open_decode(job, shm);   /* a compressed archive unpacked for browsing (arc_open_task.c) */
    if (job->op == TASK_OP_ARCEDIT) {                                /* delete / rename / add: the archive written again (arc_edit.c) */
        ArcEditOpts eo = {job->join_dst & 3, 6, job->names, job->count, job->dst};
        ArcEditReport er;
        rc = arc_edit(job->src_dir, &eo, &er);
        shm->skipped = er.pack.kept + er.pack.skipped;
        return rc;
    }
    g_secret_ask = !(job->join_dst & JOB_SKIP_LOCKED);
    if (job->op == TASK_OP_ARCTEST) {
        rc = arc_test(job->src_dir, &r);
    } else {
        ArcUnpackOpts o = {0, (job->join_dst & JOB_SMART) != 0, 0, ARC_BOMB_FLOOR, g_arc_bomb_ratio};
        rc = arc_unpack(job->src_dir, job->dst, job->names, job->count, &o, &r);
    }
    secret_forget();
    shm->skipped = r.skipped + r.damaged;
    return rc;
}
