/* src/app/app_stack_task.c - copy, move, delete and pack of the entries of a Drop Stack pane (freestanding C23).
 *
 * A TaskJob has one source folder, so the chosen entries are grouped by the folder they lie in and every group becomes a job of its own; the
 * first starts, the others wait in the task queue. Conflicts, verify_copy, ops.log and progress work as for any other job. Files that are
 * gone are left out and counted. For a move or a delete an entry below another chosen one is not named twice: it goes with its folder. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct {
    const char *path;                                                  /* in the name pool of the model */
    uint32_t dir_len;                                                  /* its folder: path[0 .. dir_len) without the last '/', 0 for the root */
    bool done;
} Pick;

typedef struct { Pick *v; uint32_t n, gone; } Picks;

static bool same(const char *a, const char *b, size_t n)
{
    while (n && *a == *b) a++, b++, n--;
    return !n;
}

/* path lies below the folder dir[0 .. n) */
static bool below(const char *path, const char *dir, size_t n) { return same(path, dir, n) && path[n] == '/'; }

/* the chosen entries whose files are there: 0 (free v), or -ENOMEM */
static int collect(DirModel *m, const FilePane *pane, Picks *p)
{
    *p = (Picks){};
    p->v = mem_alloc((m->count + 1) * sizeof *p->v);
    if (!p->v) return -ENOMEM;
    bool marked = DirModel_count_selected(m, nullptr) > 0;
    for (uint64_t i = 0; i < m->count; i++) {
        const FileEntry *e = DirModel_get_entry(m, (intptr_t)i);
        if ((e->flags & FE_IS_PARENT) || !(marked ? (e->flags & FE_SELECTED) != 0 : i == pane->cursor)) continue;
        const char *path = m->name_pool + e->name_off;
        FileStat st;
        int r = os_statat(AT_FDCWD, path, &st, 0);
        if (r == -ENOENT || r == -ENOTDIR) p->gone++;
        else p->v[p->n++] = (Pick){path, (uint32_t)(path_basename(path) - path - 1), false};
    }
    return 0;
}

/* entries below another chosen one are done with it */
static void drop_nested(Picks *p)
{
    for (uint32_t i = 0; i < p->n; i++)
        for (uint32_t k = 0; k < p->n && !p->v[i].done; k++)
            if (k != i && below(p->v[i].path, p->v[k].path, str_len(p->v[k].path))) p->v[i].done = true;
}

static bool same_dir(const Pick *a, const Pick *b) { return a->dir_len == b->dir_len && same(a->path, b->path, a->dir_len); }

/* the pick starts a group: no earlier one that is still to do lies in its folder */
static bool leads(const Picks *p, uint32_t i)
{
    if (p->v[i].done) return false;
    for (uint32_t k = 0; k < i; k++)
        if (!p->v[k].done && same_dir(&p->v[k], &p->v[i])) return false;
    return true;
}

static uint32_t groups(const Picks *p)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->n; i++) n += leads(p, i);
    return n;
}

/* the job of the folder that pick `first` leads: every pick there, which are then done; NULL without memory */
static TaskJob *group_job(Picks *p, uint32_t first, int op, const char *dst, bool join)
{
    size_t len = 0;
    for (uint32_t i = first; i < p->n; i++)
        if (!p->v[i].done && same_dir(&p->v[i], &p->v[first])) len += str_len(p->v[i].path) - p->v[i].dir_len;
    TaskJob *job = mem_alloc(sizeof *job + len + 16);
    if (!job) return nullptr;
    mem_zero(job, sizeof *job + len + 16);
    job->op = (uint32_t)op;
    job->join_dst = join;
    const Pick lead = p->v[first];
    (void)str_copy(job->src_dir, lead.dir_len ? lead.path : "/", lead.dir_len ? lead.dir_len + 1 : 2);
    if (dst) (void)str_copy(job->dst, dst, PATH_MAX);
    for (uint32_t i = first; i < p->n; i++) {
        if (p->v[i].done || !same_dir(&p->v[i], &lead)) continue;
        const char *name = p->v[i].path + lead.dir_len + 1;
        size_t n = str_len(name) + 1;
        mem_copy(job->names + job->names_len, name, n);
        job->names_len += n;
        job->count++;
        p->v[i].done = true;
    }
    return job;
}

/* 1: the entries go into dst; 0: dst is the new name of the only one (it does not exist, or is a file); or -errno */
static int joins(const char *dst, bool single)
{
    FileStat st;
    if (!single) return 1;
    int r = os_statat(AT_FDCWD, dst, &st, 1);
    if (r == -ENOENT) return 0;
    return r < 0 ? r : (st.mode & S_IFMT) == S_IFDIR;
}

void App_stack_task(App *app, int op, const char *dst)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    Picks p;
    int r = collect(m, pane, &p);
    if (r < 0) {
        task_status_errno(app, r);
        return;
    }
    bool leaving = op != TASK_OP_COPY;
    if (leaving) drop_nested(&p);
    int join = op == TASK_OP_DELETE ? 0 : joins(dst, p.n == 1 && DirModel_count_selected(m, nullptr) == 0);
    uint32_t room = TASK_QUEUE_MAX - task_queue_count() + !fs_task_is_active();
    if (join < 0) {
        task_status_errno(app, join);
    } else if (groups(&p) > room) {                                    /* all of them or none */
        App_set_status(app, i18n_get()->s[LS_err_busy], MSG_ERR);
    } else {
        for (uint32_t i = 0; leaving && i < p.n; i++) drop_stack_leaving(p.v[i].path);
        for (uint32_t i = 0; i < p.n; i++) {
            if (p.v[i].done) continue;
            TaskJob *job = group_job(&p, i, op, dst, join);
            if (!job) {
                task_status_errno(app, -ENOMEM);
                break;
            }
            if (App_remote_adopt(app, job)) App_task_launch(app, job);
            mem_free(job);
        }
        if (p.gone) App_stack_status(app, LS_stack_gone, p.gone, MSG_WARN);
    }
    mem_free(p.v);
}

/* the length of the deepest folder that holds every pick (0: only the root does) */
static size_t common_dir(const Picks *p)
{
    size_t bl = p->n ? p->v[0].dir_len : 0;
    for (uint32_t i = 1; i < p->n; i++)
        while (bl && !(bl <= p->v[i].dir_len && below(p->v[i].path, p->v[0].path, bl)))
            do bl--; while (bl && p->v[0].path[bl] != '/');
    return bl;
}

int App_stack_names(App *app, StackNames *out)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    Picks p;
    *out = (StackNames){};
    int r = collect((DirModel *)(uintptr_t)pane->model, pane, &p);
    if (r < 0) return r;
    drop_nested(&p);
    size_t bl = common_dir(&p), total = bl + 1;
    for (uint32_t i = 0; i < p.n; i++) total += str_len(p.v[i].path) + 1;
    r = !p.n ? -ENOENT : !bl ? -EXDEV : 0;
    if (!r && !(out->base = mem_alloc(total))) r = -ENOMEM;
    if (!r) {
        out->names = out->base + str_copy(out->base, p.v[0].path, bl + 1) + 1;
        for (uint32_t i = 0; i < p.n; i++) {
            if (p.v[i].done) continue;
            size_t n = str_len(p.v[i].path + bl + 1) + 1;
            mem_copy(out->names + out->used, p.v[i].path + bl + 1, n);
            out->used += n;
            out->count++;
        }
    }
    mem_free(p.v);
    return r;
}
