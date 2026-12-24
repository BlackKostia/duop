/* include/duop_sync.h - two folders made alike: what differs, what is to be done about each row, and the doing (src/fs/sync_*.c, src/app/app_sync.c,
 * src/ui/sync_dialog.c). Freestanding C23.
 *
 * Both steps are jobs of the background worker (TASK_OP_SFTP + SFTP_OP_COMPARE / _SYNC), each side is a folder of this computer or of a server. The rows
 * travel in a file without a name whose descriptor both processes have (TaskJob.count). */
#pragma once
#include "duop_abi.h"

/* what a row is about */
enum { SYNC_LEFT = 1, SYNC_RIGHT,          /* only there */
       SYNC_LEFT_NEW, SYNC_RIGHT_NEW,      /* on both sides, that one is newer */
       SYNC_DIFF,                          /* they differ, the time does not tell which one is right */
       SYNC_KIND,                          /* a file here, a folder or link there */
       SYNC_UNREAD };                      /* could not be looked at */
enum { SYNC_SKIP, SYNC_TO_RIGHT, SYNC_TO_LEFT, SYNC_DELETE };
enum { SYNC_MODE_NEWER, SYNC_MODE_RIGHT, SYNC_MODE_MIRROR_RIGHT, SYNC_MODE_LEFT, SYNC_MODE_MIRROR_LEFT, SYNC_MODES };      /* MIRROR: what only the target has goes */

typedef struct SyncSide { uint64_t size, files; uint32_t mode, mtime; } SyncSide;      /* mode 0: not there; a folder: everything in it, itself counted */
typedef struct SyncRow {
    SyncSide side[2];
    uint32_t len;                          /* of the row, a multiple of 8 */
    uint8_t kind, act, pad[2];
    char name[];                           /* the path below both folders */
} SyncRow;
typedef struct SyncHead { uint64_t magic, len; uint32_t rows, same, odd, content; } SyncHead;      /* len: of all rows; same: files alike; odd: no file, folder or link */
#define SYNC_MAGIC 0x31434e5953504f44ull

typedef struct SyncPlan { char *buf; SyncHead *head; SyncRow **row; } SyncPlan;        /* row: head->rows of them, sorted by name */
typedef struct SyncCount { uint32_t copy, replace, del; uint64_t bytes; } SyncCount;    /* replace: how many of copy take the place of something; del: entries */

int sync_plan_load(int fd, SyncPlan *p);                       /* 0 or -errno; what is in the file is not trusted */
int sync_plan_store(int fd, const SyncPlan *p);
void sync_plan_free(SyncPlan *p);
bool sync_allowed(const SyncRow *r, uint32_t act);
void sync_mode(SyncPlan *p, uint32_t mode);                    /* the actions of every row */
SyncCount sync_count(const SyncPlan *p);

struct App;
struct Dialog;
struct Dialog *SyncDialog_new(struct App *app, SyncPlan *plan, const char *left, const char *right);      /* src/ui/sync_dialog.c; plan and both texts have to stay */
