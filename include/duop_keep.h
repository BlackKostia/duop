/* include/duop_keep.h - jobs that go on after Duop has ended (src/fs/task_keep.c, src/app/app_keep.c, app_keep_view.c). Freestanding C23.
 *
 * When Duop leaves jobs behind, a copy of its process without a terminal stays: the keeper. It looks after the workers and the queue exactly as the
 * interface did. Its record is a shared file in the private folder that it took over, /tmp/duop-<uid>-<pid>/keep. A Duop that starts later finds it there,
 * shows the jobs as its own and answers for them through their pages (TaskShared); the keeper stays the one that starts, signals and reaps.
 * One Duop at a time looks at a keeper. Record and pages are trusted as far as the folder is: it is ours and has mode 0700. */
#pragma once
#include "duop_lane.h"

#define KEEP_BACK 8                     /* jobs that need an answer only a terminal can give: a login, a password, root */
#define KEEP_FILE 64

typedef struct KeepLane {
    uint32_t gen;                       /* 0: nothing runs here; each job has another number */
    uint32_t op;
    int64_t start_ms, pause_ms;
    int32_t undo;                       /* the descriptor of the keeper with what Ctrl+Z needs, or -1 */
    uint32_t count;                     /* of its entries */
    char name[256];                     /* the first of them */
    char page[KEEP_FILE];               /* the file of its TaskShared */
    TaskClaim claim;
} KeepLane;

enum { BACK_FREE, BACK_READY, BACK_TAKEN };

typedef struct Keep {
    uint64_t magic;                     /* written last */
    char version[16];                   /* of the program: another one may see its pages in another way */
    char state[PATH_MAX];               /* the folder of its state: another one is another setup of Duop, whose jobs are not ours to show */
    int32_t pid, viewer;                /* viewer: the Duop that looks at it, 0 for none */
    uint32_t stop;                      /* 1: cancel everything and end */
    uint32_t queued;                    /* jobs that wait */
    uint32_t done, failed;              /* ended while nobody looked */
    uint32_t said_kind;                 /* the status line of the keeper: how the last job ended */
    char said[512];
    uint32_t back[KEEP_BACK];           /* BACK_* */
    char back_file[KEEP_BACK][KEEP_FILE];       /* the TaskJob as a file */
    KeepLane lane[TASK_LANES];
} Keep;

/* the keeper */
Keep *keep_create(intptr_t *err);                              /* an empty record of this process; keep_ready makes it known */
void keep_ready(Keep *k);
bool keep_hand_back(Keep *k, const TaskJob *job);              /* false: there is no room */
void keep_end(Keep *k);                                        /* the record goes; what ended unseen is noted for the next start */
void keep_drop_fds(const int *keep, int n);                    /* closes what belongs to the interface: terminals, pipes, sockets; not files, not those in keep */

/* whoever looks at it */
bool keep_alive(const Keep *k);
int keep_find(Keep **out, int cap);                            /* the keepers of this user that nobody looks at; they are ours now. What dead ones left is removed */
void keep_release(Keep *k);                                    /* nobody looks at it any more */
TaskShared *keep_page(const KeepLane *l);                      /* NULL: gone already */
int keep_undo(const Keep *k, const KeepLane *l);               /* a descriptor of our own, or -1 */
TaskJob *keep_take_back(Keep *k);                              /* a job that came back (mem_free it), or NULL */
bool keep_past(uint32_t *done, uint32_t *failed, char *why, size_t cap);      /* what ended unseen since the last time; asked for once */

/* logout_kills.c */
bool logout_kills(char **envp);                                /* this system ends what a user leaves behind at the logout, and this process would be among it */
