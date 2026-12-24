/* src/fs/sync_plan.c - the rows of a synchronisation: read, written, and what may be done about each (freestanding C23; include/duop_sync.h). */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sync.h"
#include "duop_sys.h"

/* a row that can be used: it ends where it says, its name is one and stays in the folder */
static bool sound(const SyncRow *r, size_t left)
{
    if (left < sizeof *r + 8 || r->len < sizeof *r + 8 || r->len > left || (r->len & 7) || r->kind < SYNC_LEFT || r->kind > SYNC_UNREAD || r->act > SYNC_DELETE) return false;
    size_t n = 0, cap = r->len - sizeof *r, part = 0;
    for (; n < cap && r->name[n]; n++) {
        if (r->name[n] != '/') continue;
        if (n == part) return false;
        part = n + 1;
    }
    if (!n || n == cap || n >= PATH_MAX || n == part) return false;
    for (const char *p = r->name; p; p = str_chr(p, '/') ? str_chr(p, '/') + 1 : nullptr)
        if (p[0] == '.' && (!p[1] || p[1] == '/' || (p[1] == '.' && (!p[2] || p[2] == '/')))) return false;
    return sync_allowed(r, r->act);
}

int sync_plan_load(int fd, SyncPlan *p)
{
    SyncHead h;
    *p = (SyncPlan){};
    if (os_lseek(fd, 0, 0) < 0 || sys_read_retry(fd, &h, sizeof h) != sizeof h || h.magic != SYNC_MAGIC || h.len > UINT32_MAX || h.rows > h.len / sizeof(SyncRow)) return -EIO;
    p->buf = mem_alloc(sizeof h + h.len);
    p->row = mem_alloc(((size_t)h.rows + 1) * sizeof(SyncRow *));
    int err = p->buf && p->row ? 0 : -ENOMEM;
    size_t got = 0, at = 0;
    while (!err && got < h.len) {
        intptr_t r = sys_read_retry(fd, p->buf + sizeof h + got, h.len - got);
        if (r <= 0) err = r < 0 ? (int)r : -EIO;
        else got += (size_t)r;
    }
    for (uint32_t i = 0; !err && i < h.rows; i++) {
        SyncRow *row = (SyncRow *)(void *)(p->buf + sizeof h + at);
        if (!sound(row, h.len - at)) err = -EIO;
        else p->row[i] = row, at += row->len;
    }
    if (err) {
        sync_plan_free(p);
        return err;
    }
    mem_copy(p->buf, &h, sizeof h);
    p->head = (SyncHead *)(void *)p->buf;
    return 0;
}

int sync_plan_store(int fd, const SyncPlan *p)
{
    intptr_t r = os_lseek(fd, 0, 0);
    if (r >= 0) r = sys_write_all(fd, p->buf, sizeof *p->head + p->head->len);
    return r < 0 ? (int)r : 0;
}

void sync_plan_free(SyncPlan *p)
{
    mem_free(p->buf);
    mem_free(p->row);
    *p = (SyncPlan){};
}

bool sync_allowed(const SyncRow *r, uint32_t act)
{
    if (act == SYNC_SKIP) return true;
    if (r->kind == SYNC_KIND || r->kind == SYNC_UNREAD) return false;
    if (act == SYNC_DELETE) return r->kind == SYNC_LEFT || r->kind == SYNC_RIGHT;      /* never both copies of a file */
    return act == SYNC_TO_RIGHT ? r->kind != SYNC_RIGHT : act == SYNC_TO_LEFT && r->kind != SYNC_LEFT;
}

void sync_mode(SyncPlan *p, uint32_t mode)
{
    static const uint8_t act[SYNC_MODES][SYNC_UNREAD + 1] = {
        [SYNC_MODE_NEWER] = {[SYNC_LEFT] = SYNC_TO_RIGHT, [SYNC_RIGHT] = SYNC_TO_LEFT, [SYNC_LEFT_NEW] = SYNC_TO_RIGHT, [SYNC_RIGHT_NEW] = SYNC_TO_LEFT},
        [SYNC_MODE_RIGHT] = {[SYNC_LEFT] = SYNC_TO_RIGHT, [SYNC_LEFT_NEW] = SYNC_TO_RIGHT, [SYNC_RIGHT_NEW] = SYNC_TO_RIGHT, [SYNC_DIFF] = SYNC_TO_RIGHT},
        [SYNC_MODE_MIRROR_RIGHT] = {[SYNC_LEFT] = SYNC_TO_RIGHT, [SYNC_RIGHT] = SYNC_DELETE, [SYNC_LEFT_NEW] = SYNC_TO_RIGHT, [SYNC_RIGHT_NEW] = SYNC_TO_RIGHT,
                                    [SYNC_DIFF] = SYNC_TO_RIGHT},
        [SYNC_MODE_LEFT] = {[SYNC_RIGHT] = SYNC_TO_LEFT, [SYNC_LEFT_NEW] = SYNC_TO_LEFT, [SYNC_RIGHT_NEW] = SYNC_TO_LEFT, [SYNC_DIFF] = SYNC_TO_LEFT},
        [SYNC_MODE_MIRROR_LEFT] = {[SYNC_LEFT] = SYNC_DELETE, [SYNC_RIGHT] = SYNC_TO_LEFT, [SYNC_LEFT_NEW] = SYNC_TO_LEFT, [SYNC_RIGHT_NEW] = SYNC_TO_LEFT,
                                   [SYNC_DIFF] = SYNC_TO_LEFT},
    };
    for (uint32_t i = 0; i < p->head->rows; i++) p->row[i]->act = act[mode < SYNC_MODES ? mode : 0][p->row[i]->kind];
}

SyncCount sync_count(const SyncPlan *p)
{
    SyncCount c = {};
    for (uint32_t i = 0; i < p->head->rows; i++) {
        const SyncRow *r = p->row[i];
        const SyncSide *s = &r->side[r->act == SYNC_DELETE ? r->kind == SYNC_RIGHT : r->act == SYNC_TO_LEFT];
        if (r->act == SYNC_SKIP) continue;
        if (r->act == SYNC_DELETE) {
            c.del += (uint32_t)s->files;
            continue;
        }
        c.copy += (uint32_t)s->files;
        c.replace += r->kind != SYNC_LEFT && r->kind != SYNC_RIGHT;
        c.bytes += s->size;
    }
    return c;
}
