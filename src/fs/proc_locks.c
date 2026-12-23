/* src/fs/proc_locks.c - which processes hold a file (freestanding C23; include/duop_locks.h).
 *
 * Every /proc/<pid>: fd, cwd, root, exe and maps. A file is recognised by device and inode, so another name of it counts and a new file under
 * the old name does not; below a folder the names of the kernel decide. Processes come and go during the scan: what is gone is left out. */
#include "duop_locks.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define DENTS 8192
#define MAPS (2 * PATH_MAX + 256)                                      /* holds any line of maps */
#define PF_KTHREAD 0x00200000u

typedef struct {
    const HoldTarget *t;
    size_t plen;
    char dents[DENTS], maps[MAPS], link[PATH_MAX + 16];
} Scan;

static int read_small(int dir, const char *name, char *buf, size_t cap)
{
    intptr_t fd = os_openat(dir, name, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return (int)fd;
    size_t n = 0;
    intptr_t r;
    while (n < cap - 1 && ((r = os_read((int)fd, buf + n, cap - 1 - n)) > 0 || r == -EINTR)) n += r > 0 ? (size_t)r : 0;
    (void)os_close((int)fd);
    buf[n] = 0;
    return (int)n;
}

static uint64_t number(const char **s, unsigned base)
{
    uint64_t v = 0;
    for (;; (*s)++) {
        unsigned c = (unsigned char)**s, d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
        if (d >= base) return v;
        v = v * base + d;
    }
}

/* name, start time, state and flags from "pid (name) S ppid ..."; the name may hold anything, also ')' */
static bool read_stat(int dir, ProcHold *p, char *state, uint32_t *flags)
{
    char buf[1024];
    if (read_small(dir, "stat", buf, sizeof buf) <= 0) return false;
    const char *a = str_chr(buf, '('), *b = str_rchr(buf, ')');
    if (!a || !b || b < a || b[1] != ' ') return false;
    size_t n = (size_t)(b - a);
    (void)str_copy(p->name, a + 1, n < sizeof p->name ? n : sizeof p->name);
    const char *s = b + 2;
    *state = *s;
    for (int field = 3; field < 22; field++) {
        s = str_chr(s, ' ');
        if (!s) return false;
        s++;
        if (field + 1 == 9) {
            const char *f = s;
            *flags = (uint32_t)number(&f, 10);
        }
    }
    p->start = number(&s, 10);
    return true;
}

static bool below(const Scan *c, const char *path)
{
    return c->t->dir && !os_mem_cmp_fast(path, c->t->path, c->plen) && (path[c->plen] == '/' || c->plen == 1);
}

/* the link `name` in dir leads to the target, or below it: 1, 0, or -errno */
static int leads_to(Scan *c, int dir, const char *name)
{
    intptr_t n = os_readlinkat(dir, name, c->link, sizeof c->link - 1);
    if (n < 0) return (int)n;
    c->link[n] = 0;
    if (c->link[0] != '/') return 0;                                   /* a socket, a pipe */
    if ((size_t)n > c->plen && below(c, c->link)) return 1;
    FileStat st;
    return os_statat(dir, name, &st, 1) >= 0 && st.ino == c->t->ino && st.dev == c->t->dev;
}

static uint32_t fd_how(int proc, const char *fd)
{
    char name[40], buf[1024];
    (void)str_copy(name, "fdinfo/", sizeof name);
    (void)str_cat(name, fd, sizeof name);
    if (read_small(proc, name, buf, sizeof buf) <= 0) return HOLD_READ;
    uint32_t how = 0;
    for (const char *s = buf; s; s = str_chr(s, '\n'), s = s ? s + 1 : s) {
        if (str_starts_with(s, "lock:")) how |= HOLD_LOCK;
        if (!str_starts_with(s, "flags:")) continue;
        s += 6;
        while (*s == ' ' || *s == '\t') s++;
        uint64_t mode = number(&s, 8) & 3;
        how |= mode == 1 ? HOLD_WRITE : mode == 2 ? HOLD_READ | HOLD_WRITE : HOLD_READ;
    }
    return how ? how : HOLD_READ;
}

/* the open descriptors; -errno when the process does not let us look */
static int scan_fds(Scan *c, int proc, uint32_t *how)
{
    intptr_t dir = os_openat(proc, "fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (dir < 0) return (int)dir;
    intptr_t got;
    while ((got = os_dir_read((int)dir, c->dents, DENTS)) > 0) {
        size_t pos = 0;
        for (const char *nm; (nm = os_dir_next(c->dents, (size_t)got, &pos));)
            if (nm[0] != '.' && leads_to(c, (int)dir, nm) == 1) *how |= fd_how(proc, nm);
    }
    (void)os_close((int)dir);
    return 0;
}

/* "start-end rwxs offset major:minor inode   path" */
static uint32_t map_line(const Scan *c, const char *s)
{
    const char *perm = str_chr(s, ' ');
    if (!perm || !str_chr(perm + 1, ' ')) return 0;
    const char *f = str_chr(perm + 1, ' ') + 1;
    (void)number(&f, 16);
    if (*f++ != ' ') return 0;
    uint64_t major = number(&f, 16);
    if (*f++ != ':') return 0;
    uint64_t minor = number(&f, 16);
    if (*f++ != ' ') return 0;
    uint64_t ino = number(&f, 10);
    while (*f == ' ') f++;
    if (!ino || *f != '/') return 0;
    uint64_t dev = c->t->dev;
    bool same = major == ((dev >> 8) & 0xFFF) && minor == ((dev & 0xFF) | ((dev >> 12) & 0xFFF00));
    bool hit = ino == c->t->ino && (same || !str_cmp(f, c->t->path));  /* btrfs and overlay name another device here */
    if (!hit && !(str_len(f) > c->plen && below(c, f))) return 0;
    return HOLD_MAP | (perm[2] == 'w' && perm[4] == 's' ? HOLD_WRITE : 0);
}

static uint32_t scan_maps(Scan *c, int proc)
{
    intptr_t fd = os_openat(proc, "maps", O_RDONLY | O_CLOEXEC, 0), r;
    if (fd < 0) return 0;
    uint32_t how = 0;
    size_t have = 0;
    while ((r = os_read((int)fd, c->maps + have, MAPS - 1 - have)) > 0 || r == -EINTR) {
        have += r > 0 ? (size_t)r : 0;
        size_t at = 0;
        for (size_t e; at < have && (e = os_mem_find_byte(c->maps + at, have - at, '\n')) < have - at; at += e + 1) {
            c->maps[at + e] = 0;
            how |= map_line(c, c->maps + at);
        }
        if (!at && have == MAPS - 1) at = have;                        /* no such line exists: never stand still */
        os_mem_move_fast(c->maps, c->maps + at, have - at);
        have -= at;
    }
    (void)os_close((int)fd);
    return how;
}

/* 1 when p holds the target, 0 when not, -EACCES when it does not let us look */
static int look_into(Scan *c, int proc, ProcHold *p)
{
    char state = 0;
    uint32_t flags = 0;
    if (!read_stat(proc, p, &state, &flags) || state == 'Z' || (flags & PF_KTHREAD)) return 0;
    p->how = 0;
    int r = scan_fds(c, proc, &p->how);
    if (r == -EACCES || r == -EPERM) return -EACCES;
    if (leads_to(c, proc, "cwd") == 1) p->how |= HOLD_CWD;
    if (c->plen > 1 && leads_to(c, proc, "root") == 1) p->how |= HOLD_ROOT;
    p->how |= scan_maps(c, proc);
    if (leads_to(c, proc, "exe") == 1) p->how = (p->how & ~(uint32_t)HOLD_MAP) | HOLD_EXE;
    return p->how != 0;
}

int proc_hold_target(const char *path, HoldTarget *t)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_PATH | O_CLOEXEC, 0);
    if (fd < 0) return (int)fd;
    FileStat st;
    int r = os_fstat((int)fd, &st);
    if (r >= 0) {
        char link[40] = "/proc/self/fd/";
        (void)u64_to_dec((uint64_t)fd, link + str_len(link));
        intptr_t n = os_readlinkat(AT_FDCWD, link, t->path, sizeof t->path - 1);
        r = n < 0 ? (int)n : 0;
        t->path[n < 0 ? 0 : n] = 0;
        t->dev = st.dev;
        t->ino = st.ino;
        t->dir = (st.mode & S_IFMT) == S_IFDIR;
    }
    (void)os_close((int)fd);
    return r;
}

int proc_hold_scan(const HoldTarget *t, int skip, bool (*found)(void *ctx, const ProcHold *p), void *ctx)
{
    Scan *c = mem_alloc(sizeof *c);
    char *dents = mem_alloc(DENTS);
    intptr_t root = c && dents ? os_openat(AT_FDCWD, "/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0) : -ENOMEM, got = 0;
    int hidden = 0, self = (int)os_getpid();
    bool go = root >= 0, init = false;
    if (go) {
        c->t = t;
        c->plen = str_len(t->path);
    }
    while (go && (got = os_dir_read((int)root, dents, DENTS)) > 0) {
        size_t pos = 0;
        for (const char *nm; go && (nm = os_dir_next(dents, (size_t)got, &pos));) {
            const char *e = nm;
            ProcHold p = {.pid = (int32_t)number(&e, 10)};
            if (*e || !p.pid) continue;
            init = init || p.pid == 1;
            if (p.pid == skip || p.pid == self) continue;
            intptr_t proc = os_openat((int)root, nm, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
            if (proc < 0) continue;
            int r = look_into(c, (int)proc, &p);
            (void)os_close((int)proc);
            if (r < 0) hidden++;
            else if (r) go = found(ctx, &p);
        }
    }
    if (root >= 0) (void)os_close((int)root);
    mem_free(dents);
    mem_free(c);
    if (root < 0 || got < 0) return (int)(root < 0 ? root : got);
    return hidden || init || !go ? hidden : 1;                         /* no process 1 to be seen: /proc hides the others (hidepid) */
}

/* The descriptor is opened first and the start time read after it: when that is still the one of the scan, the process has lived all along, so
 * the descriptor stands for it and for nobody who gets its PID later. */
int proc_hold_term(const ProcHold *p)
{
    intptr_t fd = os_pidfd_open(p->pid, 0);
    if (fd < 0) return (int)fd;
    char dir[40] = "/proc/";
    (void)u64_to_dec((uint64_t)p->pid, dir + 6);
    intptr_t proc = os_openat(AT_FDCWD, dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    ProcHold now = {};
    char state;
    uint32_t flags;
    int r = -ESRCH;
    if (proc >= 0) {
        if (read_stat((int)proc, &now, &state, &flags) && now.start == p->start && state != 'Z')
            r = (int)os_pidfd_send_signal((int)fd, SIGTERM, nullptr, 0);
        (void)os_close((int)proc);
    }
    (void)os_close((int)fd);
    return r;
}
