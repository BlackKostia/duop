/* include/duop_locks.h - which processes hold a file or a folder (src/fs/proc_locks.c, proc_locks_job.c). Freestanding C23. */
#pragma once
#include "duop_abi.h"
#include "duop_config.h"

enum {                                                         /* ProcHold.how */
    HOLD_READ = 1, HOLD_WRITE = 2, HOLD_LOCK = 4,              /* an open descriptor; it has a file lock */
    HOLD_MAP = 8, HOLD_EXE = 16, HOLD_CWD = 32, HOLD_ROOT = 64,
};

typedef struct ProcHold {
    int32_t pid;
    uint32_t how;
    uint64_t start;                                            /* start time: a later process with the same PID has another one */
    char name[24];
} ProcHold;

typedef struct HoldTarget {
    uint64_t dev, ino;
    bool dir;                                                  /* a folder: whatever lies below it counts too */
    char path[PATH_MAX];                                       /* as the kernel names it */
} HoldTarget;

int proc_hold_target(const char *path, HoldTarget *t);         /* 0 or -errno (links are followed) */

/* looks through every process but `skip` and the caller, calling found() for those that hold t until it returns false; how many could not be
 * looked into for lack of rights (at least 1 when /proc hides foreign processes), or -errno */
int proc_hold_scan(const HoldTarget *t, int skip, bool (*found)(void *ctx, const ProcHold *p), void *ctx);

int proc_hold_term(const ProcHold *p);                         /* SIGTERM to exactly that process: 0, -ESRCH it has ended, -EPERM, -ENOSYS */

/* the same scan in a process of its own: a file system that does not answer stops that one, never the UI */
#define HOLD_MAX 256
#define HOLD_DEADLINE_MS 10000
enum { HOLD_IDLE = 0, HOLD_RUNNING = 1, HOLD_DONE = 2, HOLD_CUT = 3 };   /* CUT: ended early (time, more than HOLD_MAX, an error) */
typedef struct HoldJob {
    int32_t state, fd, pid, hidden;
    int64_t deadline;
    uint32_t n, part;                                          /* results; bytes of the next one that have arrived */
    ProcHold v[HOLD_MAX + 1];
} HoldJob;
int hold_job_start(HoldJob *j, const char *path);              /* 0 or -errno; fd is readable when there is something for hold_job_poll */
bool hold_job_poll(HoldJob *j);                                /* true: something changed */
void hold_job_stop(HoldJob *j);                                /* ends a running scan */

/* the window (src/ui/locks_dialog.c); tick and timeout are called by the event loop */
typedef struct App App;
typedef struct Dialog Dialog;
Dialog *LocksDialog_new(App *app, const char *path, int *err);
void locks_tick(void);
int locks_timeout(int timeout_ms);
