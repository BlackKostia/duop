/* src/fs/undo_log.c - the record of what a copy or a move did (freestanding C23; include/duop_undo.h).
 *
 * The copy engine calls the notes below. Only the topmost new entry of a tree gets a record: what lies inside a folder that this copy made is added to
 * the sum of that folder. A record that cannot be written ends the recording, never the job. */
#include "duop_undo.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define UNDO_MAGIC 0x314f444eu
#define SEEK_SET 0
#define SEEK_END 2

static int g_fd;
static bool g_move;
static uint32_t g_inside;               /* how many folders deep in one that this copy made */
static uint64_t g_sum;

static uint64_t mix(uint64_t h, uint64_t v)
{
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    return h ^ h >> 29;
}

uint64_t undo_mark_of(const FileStat *st, const char *name)
{
    uint64_t h = mix(st->mode & S_IFMT, st->ino);
    for (const char *p = path_basename(name); *p; p++) h = mix(h, (uint8_t)*p);
    if ((st->mode & S_IFMT) == S_IFDIR) return mix(h, 1);              /* its time changes with its entries, which are counted themselves */
    return mix(mix(mix(h, (uint64_t)st->size), (uint64_t)st->mtime), st->mtime_nsec);
}

intptr_t undo_log_open(void)
{
    char path[PATH_MAX];
    intptr_t fd = tmp_open_unique("undo", "", path, PATH_MAX);
    if (fd < 0) return -EIO;
    (void)os_unlinkat(AT_FDCWD, path, 0);                              /* fault-checked: a leftover goes with the folder */
    return fd;
}

bool undo_log_put(int fd, const UndoRec *rec, const char *orig, const char *cur)
{
    static char buf[sizeof(UndoRec) + 2 * PATH_MAX];
    UndoRec r = *rec;
    r.orig_n = (uint32_t)str_len(orig) + 1;
    r.cur_n = (uint32_t)str_len(cur) + 1;
    r.magic = UNDO_MAGIC;
    if (r.orig_n > PATH_MAX || r.cur_n > PATH_MAX) return false;
    mem_copy(buf, orig, r.orig_n);
    mem_copy(buf + r.orig_n, cur, r.cur_n);
    mem_copy(buf + r.orig_n + r.cur_n, &r, sizeof r);
    int64_t at = os_lseek(fd, 0, SEEK_END);
    if (at < 0) return false;
    if (sys_write_all(fd, buf, r.orig_n + r.cur_n + sizeof r) >= 0) return true;
    (void)!os_ftruncate(fd, at);                                       /* a piece of a record would hide those before it */
    return false;
}

static bool read_at(int fd, int64_t at, void *to, size_t n)
{
    if (at < 0 || os_lseek(fd, at, SEEK_SET) < 0) return false;
    for (size_t got = 0; got < n;) {
        intptr_t r = sys_read_retry(fd, (char *)to + got, n - got);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

int64_t undo_log_last(int fd, int64_t end, UndoRec *rec, char *orig, char *cur)
{
    if (!end) return 0;
    int64_t at = end - (int64_t)sizeof *rec;
    if (!read_at(fd, at, rec, sizeof *rec) || rec->magic != UNDO_MAGIC) return -EBADMSG;
    if (!rec->orig_n || !rec->cur_n || rec->orig_n > PATH_MAX || rec->cur_n > PATH_MAX) return -EBADMSG;
    if (!read_at(fd, at -= rec->cur_n, cur, rec->cur_n) || !read_at(fd, at -= rec->orig_n, orig, rec->orig_n)) return -EBADMSG;
    return cur[rec->cur_n - 1] || orig[rec->orig_n - 1] ? -EBADMSG : at;
}

/* the whole path of name in the open folder dir */
static bool whole(int dir, const char *name, char *out)
{
    char link[40] = "/proc/self/fd/";
    if (name[0] == '/') return str_copy(out, name, PATH_MAX) < PATH_MAX - 1;
    intptr_t n;
    if (dir == AT_FDCWD) {
        if (os_getcwd(out, PATH_MAX) < 0) return false;
    } else {
        link[14 + u64_to_dec((uint64_t)dir, link + 14)] = 0;
        if ((n = os_readlinkat(AT_FDCWD, link, out, PATH_MAX - 1)) < 0) return false;
        out[n] = 0;
    }
    return path_join(out, out, name, PATH_MAX) >= 0;
}

static void put(UndoRec rec, int sdir, const char *sname, int ddir, const char *dname)
{
    static char orig[PATH_MAX], cur[PATH_MAX];
    orig[0] = cur[0] = 0;
    if (dname) rec.born = sys_birth(ddir, dname);
    bool ok = (!sname || whole(sdir, sname, orig)) && (!dname || whole(ddir, dname, cur));
    if (!ok || !undo_log_put(g_fd, &rec, orig, cur)) undo_log_use(-1, false);
}

static void note_file(const FileStat *st, int sdir, const char *sname, int ddir, const char *dname)
{
    uint64_t sum = undo_mark_of(st, dname);
    if (g_inside) g_sum += sum;
    else put((UndoRec){.kind = UR_MADE, .dev = st->dev, .ino = st->ino, .sum = sum, .mode = g_move}, sdir, sname, ddir, dname);
}

static void note_over(void)
{
    if (!g_inside) put((UndoRec){.kind = UR_OVER}, 0, nullptr, 0, nullptr);
}

static void note_enter(bool made, int dfd, const char *dname)
{
    FileStat st = {};
    if (!made && !g_inside) return;                                    /* a folder that was there: what is new in it counts by itself */
    if (!g_inside++) g_sum = 0;
    if (made && os_fstat(dfd, &st) >= 0) g_sum += undo_mark_of(&st, dname);          /* without it the sum will not fit, and the copy stays */
}

static void note_leave(bool made, const FileStat *sst, int sdir, const char *sname, int ddir, const char *dname)
{
    FileStat st;
    if (g_inside) {
        if (--g_inside || !made) return;
        if (os_statat(ddir, dname, &st, 0) < 0) return;
        put((UndoRec){.kind = UR_MADE, .dev = st.dev, .ino = st.ino, .sum = g_sum, .mode = g_move}, sdir, sname, ddir, dname);
    } else if (g_move) {
        put((UndoRec){.kind = UR_DIR, .mode = sst->mode & 07777}, sdir, sname, 0, nullptr);
    }
}

static void note_moved(uint32_t how)
{
    g_inside = 0;
    put((UndoRec){.kind = UR_MARK, .mode = how}, 0, nullptr, 0, nullptr);
}

void undo_log_renamed(const char *orig, const char *cur)
{
    FileStat st;
    if (!g_copy_notes || os_statat(AT_FDCWD, cur, &st, 0) < 0) return;
    put((UndoRec){.kind = UR_RENAMED, .dev = st.dev, .ino = st.ino}, AT_FDCWD, orig, AT_FDCWD, cur);
}

static void note_trashed(const char *orig, const char *cur)
{
    FileStat st;
    if (os_statat(AT_FDCWD, cur, &st, 0) < 0) return;
    put((UndoRec){.kind = UR_TRASHED, .dev = st.dev, .ino = st.ino}, AT_FDCWD, orig, AT_FDCWD, cur);
}

void undo_log_use(int fd, bool move)
{
    static const CopyNotes notes = {note_file, note_over, note_enter, note_leave, undo_log_renamed, note_moved, note_trashed};
    g_fd = fd;
    g_move = move;
    g_inside = 0;
    g_copy_notes = fd >= 0 ? &notes : nullptr;
}
