/* src/ui/file_pane_tabs.c - FilePane tabs and navigation history helpers
 * (freestanding C23; replaces src/ui/file_pane_tabs.s,
 * kept as tests/harness/file_pane_tabs_reference.s). */
#include "duop_app.h"
#include "duop_arcvfs.h"
#include "duop_classes.h"
#include "duop_du.h"
#include "duop_fs.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_ui.h"

NavTab *fp_get_active_tab(FilePane *self)
{
    NavTab *tabs = (NavTab *)(uintptr_t)self->tabs;
    if (!tabs) return nullptr;
    int idx = (int32_t)self->active_tab;
    if (idx < 0 || idx >= (int32_t)self->tab_count) return nullptr;
    return &tabs[idx];
}

/* never 0, which is "nothing is waited for" */
static int32_t fp_place(const DirModel *m)
{
    uint32_t h = 2166136261u;
    for (const char *p = m->path; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return (int32_t)(h | 1);
}

static void fp_save_tab(FilePane *self)
{
    NavTab *t = fp_get_active_tab(self);
    if (!t) return;
    DirModel *m = (DirModel *)(uintptr_t)self->model;
    if (t->waits && t->waits == fp_place(m)) return;                   /* its server has not answered: the pane still shows what was there before */
    t->waits = 0;
    t->cursor = (int32_t)self->cursor;
    t->scroll = (int32_t)self->scroll;
    t->sort_mode = m->du_mode ? m->du_back >> 1 : m->sort_mode;        /* Disk Usage is a view of the pane with an order of its own */
    t->sort_desc = m->du_mode ? m->du_back & 1 : m->sort_desc;
    t->show_hidden = m->show_hidden;
    (void)str_copy(t->filter, dm_is_list(m) ? "" : m->filter, FILTER_MAX);      /* hits and the stack come back as the folder they were made in */
    size_t n = str_copy(t->path, m->path, PATH_MAX) + 1;
    if (m->virtual_mode != 2) return;                                  /* an archive: its file, and behind the NUL the folder inside */
    bool nested;
    n = str_copy(t->path, arc_vfs_file(m, &nested), PATH_MAX) + 1;
    if (n < PATH_MAX) (void)str_copy(t->path + n, nested ? "" : arc_vfs_sub(m), PATH_MAX - n);
}

/* DirModel_chdir has cleared the one of the tab before */
static void fp_put_filter(DirModel *m, const NavTab *t)
{
    if (!str_cmp(m->filter, t->filter)) return;
    (void)str_copy(m->filter, t->filter, FILTER_MAX);
    DirModel_apply_filter(m);
}

const NavTab *FilePane_tab_due(FilePane *self)
{
    NavTab *t = fp_get_active_tab(self);
    if (!t || !t->waits || t->waits != fp_place((DirModel *)(uintptr_t)self->model)) return nullptr;
    t->waits = 0;
    return t;
}

void FilePane_tab_came(FilePane *self, const NavTab *t) { fp_put_filter((DirModel *)(uintptr_t)self->model, t); }

/* the pane shows its active tab again, as it was left */
static void fp_show_tab(FilePane *self)
{
    NavTab *t = fp_get_active_tab(self);
    if (!t) return;
    DirModel *m = (DirModel *)(uintptr_t)self->model;
    if (m->du_mode) {
        m->du_back = t->sort_mode * 2 + t->sort_desc;
    } else {
        m->sort_mode = t->sort_mode;
        m->sort_desc = t->sort_desc;
    }
    m->show_hidden = t->show_hidden;
    t->waits = 0;
    intptr_t rc = DirModel_chdir(m, t->path);
    if (rc >= 0) fp_put_filter(m, t);
    if (rc >= 0 && m->du_mode) (void)dir_du_populate(m);
    self->cursor = rc < 0 ? 0 : (uint32_t)t->cursor;
    self->scroll = rc < 0 ? 0 : (uint32_t)t->scroll;
    size_t n = str_len(t->path) + 1;
    if (rc < 0 && App_tab_place((App *)(uintptr_t)self->app, self, t->path, n < PATH_MAX ? t->path + n : "", rc)) t->waits = fp_place(m);
    else if (rc < 0 && m->virtual_mode == 2) fp_put_filter(m, t);      /* an archive; a folder that is gone gave way to another one */
    FilePane_ensure_visible(self);
}

intptr_t FilePane_nav_to(FilePane *self, const char *path)
{
    DirModel *m = (DirModel *)(uintptr_t)self->model;
    intptr_t rc = DirModel_chdir(m, path);
    if (rc < 0) return rc;
    if (m->du_mode) dir_du_populate(m);
    self->cursor = 0;
    self->scroll = 0;
    FilePane_ensure_visible(self);
    NavTab *t = fp_get_active_tab(self);
    if (t) nav_hist_push(t, m->path);
    nav_frecency_record(m->path);
    return 0;
}

static int fp_hist_step(FilePane *self, const char *(*step_fn)(NavTab *))
{
    NavTab *t = fp_get_active_tab(self);
    if (!t) return 0;
    DirModel *m = (DirModel *)(uintptr_t)self->model;
    int32_t was = t->hist_pos;
    const char *p = step_fn(t);
    while (p && DirModel_chdir(m, p) < 0) p = step_fn(t);              /* a folder that is gone is passed over */
    if (!p) {
        t->hist_pos = was;
        return 0;
    }
    if (m->du_mode) dir_du_populate(m);
    self->cursor = 0;
    self->scroll = 0;
    FilePane_ensure_visible(self);
    return 1;
}

int FilePane_hist_back(FilePane *self) { return fp_hist_step(self, nav_hist_back); }
int FilePane_hist_fwd(FilePane *self)  { return fp_hist_step(self, nav_hist_fwd); }

int FilePane_tab_new(FilePane *self)
{
    if ((int32_t)self->tab_count >= NAV_TAB_MAX || !self->tabs) return 0;
    fp_save_tab(self);
    int idx = (int32_t)self->tab_count;
    NavTab *t = &((NavTab *)(uintptr_t)self->tabs)[idx];
    mem_zero(t, sizeof *t);
    DirModel *m = (DirModel *)(uintptr_t)self->model;
    (void)str_copy(t->path, m->path, PATH_MAX);
    nav_hist_push(t, m->path);
    self->active_tab = (uint32_t)idx;
    self->tab_count++;
    return 1;
}

int FilePane_tab_switch(FilePane *self, int idx)
{
    if (idx < 0 || idx >= (int32_t)self->tab_count) return 0;
    if (idx == (int32_t)self->active_tab) return 1;
    fp_save_tab(self);
    self->active_tab = (uint32_t)idx;
    fp_show_tab(self);
    return 1;
}

int FilePane_tab_close(FilePane *self, int idx)
{
    if ((int32_t)self->tab_count <= 1) return 0;
    if (idx < 0) idx = (int32_t)self->active_tab;
    if (idx >= (int32_t)self->tab_count) return 0;
    NavTab *tabs = (NavTab *)(uintptr_t)self->tabs;
    if (!tabs) return 0;

    for (int i = 0; i < tabs[idx].hist_len; i++) {
        if (tabs[idx].hist[i]) mem_free(tabs[idx].hist[i]);
    }
    int last = (int32_t)self->tab_count - 1;
    for (int k = idx; k < last; k++) {
        mem_copy(&tabs[k], &tabs[k + 1], sizeof(NavTab));
    }
    self->tab_count--;

    int act = (int32_t)self->active_tab;
    if (act > idx) {
        self->active_tab--;
    } else if (act == idx) {
        if (act >= (int32_t)self->tab_count) self->active_tab = self->tab_count - 1;
        fp_show_tab(self);
    }
    return 1;
}
