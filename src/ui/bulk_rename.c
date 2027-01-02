/* src/ui/bulk_rename.c - Bulk Rename Dialog (templates {n}/{name}/{ext}, find/replace, live preview)
 * (freestanding C23; replaces src/ui/bulk_rename{,_ui}.s, kept as
 * tests/harness/bulk_rename{,_ui}_reference.s). */
#include "duop_app.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_line.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_undo.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

static void BulkRenameDialog_dtor(Object *self);
static void BulkRenameDialog_layout(Widget *self, int x, int y, int w, int h);
static void BulkRenameDialog_render(Widget *self, void *screen, void *theme);
static int BulkRenameDialog_on_key(Widget *self, void *event);

DIALOG_VTBL(BulkRenameDialog_vtbl, "BulkRenameDialog", Dialog_vtbl, sizeof(BulkRenameDialog),
            .base.base.dtor = BulkRenameDialog_dtor,
            .base.layout = BulkRenameDialog_layout,
            .base.render = BulkRenameDialog_render,
            .base.on_key = BulkRenameDialog_on_key);

static void BulkRenameDialog_dtor(Object *self)
{
    BulkRenameDialog *d = (BulkRenameDialog *)self;
    if (d->names) mem_free((void *)(uintptr_t)d->names);
    Dialog_dtor(&d->base.base);
}

#define FOLDER 0x80000000u

/* d->names: count names of 256 bytes, then where the folder of each begins, then the folders. Only the list of a search has more than one folder */
static const char *br_dir(const BulkRenameDialog *d, int i)
{
    const char *names = (const char *)(uintptr_t)d->names, *at = names + (size_t)d->count * 256;
    uint32_t off;
    mem_copy(&off, at + (size_t)i * 4, 4);
    return at + (size_t)d->count * 4 + (off & ~FOLDER);
}

/* entry i is a folder and something in it waits for its own new name: that comes first, its path would be another one */
static bool br_waits(const BulkRenameDialog *d, int i)
{
    const char *names = (const char *)(uintptr_t)d->names, *own = br_dir(d, i), *name = names + (size_t)i * 256;
    uint32_t off;
    mem_copy(&off, names + (size_t)d->count * 256 + (size_t)i * 4, 4);
    size_t n = str_len(own), len = str_len(name);
    for (int k = 0; off & FOLDER && k < (int)d->count; k++) {
        const char *in = br_dir(d, k);
        if (names[(size_t)k * 256] && in != own && str_starts_with(in, own) && in[n] == '/' && str_starts_with(in + n + 1, name) &&
            (in[n + 1 + len] == '/' || !in[n + 1 + len])) return true;
    }
    return false;
}

/* the entries that are meant: the marked ones, else the one under the cursor; the next one from row *i on, NULL at the end */
static const FileEntry *br_next(const DirModel *m, const FilePane *pane, bool marked, uint64_t *i)
{
    while (*i < m->count) {
        uint64_t row = (*i)++;
        const FileEntry *e = &m->entries[m->order[row]];
        if (!(e->flags & FE_IS_PARENT) && (marked ? (e->flags & FE_SELECTED) != 0 : row == pane->cursor)) return e;
    }
    return nullptr;
}

static int br_collect_names(BulkRenameDialog *d, FilePane *pane)
{
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    bool marked = DirModel_count_selected(m, nullptr) > 0;
    size_t here = str_len(m->path) + 1, room = here, n = 0;
    uint64_t i = 0;
    for (const FileEntry *e; (e = br_next(m, pane, marked, &i)); n++) room += m->virtual_mode == DM_SEARCH ? here + e->name_len + 1u : 0u;
    char *buf = n ? mem_alloc(n * 260 + room) : nullptr;
    if (!buf) return 0;
    d->names = (uintptr_t)buf;
    d->count = (uint32_t)n;
    char *dirs = buf + n * 260;
    uint32_t used = (uint32_t)str_copy(dirs, m->path, room) + 1;
    i = 0;
    for (size_t k = 0; k < n; k++) {
        const FileEntry *e = br_next(m, pane, marked, &i);
        const char *name = DirModel_entry_name(m, e), *base = path_basename(name);
        uint32_t off = (base == name ? 0 : used) | (e->flags & FE_IS_DIR ? FOLDER : 0);
        mem_copy(buf + n * 256 + k * 4, &off, 4);
        if (base != name) {
            used += (uint32_t)str_copy(dirs + used, m->path, room - used);
            dirs[used++] = '/';
            used += (uint32_t)str_copy(dirs + used, name, (size_t)(base - name)) + 1;      /* without the last '/' */
        }
        (void)str_copy(buf + k * 256, base, 256);
    }
    return (int)n;
}

BulkRenameDialog *BulkRenameDialog_new(App *app, FilePane *pane)
{
    BulkRenameDialog *d = DUOP_NEW(BulkRenameDialog, BulkRenameDialog_vtbl);
    if (!d) return nullptr;

    d->pane = (uintptr_t)pane;
    if (br_collect_names(d, pane) == 0) {
        mem_free(d);
        return nullptr;
    }

    Dialog_init(&d->base, app, i18n_get()->s[LS_br_title], 0);
    BulkRenameDialog_layout(&d->base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    return d;
}

static void BulkRenameDialog_layout(Widget *self, int x, int y, int w, int h)
{
    (void)x;
    (void)y;
    int dw = w - 4;
    if (dw > 68) dw = 68;
    if (dw < 36) dw = 36;

    int dh = h - 4;
    if (dh > 20) dh = 20;
    if (dh < 12) dh = 12;

    Widget_layout(self, (w - dw) >> 1, (h - dh) >> 1, dw, dh);
    const LangStrings *ls = i18n_get();
    dlg_layout_right_buttons((Dialog *)self, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
}

static int br_match_tok(const char *s, const char *tok)
{
    int i = 0;
    while (tok[i]) {
        if (s[i] != tok[i]) return 0;
        i++;
    }
    return i;
}

/* false: no room for all of it, a name that is cut would lose its extension */
static bool br_append(char *out, int *pos, int max, const char *s)
{
    while (*s && *pos < max) out[(*pos)++] = *s++;
    return !*s;
}

static bool br_expand_tmpl(const BulkRenameDialog *d, int idx, const char *old, char *out, int cap)
{
    int max = cap - 1;
    int pos = 0;
    bool fits = true;
    int dot = (int)str_len(old) - 1;
    while (dot >= 0 && old[dot] != '.') dot--;
    if (!dot) dot = -1;                                                /* .bashrc is a name without an extension */

    const char *p = (const char *)d->tmpl;
    while (*p) {
        if (*p == '{') {
            int n;
            if ((n = br_match_tok(p, "{n}")) > 0) {
                char num[24];
                (void)u64_to_dec((uint64_t)(idx + 1), num);
                fits &= br_append(out, &pos, max, num);
                p += n;
                continue;
            }
            if ((n = br_match_tok(p, "{name}")) > 0) {
                int i = 0;
                for (; (dot < 0 || i < dot) && old[i] && pos < max; i++) out[pos++] = old[i];
                fits &= i == dot || !old[i];
                p += n;
                continue;
            }
            if ((n = br_match_tok(p, "{ext}")) > 0) {
                if (dot >= 0) fits &= br_append(out, &pos, max, old + dot + 1);
                else if (pos && p > (const char *)d->tmpl && p[-1] == '.') pos--;      /* no extension, no dot */
                p += n;
                continue;
            }
        }
        if (pos < max) out[pos++] = *p;
        else fits = false;
        p++;
    }
    out[pos] = '\0';
    return fits;
}

/* false: the new name is longer than a name can be, out holds its beginning */
static bool br_compute_name(const BulkRenameDialog *d, int idx, const char *old, char *out, int cap)
{
    bool fits = true;
    if ((int)d->tlen > 0)
        fits = br_expand_tmpl(d, idx, old, out, cap);
    else
        (void)str_copy(out, old, (size_t)cap);

    if (d->flen > 0) {
        char tmp[256];
        int len = 0;
        const char *p = out;
        while (*p) {
            int n = br_match_tok(p, (const char *)d->find);
            if (n > 0) {
                p += n;
                fits &= br_append(tmp, &len, 255, (const char *)d->repl);
            } else {
                if (len >= 255) { fits = false; break; }
                tmp[len++] = *p++;
            }
        }
        tmp[len] = '\0';
        (void)str_copy(out, tmp, (size_t)cap);
    }
    return fits;
}

static void br_draw_field(const BulkRenameDialog *d, ScreenBuffer *scr, const Theme *th, int field_idx)
{
    const LangStrings *ls = i18n_get();
    const char *lbl = field_idx == 0 ? ls->s[LS_br_tmpl]
                    : field_idx == 1 ? ls->s[LS_br_find]
                                     : ls->s[LS_br_repl];
    const char *val = (const char *)(field_idx == 0 ? d->tmpl
                                   : field_idx == 1 ? d->find
                                                    : d->repl);
    int ry = d->base.base.y + 2 + field_idx;
    int fw = d->base.base.w - 16;

    ScreenBuffer_set_pen(scr, th->text, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 2, ry, lbl, 11);

    if ((int)d->focus == field_idx)
        ScreenBuffer_set_pen(scr, th->text, th->surface_alt, ATTR_BOLD);
    else
        ScreenBuffer_set_pen(scr, th->text, th->surface, ATTR_NONE);

    ScreenBuffer_draw_hline(scr, d->base.base.x + 14, ry, fw, ' ');
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 14, ry, line_end(val, fw), fw);
}

static void BulkRenameDialog_render(Widget *self, void *screen, void *theme)
{
    BulkRenameDialog *d = (BulkRenameDialog *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();

    Dialog_draw_frame(&d->base, scr, th, ls->s[LS_dlg_btn_ok], ls->s[LS_dlg_btn_cancel]);
    br_draw_field(d, scr, th, 0);
    br_draw_field(d, scr, th, 1);
    br_draw_field(d, scr, th, 2);

    int max_rows = d->base.base.h - 9;
    const char *names = (const char *)(uintptr_t)d->names;
    char new_name[256], line[256];
    for (int i = 0; i < max_rows && i < (int)d->count; i++) {
        const char *old = names + (size_t)i * 256;
        bool fits = br_compute_name(d, i, old, new_name, sizeof new_name);
        ScreenBuffer_set_pen(scr, fits ? th->muted : th->err_fg, th->dialog_bg, ATTR_NONE);
        (void)str_copy(line, old, sizeof line);
        (void)str_cat(line, " -> ", sizeof line);
        (void)str_cat(line, new_name, sizeof line);
        (void)ScreenBuffer_draw_text(scr, d->base.base.x + 2, d->base.base.y + 6 + i,
                                     line, d->base.base.w - 4);
    }
}

/* one entry has its new name: for Ctrl+Z, the lists and the stack */
static intptr_t br_rename(App *app, const char *dir, const char *old, const char *new_name)
{
    static char from[PATH_MAX], to[PATH_MAX];
    if (path_join(from, dir, old, PATH_MAX) < 0 || path_join(to, dir, new_name, PATH_MAX) < 0) return -ENAMETOOLONG;
    intptr_t r = os_renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE);
    if (r < 0) return r;
    undo_log_renamed(from, to);
    panes_renamed(app, from, to);
    return 0;
}

static void br_apply(BulkRenameDialog *d)
{
    FilePane *pane = (FilePane *)(uintptr_t)d->pane;
    App *app = (App *)(uintptr_t)d->base.app;
    uint32_t left = 0;                                                 /* entries that keep their old name */
    char *names = (char *)(uintptr_t)d->names;
    char new_name[256];
    UndoGroup g = {.fd = (int)undo_log_open(), .op = TASK_OP_SFTP + SFTP_OP_RENAME};
    undo_log_use(g.fd, false);
    bool more = true;
    for (bool back = false; more; back = !back) {                      /* a name can be free once another one has gone: 1 -> 2, 2 -> 3 */
        more = false;
        left = 0;
        for (int k = 0; k < (int)d->count; k++) {
            int i = back ? (int)d->count - 1 - k : k;
            char *old = names + (size_t)i * 256;
            if (!old[0]) continue;                                     /* done */
            bool fits = br_compute_name(d, i, old, new_name, sizeof new_name);
            if (fits && str_cmp(new_name, old) == 0) {
                old[0] = '\0';
                continue;
            }
            if (!fits || new_name[0] == '\0' || br_waits(d, i) || br_rename(app, br_dir(d, i), old, new_name) < 0) {
                left++;
                continue;
            }
            if (!g.count++) (void)str_copy(g.name, old, sizeof g.name);
            old[0] = '\0';
            more = true;
        }
        more = more && left;
    }
    undo_log_use(-1, false);
    if (g.fd >= 0 && g.count) undo_push_group(&g);
    else if (g.fd >= 0) (void)os_close(g.fd);
    FilePane_reload_keep_cursor(pane, nullptr);
    Dialog_on_confirm(&d->base);                                       /* d is gone */
    if (!left) return;
    char msg[256];
    size_t n = str_copy(msg, i18n_get()->s[LS_br_left], sizeof msg - 24);
    msg[n + u64_to_dec(left, msg + n)] = '\0';
    App_set_status(app, msg, MSG_WARN);
}

static int BulkRenameDialog_on_key(Widget *self, void *event)
{
    BulkRenameDialog *d = (BulkRenameDialog *)self;
    App *app = (App *)(uintptr_t)d->base.app;
    uint32_t key = ((const Event *)event)->key;

    if (key == KEY_ESC) { Dialog_on_cancel(&d->base); return 1; }
    if (key == KEY_TAB || key == KEY_BTAB) {
        d->focus = (d->focus + (key == KEY_TAB ? 1 : 4)) % 5;
        app->need_redraw = 1;
        return 1;
    }
    if (key == KEY_ENTER) {
        if (d->focus == 4) { Dialog_on_cancel(&d->base); return 1; }
        br_apply(d);
        return 1;
    }
    if (d->focus >= 3) return 0;

    uint8_t *buf = d->focus == 0 ? d->tmpl : (d->focus == 1 ? d->find : d->repl);
    uint32_t *len_p = d->focus == 0 ? &d->tlen : (d->focus == 1 ? &d->flen : &d->rlen);
    if (key != KEY_BACKSPACE && !line_is_text(key, ((const Event *)event)->mods)) return 0;
    (void)line_key(buf, len_p, 126, key);
    app->need_redraw = 1;
    return 1;
}
