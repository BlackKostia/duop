/* src/app/app_attr.c - App commands for File Info, Chmod/Chown, Symlink/Hardlink, Trash & Undo
 * (freestanding C23; replaces src/app/app_attr.s, kept as tests/harness/app_attr_reference.s). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_root.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct TrashBuf {
    char src[PATH_MAX];
    char trash[PATH_MAX];
    char info[PATH_MAX];
} TrashBuf;

static int aa_get_selected_path(App *app, char *out_path, int allow_dotdot)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    FileEntry *fe = FilePane_get_selected_entry(pane);
    if (!fe) return 0;
    if (!allow_dotdot && (fe->flags & FE_IS_PARENT)) return 0;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (entry_full_path(out_path, m, fe) < 0) return 0;
    return 1;
}

static void aa_err_status(App *app, int neg_errno)
{
    App_set_status(app, fs_errno_message(neg_errno), MSG_ERR);
}

static void aa_open_sel_dlg(App *app, void *(*ctor)(App *, const char *))
{
    char full[PATH_MAX];
    if (!aa_get_selected_path(app, full, 0)) return;
    void *dlg = ctor(app, full);
    if (!dlg) return;
    app->active_dialog = (uint64_t)(uintptr_t)dlg;
    app->need_redraw = 1;
}

static void *aa_info_ctor(App *app, const char *p) { return InfoDialog_new(app, p); }
static void *aa_chmod_ctor(App *app, const char *p) { return ChmodDialog_new(app, p); }

void App_cmd_info(App *app) { aa_open_sel_dlg(app, aa_info_ctor); }
void App_cmd_chmod(App *app) { if (!App_remote_chmod(app)) aa_open_sel_dlg(app, aa_chmod_ctor); }

void App_cmd_link(App *app, int is_hard)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    FileEntry *fe = FilePane_get_selected_entry(pane);
    if (!fe || (fe->flags & FE_IS_PARENT) || App_remote_refuse(app, true)) return;

    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (m->virtual_mode == 2) {
        App_set_status(app, i18n_get()->s[LS_link_arc], MSG_WARN);
        return;
    }
    const char *name = DirModel_entry_name(m, fe);
    FilePane *inact = get_inactive_pane(app);
    DirModel *im = (DirModel *)(uintptr_t)inact->model;

    char dst[PATH_MAX];
    if (path_join(dst, im->path, path_basename(name), PATH_MAX) < 0) return;

    const LangStrings *lang = i18n_get();
    const char *title = is_hard ? lang->s[LS_dlg_title_hardlink] : lang->s[LS_dlg_title_symlink];
    uint32_t tag = is_hard ? OP_HARDLINK : OP_SYMLINK;
    InputDialog *dlg = InputDialog_new(app, title, lang->s[LS_prm_link_target], dst, tag);
    if (!dlg) return;
    app->active_dialog = (uint64_t)(uintptr_t)dlg;
    app->need_redraw = 1;
}

void App_cmd_trash(App *app)
{
    if (((DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->active_pane)->model)->virtual_mode == 2) {
        App_cmd_delete(app);                                           /* no trash in an archive: it asks */
        return;
    }
    if (App_remote_trash(app) || App_trash_marked(app)) return;
    TrashBuf *tb = mem_alloc(sizeof *tb);
    if (!tb) {
        aa_err_status(app, -ENOMEM);
        return;
    }
    if (!aa_get_selected_path(app, tb->src, 0)) {
        mem_free(tb);
        return;
    }
    int rc = trash_begin(tb->src, (const char *const *)(uintptr_t)app->envp, tb->trash, tb->info);
    if (rc == -EXDEV) {                                                /* the trash is on another filesystem: the worker copies (app_trash.c) */
        App_trash_launch(app, tb->src, tb->trash, tb->info);
        mem_free(tb);
        return;
    }
    if (rc < 0) {
        aa_err_status(app, rc);
        mem_free(tb);
        return;
    }
    drop_stack_leaving(tb->src);
    undo_push(UNDO_TRASH, tb->src, tb->trash, tb->info);
    mem_free(tb);
    App_reload_panes(app, nullptr);
    App_sync_preview(app);
    App_set_status(app, i18n_get()->s[LS_msg_trashed], MSG_OK);
}

void App_cmd_undo(App *app)
{
    int rc = undo_pop_and_apply();
    if (rc == UNDO_GROUP) {                                            /* a whole job: the worker does it (app_undo.c) */
        App_undo_group(app);
        return;
    }
    if (rc == UNDO_REPLACED) {
        App_set_status(app, i18n_get()->s[LS_undo_replaced], MSG_WARN);
        return;
    }
    if (rc < 0) {
        aa_err_status(app, rc);
        return;
    }
    if (rc == 0) {
        App_set_status(app, i18n_get()->s[LS_msg_undo_empty], MSG_INFO);
        return;
    }
    App_reload_panes(app, nullptr);
    App_sync_preview(app);
    App_set_status(app, i18n_get()->s[LS_msg_undone], MSG_OK);
}

static const char *aa_parse_u32(const char *s, int end_ch, uint32_t *out)
{
    uint64_t v = 0;
    int digits = 0;
    for (;;) {
        uint8_t c = (uint8_t)*s;
        if ((int)c == end_ch) break;
        if (c < '0' || c > '9') return nullptr;
        v = v * 10u + (uint64_t)(c - '0');
        if (v > 0xFFFFFFFFull) return nullptr;
        digits++;
        s++;
    }
    if (digits == 0) return nullptr;
    *out = (uint32_t)v;
    return s;
}

static int aa_parse_uid_gid(const char *s, uint32_t *uid, uint32_t *gid)
{
    const char *sep = aa_parse_u32(s, ':', uid);
    if (!sep) return -1;
    if (!aa_parse_u32(sep + 1, '\0', gid)) return -1;
    return 0;
}

void App_apply_chmod(App *app, ChmodDialog *dlg)
{
    const char *target = (const char *)dlg->target_path;
    FileStat st;
    intptr_t sr = os_statat(AT_FDCWD, target, &st, 0);
    if (sr < 0) {
        aa_err_status(app, (int)sr);
        return;
    }
    int is_lnk = ((st.mode & S_IFMT) == S_IFLNK);
    uint32_t uid = 0, gid = 0;
    if (aa_parse_uid_gid((const char *)dlg->owner_buf, &uid, &gid) < 0) {
        aa_err_status(app, -EINVAL);
        return;
    }
    bool owner = uid != dlg->uid || gid != dlg->gid;
    intptr_t rc = is_lnk ? 0 : os_fchmodat(AT_FDCWD, target, dlg->mode);
    if (rc >= 0 && owner) rc = os_fchownat(AT_FDCWD, target, uid, gid, AT_SYMLINK_NOFOLLOW);
    if (rc >= 0 && owner && !is_lnk && (dlg->mode & 06000)) rc = os_fchmodat(AT_FDCWD, target, dlg->mode);     /* a new owner takes setuid and setgid away */
    if (rc >= 0 && !is_lnk && (dlg->mode & 02000) && os_statat(AT_FDCWD, target, &st, 0) >= 0 && !(st.mode & 02000)) rc = -EACCES;   /* dropped without a word: not a group of the user */
    if (rc < 0) {
        const SftpRights want = {.mode = dlg->mode, .uid = uid, .gid = gid, .own = owner};
        rc = App_root_step(app, TASK_OP_SFTP + SFTP_OP_CHMOD, rc, target, &want, "");
        if (rc < 0) aa_err_status(app, (int)rc);
        return;
    }
    if (owner) {
        App_reload_panes(app, nullptr);
        return;
    }
    if (is_lnk) { aa_err_status(app, -EOPNOTSUPP); return; }
    App_reload_panes(app, nullptr);
}

void App_apply_link(App *app, InputDialog *dlg, int is_hard)
{
    char src[PATH_MAX];
    if (!aa_get_selected_path(app, src, 0)) return;
    const char *dst = (const char *)dlg->buf;
    const DirModel *m = (const DirModel *)(uintptr_t)((const FilePane *)(uintptr_t)app->active_pane)->model;
    static char full[PATH_MAX];
    intptr_t rc;
    if (dst[0] != '/') {                                               /* a name is one in the folder of the pane */
        if (path_join(full, m->path, dst, sizeof full) < 0) {
            aa_err_status(app, -ENAMETOOLONG);
            return;
        }
        dst = full;
    }
    rc = is_hard ? os_linkat(AT_FDCWD, src, AT_FDCWD, dst, 0) : os_symlinkat(src, AT_FDCWD, dst);
    if (rc < 0) rc = App_root_step(app, is_hard ? ROOT_OP_HARDLINK : ROOT_OP_SYMLINK, rc, src, dst, path_basename(dst));
    if (rc < 0) {
        aa_err_status(app, (int)rc);
        return;
    }
    App_reload_panes(app, nullptr);
}
