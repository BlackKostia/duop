/* src/ui/viewer_follow.c - the F3 viewer keeps up with a file that is being written, as `tail -F` does (freestanding C23).
 *
 * An inotify descriptor of its own wakes the event loop: the file (written, cut, renamed, removed) and the folders where a file of that name
 * can appear are watched, nothing is polled. Every change opens the path again and maps the file afresh, so appending, truncation and a file
 * put in place of the old one are one case; the old mapping stays on the screen until there is a new file. The view is refreshed at most
 * every FOLLOW_GAP_MS: in between the descriptor leaves the wait, so a busy writer does not keep the program busy.
 * One viewer is open at a time, hence one state. */
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "duop_viewer.h"
#include "i18n_slots.h"

#define FOLLOW_AUX 4                                                   /* input_set_aux_fd slot */
#define FOLLOW_GAP_MS 100
#define FILE_MASK (PAL_IN_MODIFY | PAL_IN_ATTRIB | PAL_IN_MOVE_SELF | PAL_IN_DELETE_SELF)   /* ATTRIB: the last name is gone while we map it */
#define DIR_MASK (PAL_IN_CREATE | PAL_IN_MOVED_TO)
#define NOT_A_FILE 1                                                   /* Follow.err: no errno says it */

static struct {
    ViewerDialog *v;                                                   /* whom it is about: following, or told err */
    int fd, wd;                                                        /* while on: the watch descriptor, and the watch of the file (-1 none) */
    int err;
    bool on, paused, dirty, gone;
    uint64_t dev, ino, lines;                                          /* the file that is shown, and its '\n' count */
    int64_t last;                                                      /* time of the last refresh */
    uint8_t tail[64];                                                  /* its last bytes: still there means it only grew */
    uint32_t tail_len;
    char ev[4096];
} g;

/* the changes since the last call: true when there were any */
static bool drain(void)
{
    bool any = false;
    while (os_watch_read(g.fd, g.ev, sizeof g.ev) > 0) any = true;
    return any;
}

/* watches the folder of the path and, for a symlink, the folder of the file it leads to */
static int watch_dirs(const char *path, int file_fd)
{
    char *b = mem_alloc(2 * PATH_MAX);
    if (!b) return -ENOMEM;
    path_dirname(path, b, PATH_MAX);
    int r = os_watch_add(g.fd, b, DIR_MASK);
    if (r >= 0 && file_fd >= 0) {
        size_t at = str_copy(b, "/proc/self/fd/", PATH_MAX);
        (void)u64_to_dec((uint64_t)file_fd, b + at);
        intptr_t n = os_readlinkat(AT_FDCWD, b, b + PATH_MAX, PATH_MAX - 1);
        if (n > 0 && b[PATH_MAX] == '/') {
            b[PATH_MAX + n] = 0;
            path_dirname(b + PATH_MAX, b, PATH_MAX);
            (void)os_watch_add(g.fd, b, DIR_MASK);                     /* a help only: the folder of the path is watched already */
        }
    }
    mem_free(b);
    return r < 0 ? r : 0;
}

/* the shown file still starts the new mapping p[0 .. len): it only grew */
static bool grew(const ViewerDialog *v, const uint8_t *p, uint64_t len)
{
    uint64_t old = v->data_len;
    if (len < old || g.tail_len > old) return false;
    for (uint32_t i = 0; i < g.tail_len; i++)
        if (p[old - g.tail_len + i] != g.tail[i]) return false;
    return true;
}

/* the viewer shows p[0 .. len) from now on */
static void take(ViewerDialog *v, uint8_t *p, uint64_t len, bool same)
{
    bool more = same && grew(v, p, len);
    uint64_t from = more ? v->data_len : 0;
    g.lines = (more ? g.lines : 0) + (len > from ? os_mem_count_byte(p + from, len - from, '\n') : 0);
    if (v->map_len) os_munmap((void *)(uintptr_t)v->data, v->map_len);
    else mem_free((void *)(uintptr_t)v->data);                         /* what an empty file was opened with */
    v->data = (uint64_t)(uintptr_t)p;
    v->data_len = v->map_len = len;
    v->total_lines = g.lines + (len && p[len - 1] != '\n');
    if (!more) v->top_off = v->top_line = 0;
    viewer_filter_data(v, more);
    g.tail_len = len < sizeof g.tail ? (uint32_t)len : (uint32_t)sizeof g.tail;
    if (g.tail_len) mem_copy(g.tail, p + len - g.tail_len, g.tail_len);
}

/* the file at the path, mapped: 0, NOT_A_FILE or -errno; a paused view keeps the file it shows when another one took the name */
static int load(ViewerDialog *v, int fd)
{
    FileStat st;
    int r = os_fstat(fd, &st);
    if (r < 0) return r;
    if ((st.mode & S_IFMT) != S_IFREG) return NOT_A_FILE;
    bool same = st.dev == g.dev && st.ino == g.ino;
    if (g.paused && !same) return 0;
    uint8_t *p = st.size > 0 ? os_mmap_file_ro(fd, (size_t)st.size) : nullptr;
    if (st.size > 0 && !p) return -ENOMEM;
    if (!same) {
        const char *path = (const char *)v->path;
        if (g.wd >= 0) (void)os_watch_rm(g.fd, g.wd);
        g.wd = os_watch_add(g.fd, path, FILE_MASK);
        (void)watch_dirs(path, fd);
        g.dirty = true;                                                /* written between the open and the watch: look once more */
        g.dev = st.dev;
        g.ino = st.ino;
    }
    take(v, p, (uint64_t)st.size, same);
    if (!g.paused) viewer_end(v);
    return 0;
}

static int refresh(ViewerDialog *v)
{
    g.last = sys_clock_ms();
    g.dirty = false;
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
    intptr_t fd = os_openat(AT_FDCWD, (const char *)v->path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    int r = fd < 0 ? (int)fd : load(v, (int)fd);
    if (fd >= 0) (void)os_close((int)fd);
    g.gone = r != 0;
    return r;
}

void viewer_follow_stop(const ViewerDialog *v)
{
    if (g.v != v) return;
    if (g.on) {
        input_set_aux_fd(FOLLOW_AUX, -1);
        (void)os_close(g.fd);
    }
    g.on = false;
    g.err = 0;
    g.v = nullptr;
}

/* 0, NOT_A_FILE or -errno (then nothing is left behind) */
static int start(ViewerDialog *v)
{
    if (v->data_len && !v->map_len) return NOT_A_FILE;                     /* the text was read, not mapped: /proc, a pipe */
    int fd = os_watch_init();
    if (fd < 0) return fd;
    g.v = v;
    g.fd = fd;
    g.wd = -1;
    g.on = true;
    g.paused = false;
    g.dev = g.ino = 0;
    int r = watch_dirs((const char *)v->path, -1);
    if (!r) r = refresh(v);
    if (r) viewer_follow_stop(v);
    else input_set_aux_fd(FOLLOW_AUX, fd);
    return r;
}

void viewer_follow_toggle(ViewerDialog *v)
{
    if (g.on && g.v == v) {
        viewer_follow_stop(v);
    } else {
        int r = start(v);
        if (r) {
            g.v = v;
            g.err = r;
        }
    }
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
}

void viewer_follow_pause(const ViewerDialog *v) { if (g.v == v) g.paused = true; }

bool viewer_follow_live(const ViewerDialog *v) { return g.v == v && g.on && !g.paused; }

void viewer_follow_resume(const ViewerDialog *v)
{
    if (g.v != v || !g.on || !g.paused) return;
    g.paused = false;
    g.dirty = true;                                                    /* another file may have taken the name meanwhile */
}

void viewer_follow_tick(void)
{
    if (!g.on) return;
    if (!g.dirty && !drain()) return;
    bool due = sys_clock_ms() - g.last >= FOLLOW_GAP_MS;
    g.dirty = true;
    input_set_aux_fd(FOLLOW_AUX, due ? g.fd : -1);
    if (!due) return;
    (void)drain();                                                     /* all of it is seen by this refresh */
    (void)refresh(g.v);
}

int viewer_follow_timeout(int timeout_ms)
{
    if (!g.on || !g.dirty) return timeout_ms;
    int64_t left = g.last + FOLLOW_GAP_MS - sys_clock_ms();
    if (left < 0) left = 0;
    return timeout_ms >= 0 && timeout_ms < left ? timeout_ms : (int)left;
}

void viewer_badge(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, const char *s, bool good)
{
    uintptr_t addr = (uintptr_t)v;
    const Widget *w = (const Widget *)addr;
    int sw = utf8_display_width(s) + 2;
    if (sw > w->w - 4) return;
    ScreenBuffer_set_pen(scr, good ? th->accent : th->warn_fg, th->dialog_bg, ATTR_BOLD);
    int x = w->x + w->w - 2 - sw;
    (void)ScreenBuffer_draw_text(scr, x, w->y + 1, "[", 1);
    (void)ScreenBuffer_draw_text(scr, x + 1, w->y + 1, s, sw - 2);
    (void)ScreenBuffer_draw_text(scr, x + sw - 1, w->y + 1, "]", 1);
}

void viewer_follow_draw(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th)
{
    if (g.v != v) return;
    const LangStrings *ls = i18n_get();
    const char *s = !g.on ? (g.err == NOT_A_FILE ? ls->s[LS_vw_follow_no] : fs_errno_message(g.err))
                  : ls->s[g.paused ? LS_vw_follow_paused : g.gone ? LS_vw_follow_gone : LS_vw_follow_on];
    viewer_badge(v, scr, th, s, g.on && !g.paused && !g.gone);
}
