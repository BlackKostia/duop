/* src/app/app_remote_edit.c - F4 on a file of a server: fetched, given to the editor, and what changed goes back (freestanding C23).
 *
 * Two copies lie in Duop's private folder: the file as it came, to see what changed here and there, and the one for the editor, in a folder of its own
 * under its own name (editors look at the end of it). The second one is removed only when the server has it: work is never thrown away. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_edit.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

static char g_address[PATH_MAX];           /* what is fetched for the editor */
static struct { char edited[PATH_MAX], address[PATH_MAX], original[PATH_MAX]; } g_open;      /* what the editor has */

/* the edited file and the folder that was made for it */
static void remove_edited(const char *path)
{
    char dir[PATH_MAX];
    path_dirname(path, dir, PATH_MAX);
    (void)os_unlinkat(AT_FDCWD, path, 0);
    (void)os_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR);                    /* best effort: an editor may have left something in it */
}

/* the edited copy stays: where, first, as the line may be cut, and why; for a minute, somebody has to write it down */
static void kept(App *app, const char *path, const char *why)
{
    char msg[512 + 256];
    (void)str_copy(msg, i18n_get()->s[LS_edit_kept], sizeof msg);
    (void)str_cat(msg, path, sizeof msg);
    (void)str_cat(msg, "  -  ", sizeof msg);
    (void)str_cat(msg, why, sizeof msg);
    StatusBar_set_message((StatusBar *)(uintptr_t)app->status_bar, msg, MSG_ERR, 60000);
    app->need_redraw = 1;
}

void App_remote_edit_kept(App *app, const TaskJob *job, const char *why)
{
    if (job->names[0]) (void)os_unlinkat(AT_FDCWD, job->names, 0);
    kept(app, (const char *)job->dst, why);
}

bool App_remote_edit_done(App *app, const TaskJob *job, int64_t result, uint32_t why, const char *text)
{
    if (result) {
        if (why == SFTP_OTHER) return true;
        App_remote_edit_kept(app, job, why ? text : fs_errno_message((int)result));
        return false;
    }
    if (job->names[0]) (void)os_unlinkat(AT_FDCWD, job->names, 0);
    remove_edited((const char *)job->dst);
    App_set_status(app, why ? text : i18n_get()->s[LS_edit_saved], why ? MSG_WARN : MSG_OK);
    return false;
}

static intptr_t copy_bytes(int from, int to)
{
    enum { ROOM = 65536 };
    char *buf = mem_alloc(ROOM);
    intptr_t n = buf ? 1 : -ENOMEM, r = 0;
    while (n > 0 && r >= 0 && (n = sys_read_retry(from, buf, ROOM)) > 0) r = sys_write_all(to, buf, (size_t)n);
    mem_free(buf);
    return n < 0 ? n : r < 0 ? r : 0;
}

/* a copy of `original` as <private folder>/edit_<number>/<name of the address>: 0 or -errno */
static intptr_t for_editor(const char *original, const char *address, char *out)
{
    static uint32_t seq;
    char num[24];
    const char *name = path_basename(address);
    if (tmp_ensure_dir(out, PATH_MAX) < 0) return -EIO;
    num[u64_to_dec(++seq, num)] = 0;
    (void)str_cat(out, "/edit_", PATH_MAX);
    (void)str_cat(out, num, PATH_MAX);
    intptr_t r = os_mkdirat(AT_FDCWD, out, 0700);
    if (r < 0) return r;
    size_t dir = str_len(out);
    if (dir + str_len(name) + 2 > PATH_MAX) return -ENAMETOOLONG;
    (void)str_cat(out, "/", PATH_MAX);
    (void)str_cat(out, name, PATH_MAX);
    intptr_t from = os_openat(AT_FDCWD, original, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (from < 0) return from;
    intptr_t to = os_openat(AT_FDCWD, out, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    r = to < 0 ? to : copy_bytes((int)from, (int)to);
    (void)os_close((int)from);
    if (to >= 0) {
        intptr_t e = os_close((int)to);
        if (r >= 0) r = e;
    }
    if (r < 0) remove_edited(out);
    return r;
}

/* the editor has ended, rc 0 when all went well */
static void finish(App *app, int rc)
{
    const LangStrings *ls = i18n_get();
    const char *original = g_open.original, *edited = g_open.edited;
    ((ScreenBuffer *)(uintptr_t)app->screen)->force_full = 1;
    app->need_redraw = 1;
    bool same = fs_verify_same(AT_FDCWD, original, AT_FDCWD, edited) == 0;
    bool full = fs_task_is_active() && task_queue_count() >= TASK_QUEUE_MAX;
    if (!same && !rc && !full) {
        App_remote_single(app, SFTP_OP_SAVE, g_open.address, edited, original, path_basename(g_open.address));
        return;
    }
    (void)os_unlinkat(AT_FDCWD, original, 0);
    if (same) {
        remove_edited(edited);
        App_set_status(app, ls->s[rc ? LS_edit_failed : LS_edit_same], rc ? MSG_ERR : MSG_INFO);
        return;
    }
    kept(app, edited, ls->s[rc ? LS_edit_failed : LS_err_busy]);                     /* `:cq` and the like: do not save */
}

static void closed(App *app) { finish(app, 0); }

static void fetched(App *app, const char *original, int err)
{
    if (err) return;                                                   /* said */
    (void)str_copy(g_open.address, g_address, PATH_MAX);
    (void)str_copy(g_open.original, original, PATH_MAX);
    intptr_t r = for_editor(original, g_open.address, g_open.edited);
    if (r < 0) {
        (void)os_unlinkat(AT_FDCWD, original, 0);
        task_status_errno(app, r);
        return;
    }
    if (!App_edit_internal(app)) {
        finish(app, sys_exec_sh_arg(EDITOR_SCRIPT, g_open.edited, (char **)(uintptr_t)app->envp));
    } else if (!App_edit_open(app, g_open.edited, g_open.address, closed)) {
        (void)os_unlinkat(AT_FDCWD, original, 0);
        remove_edited(g_open.edited);
    }
}

bool App_remote_edit(App *app, const char *address)
{
    const DirModel *m = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->active_pane)->model;
    if (m->virtual_mode != 3) return false;
    if (!str_starts_with(address, "sftp://") && !(vfs_caps((char **)(uintptr_t)app->envp, address) & VFS_CAN_WRITE)) {
        App_set_status(app, i18n_get()->s[LS_remote_ro], MSG_WARN);
        return true;
    }
    (void)str_copy(g_address, address, PATH_MAX);
    App_vfs_read(app, address, fetched);
    return true;
}
