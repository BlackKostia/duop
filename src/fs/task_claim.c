/* src/fs/task_claim.c - may two jobs run at the same time? (freestanding C23; include/duop_lane.h)
 *
 * Two jobs of one disk would only slow each other down, so a job on this computer claims the disks it reads and writes: the whole disk of a partition, the
 * first disk below a volume. A job with a server claims the hosts instead: the network is what it waits for. In both cases what one job changes must not be
 * what the other one reads or changes; the paths are compared for that, without the symbolic links on the way. When in doubt the later job waits. */
#include "duop_lane.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"

#define DENTS 4096
#define BTRFS_MAGIC 0x9123683Eu

static uint64_t hash(const char *s, size_t n, uint64_t h)
{
    for (; n; n--, s++) h = (h ^ (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s)) * 0x100000001B3ull;
    return h ^ h >> 32;
}

static void add_key(TaskClaim *c, uint64_t k)
{
    for (uint32_t i = 0; i < c->keys; i++)
        if (c->key[i] == k) return;
    if (c->keys < CLAIM_KEYS) c->key[c->keys++] = k;
    else c->all = true;
}

/* ---- disks ---- */

/* the first entry of a folder, or false */
static bool first_entry(const char *dir, char *out, size_t cap)
{
    static char buf[DENTS];
    intptr_t fd = os_openat(AT_FDCWD, dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    bool found = false;
    for (intptr_t n; !found && (n = os_dir_read((int)fd, buf, sizeof buf)) > 0;) {
        size_t pos = 0;
        uint8_t type;
        for (const char *name; !found && (name = os_dir_next_ex(buf, (size_t)n, &pos, &type));) {
            found = name[0] != '.';
            if (found) (void)str_copy(out, name, cap);
        }
    }
    (void)os_close((int)fd);
    return found;
}

/* "nvme0n1" for the partition nvme0n1p2, "sda" for a volume that begins on sda3; false: no block device */
static bool disk_of(uint64_t dev, char out[128])
{
    static char link[PATH_MAX];
    char path[256] = "/sys/dev/block/";
    size_t n = 15;
    n += u64_to_dec((dev >> 8 & 0xfff) | (dev >> 32 & ~0xfffull), path + n);
    path[n++] = ':';
    n += u64_to_dec((dev & 0xff) | (dev >> 12 & 0xfff00), path + n);
    path[n] = 0;
    for (int depth = 0; depth < 8; depth++) {
        intptr_t got = os_readlinkat(AT_FDCWD, path, link, sizeof link - 1);
        if (got <= 0) return depth > 0;
        link[got] = 0;
        const char *name = path_basename(link);
        (void)str_copy(path, "/sys/class/block/", sizeof path);
        size_t at = 17 + str_copy(path + 17, name, 128);
        (void)str_copy(path + at, "/partition", 16);
        FileStat st;
        if (os_statat(AT_FDCWD, path, &st, 1) >= 0) {                  /* a partition lies in the folder of its disk */
            link[(size_t)(name - link) - 1] = 0;
            name = path_basename(link);
        }
        (void)str_copy(out, name, 128);
        at = 17 + str_copy(path + 17, name, 128);
        (void)str_copy(path + at, "/slaves", 16);
        if (!first_entry(path, path + 17, 128)) return true;           /* else: path is what the volume lies on */
    }
    return true;
}

static void add_disk(TaskClaim *c, uint64_t dev, uint32_t fs)
{
    char name[128];
    if (disk_of(dev, name)) add_key(c, hash(name, str_len(name), 1));
    else add_key(c, fs == BTRFS_MAGIC ? BTRFS_MAGIC : dev << 1);       /* each part of a btrfs has a number of its own; memory, a network */
}

/* path without the links in it, into out; what is not there yet stays as it is written. The disk goes into c when it is asked for */
static void place(TaskClaim *c, const char *path, bool disk, char out[PATH_MAX])
{
    static char whole[PATH_MAX], part[PATH_MAX];
    char link[40] = "/proc/self/fd/";
    if (path[0] == '/') (void)str_copy(whole, path, PATH_MAX);
    else if (os_getcwd(part, PATH_MAX) < 0 || path_join(whole, part, path, PATH_MAX) < 0) {
        c->all = true;
        return;
    }
    size_t n = str_copy(part, whole, PATH_MAX);
    intptr_t fd;
    while ((fd = os_openat(AT_FDCWD, part, O_PATH | O_CLOEXEC, 0)) < 0 && n > 1) {
        while (n > 1 && part[n - 1] == '/') n--;
        while (n > 1 && part[n - 1] != '/') n--;
        part[n] = 0;
    }
    if (fd < 0) {
        c->all = true;
        return;
    }
    link[14 + u64_to_dec((uint64_t)fd, link + 14)] = 0;
    intptr_t got = os_readlinkat(AT_FDCWD, link, out, PATH_MAX - 1);
    out[got > 0 ? got : 0] = 0;
    FileStat st;
    uint64_t fs[15] = {0};
    if (got <= 0 || os_fstat((int)fd, &st) < 0) c->all = true;
    else if (disk) add_disk(c, st.dev, os_fstatfs((int)fd, fs) < 0 ? 0 : (uint32_t)fs[0]);
    (void)os_close((int)fd);
    while (whole[n] == '/') n++;
    if (got > 0 && whole[n] && path_join(out, out, whole + n, PATH_MAX) < 0) c->all = true;
}

/* ---- jobs ---- */

/* the host of an address: false for a path of this computer. Whoever logs in and by which port, it is one computer */
static bool add_host(TaskClaim *c, const char *text)
{
    size_t scheme = 0, end, host;
    while (text[scheme] && text[scheme] != ':' && text[scheme] != '/') scheme++;
    if (!scheme || !str_starts_with(text + scheme, "://")) return false;
    host = end = scheme + 3;
    for (; text[end] && text[end] != '/'; end++)
        if (text[end] == '@') host = end + 1;
    size_t stop = end;
    while (stop > host && (uint8_t)(text[stop - 1] - '0') <= 9) stop--;
    if (stop > host && text[stop - 1] == ':') end = stop - 1;
    add_key(c, hash(text + host, end - host, hash(text, scheme, 2)));
    return true;
}

static void add_names(TaskClaim *c, const TaskJob *job)
{
    const char *s = job->names;
    for (uint32_t i = 0; i < job->count; i++) {
        size_t n = str_len(s);
        uint64_t h = hash(s, n, 3) % (CLAIM_NAMES * 64);
        for (size_t k = 0; k < n; k++)
            if (s[k] == '%' || s[k] == '/' || (uint8_t)s[k] >= 0x80) c->into = false;      /* it may be written in another way: do not look at the names */
        c->name[h / 64] |= 1ull << h % 64;
        s += n + 1;
    }
}

/* the source folder, or the only entry of it */
static void add_source(TaskClaim *c, const TaskJob *job, bool disk)
{
    FileStat st;
    place(c, job->src_dir, disk, c->src);
    if (job->count != 1 || c->all) return;
    if (path_join(c->src, c->src, job->names, PATH_MAX) < 0) c->all = true;
    else if (disk && os_statat(AT_FDCWD, c->src, &st, 0) >= 0) add_disk(c, st.dev, 0);
}

static void claim_files(TaskClaim *c, const TaskJob *job, uint32_t op)
{
    bool from = add_host(c, job->src_dir), to = op != TASK_OP_DELETE && add_host(c, job->dst);
    bool disk = !from && !to;
    c->takes = op != TASK_OP_COPY;
    if (!from) add_source(c, job, disk);
    if (op == TASK_OP_DELETE || to) return;
    place(c, job->dst, disk, c->dst);
    c->into = job->join_dst == 1;
    add_names(c, job);
}

void task_claim(const TaskJob *job, TaskClaim *c)
{
    mem_zero(c, sizeof *c);
    switch (job->op) {
    case TASK_OP_COPY: case TASK_OP_MOVE: case TASK_OP_DELETE: claim_files(c, job, job->op); return;
    case TASK_OP_SFTP + TASK_OP_COPY: case TASK_OP_SFTP + TASK_OP_MOVE: case TASK_OP_SFTP + TASK_OP_DELETE: claim_files(c, job, job->op - TASK_OP_SFTP); return;
    case TASK_OP_SFTP + SFTP_OP_MKDIR: case TASK_OP_SFTP + SFTP_OP_NEWFILE: case TASK_OP_SFTP + SFTP_OP_RENAME: case TASK_OP_SFTP + SFTP_OP_CHMOD:
        c->all = !add_host(c, job->src_dir);
        return;
    case TASK_OP_UNPACK: case TASK_OP_ARCTEST: case TASK_OP_PACK:
        c->archive = true;
        place(c, job->src_dir, true, c->src);
        if (job->op != TASK_OP_ARCTEST) place(c, job->dst, true, c->dst);
        return;
    default: c->all = true;
    }
}

/* one is the other, or lies in it */
static bool overlap(const char *a, const char *b)
{
    if (!a[0] || !b[0]) return false;
    while (*a && *a == *b) a++, b++;
    if (!*a) return !*b || *b == '/' || a[-1] == '/';
    return !*b && (*a == '/' || b[-1] == '/');
}

static bool same_names(const TaskClaim *a, const TaskClaim *b)
{
    if (!a->into || !b->into || str_cmp(a->dst, b->dst)) return true;
    for (int i = 0; i < CLAIM_NAMES; i++)
        if (a->name[i] & b->name[i]) return true;
    return false;
}

bool task_claims_clash(const TaskClaim *a, const TaskClaim *b)
{
    if (a->all || b->all || (a->archive && b->archive)) return true;
    for (uint32_t i = 0; i < a->keys; i++)
        for (uint32_t k = 0; k < b->keys; k++)
            if (a->key[i] == b->key[k]) return true;
    if ((a->takes || b->takes) && overlap(a->src, b->src)) return true;
    if (overlap(a->dst, b->src) || overlap(a->src, b->dst)) return true;
    return overlap(a->dst, b->dst) && same_names(a, b);
}
