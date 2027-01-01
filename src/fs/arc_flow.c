/* src/fs/arc_flow.c - a single compressed file (.gz .zst .xz .bz2 .lzma) unpacked by a process of its own while its text is already read
 * (freestanding C23; ArcFlow in include/duop_arcflow.h).
 *
 * The text goes to a file without a name (arc_temp.c), so nothing is left behind whatever happens. The process says through a pipe how much there is, at
 * once and then every FLOW_GAP_MS, and at the end how it ended; when nobody reads the pipe any more, it ends too. It has no rights but
 * to write into the two (isolate.c). */
#include "duop_arcflow.h"
#include "duop_arclimits.h"
#include "duop_arcvfs.h"
#include "duop_isolate.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sys.h"

#define FLOW_GAP_MS 100

typedef struct Word { uint64_t len; int64_t rc; } Word;                /* rc 1: there will be more */
typedef struct Out { int fd, pipe; uint64_t len; int64_t said; } Out;

static bool say(Out *o, int64_t rc)
{
    Word w = {o->len, rc};
    o->said = os_clock_ms();
    return sys_write_all(o->pipe, &w, sizeof w) == (intptr_t)sizeof w;
}

static intptr_t put(void *ctx, const uint8_t *buf, size_t len)
{
    Out *o = ctx;
    bool first = !o->len;
    intptr_t r = sys_write_all(o->fd, buf, len);
    if (r < 0) return r;
    o->len += len;
    return (first || os_clock_ms() - o->said >= FLOW_GAP_MS) && !say(o, 1) ? -ECANCELED : 0;
}

[[noreturn]] static void child(ArcDecodeFn decode, const void *m, uint64_t len, int ui, int fd, int out)
{
    (void)os_set_pdeathsig(ui, SIGKILL);
    IsolateKeep k = {nullptr, {out, fd, -1}, {-1, -1}};
    isolate_self(&k);                                                  /* the packed bytes are mapped already: no file may be opened */
    Out o = {fd, out, 0, 0};
    CodecSink sink = {put, &o};
    CodecResult res;
    TryFrame f;
    volatile intptr_t rc = -EIO;
    if (os_try_begin(&f) == 0) {                                       /* the file may be cut short under the mapping */
        rc = decode(m, len, g_arc_open_max, &sink, &res);
        os_try_end(&f);
    }
    (void)say(&o, rc < 0 ? rc : 0);
    os_exit(0);
}

static bool single(int type) { return type == ARC_GZ || type == ARC_ZST || type == ARC_XZ || type == ARC_BZ || type == ARC_LZMA; }

static void close_fd(int *fd)
{
    if (*fd >= 0) (void)os_close(*fd);
    *fd = -1;
}

static int launch(ArcFlow *f, int type)
{
    FileStat st;
    int r = os_fstat(f->src, &st), fds[2], ui = (int)os_getpid();
    if (r < 0) return r;
    void *m = st.size > 0 ? os_mmap_file_ro(f->src, (size_t)st.size) : nullptr;
    if (!m) return -ENOMEM;
    r = os_pipe_cloexec(fds);
    if (r >= 0) {
        intptr_t pid = os_fork();
        if (pid == 0) {
            (void)os_close(fds[0]);
            child(arc_decoder_of(type), m, (uint64_t)st.size, ui, f->fd, fds[1]);
        }
        (void)os_close(fds[1]);
        f->pipe = fds[0];
        f->pid = pid > 0 ? (int)pid : 0;
        r = pid < 0 ? (int)pid : os_set_nonblock(fds[0]);
    }
    os_munmap(m, (size_t)st.size);
    return r;
}

int arc_flow_start(ArcFlow *f, const char *path)
{
    *f = (ArcFlow){.src = -1, .fd = -1, .pipe = -1};
    int type = arc_detect_isolated(path);
    if (!single(type)) return 0;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    if (fd < 0) return (int)fd;
    f->src = (int)fd;
    FileStat st;
    int r = os_fstat(f->src, &st);
    if (r >= 0) {
        uint64_t need = (uint64_t)st.size < g_arc_open_max / 8 ? 8 * (uint64_t)st.size : g_arc_open_max;   /* logs pack well */
        fd = arc_temp_open(path, need);
        f->fd = fd < 0 ? -1 : (int)fd;
        r = fd < 0 ? (int)fd : launch(f, type);
    }
    if (r >= 0) return 1;
    arc_flow_stop(f);
    return r;
}

static void ended(ArcFlow *f, int rc)
{
    close_fd(&f->pipe);
    (void)os_kill(f->pid, SIGKILL);                                    /* not reaped yet, so the number is still its own */
    proc_reap_later(f->pid);
    f->pid = 0;
    f->rc = rc;
}

bool arc_flow_poll(ArcFlow *f)
{
    bool news = false;
    while (f->pipe >= 0) {
        Word w;
        intptr_t r = os_read(f->pipe, &w, sizeof w);                   /* written in one piece, as pipes do with so little */
        if (r == -EINTR) continue;
        if (r == -EAGAIN) break;
        news = true;
        if (r != (intptr_t)sizeof w) { ended(f, -EIO); break; }
        f->len = w.len;
        if (w.rc != 1) ended(f, (int)w.rc);
    }
    return news;
}

void arc_flow_stop(ArcFlow *f)
{
    if (f->pid > 0) ended(f, -ECANCELED);
    else proc_reap_later(0);
    close_fd(&f->pipe);
    close_fd(&f->fd);
    close_fd(&f->src);
}
