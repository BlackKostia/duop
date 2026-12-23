/* src/fs/pkg_unpack.c - opening and unpacking a package archive with the archive engine (freestanding C23): every format it reads, no
 * limit on the number of members, every member verified. A package that is damaged anywhere is refused before a file is written. */
#include "duop_pkgarc.h"
#include "duop_hash.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define PKG_FILE_MAX (1ull << 30)            /* the archive file */
#define PKG_UNPACKED_MAX (4ull << 30)        /* the unpacked stream, and all members together */
#define COPY_BUF 65536u

/* path -> the open descriptor out, hashed: 0 or -errno */
static intptr_t copy_hashed(const char *path, int out, char *out_sha_hex65)
{
    intptr_t in = os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);   /* a FIFO must not block */
    if (os_is_err(in)) return in;
    FileStat st;
    intptr_t n = os_fstat((int)in, &st);
    if (n == 0 && (st.mode & S_IFMT) != S_IFREG) n = -EINVAL;
    uint8_t *buf = n == 0 ? mem_alloc(COPY_BUF) : nullptr;
    if (n == 0 && !buf) n = -ENOMEM;
    ShaCtx sha;
    sha256_init(&sha);
    uint64_t total = 0;
    while (n >= 0 && (n = sys_read_retry((int)in, buf, COPY_BUF)) > 0) {
        sha256_update(&sha, buf, (size_t)n);
        total += (uint64_t)n;
        n = total > PKG_FILE_MAX ? -EFBIG : sys_write_all(out, buf, (size_t)n);
    }
    sha256_final_hex(&sha, out_sha_hex65);
    mem_free(buf);
    (void)os_close((int)in);
    return n;
}

static int index_archive(PkgArc *a, const char *path)
{
    int type = arc_detect_file(path);
    if (type <= 0) return -EINVAL;
    if (type == ARC_UNSUPPORTED) return -EOPNOTSUPP;
    int rc = arc_source_open_max(&a->src, path, type, PKG_UNPACKED_MAX);
    if (rc) return rc;
    TryFrame f;
    volatile int pr = -EIO;
    if (os_try_begin(&f) == 0) {
        pr = arc_parse_source(&a->src, path, &a->idx, &a->info);
        os_try_end(&f);
    }
    rc = pr;
    if (rc == 0) rc = arc_idx_finish(&a->idx);
    if (rc == 0 && a->info.damaged) rc = -EBADMSG;
    return rc;
}

int pkg_arc_open(PkgArc *a, const char *path, char *out_sha_hex65)
{
    mem_zero(a, sizeof *a);
    arc_idx_init(&a->idx);
    char tmp[PATH_MAX];
    intptr_t fd = tmp_open_unique("pkg_arc", ".tmp", tmp, sizeof tmp);
    if (os_is_err(fd)) return (int)fd;
    intptr_t rc = copy_hashed(path, (int)fd, out_sha_hex65);
    intptr_t c = os_close((int)fd);
    if (rc >= 0 && c < 0) rc = c;
    if (rc >= 0) rc = index_archive(a, tmp);
    (void)os_unlinkat(AT_FDCWD, tmp, 0);
    if (rc < 0) pkg_arc_close(a);
    return (int)rc;
}

void pkg_arc_close(PkgArc *a)
{
    arc_idx_free(&a->idx);
    arc_source_close(&a->src);
}

/* the member holding the data of it: 1 with *data, 0 when it is no file, -ENOENT for a hard link to nothing */
static int file_data(const PkgArc *a, const ArcItem *it, const ArcItem **data)
{
    if (it->flags & (ARC_F_DIR | ARC_F_SYMLINK | ARC_F_SPECIAL | ARC_F_UNSAFE)) return 0;
    const ArcItem *t = it;
    for (int hops = 0; t && (t->flags & ARC_F_HARDLINK) && hops < 8; hops++) {
        const char *l = arc_item_link(&a->idx, t);
        t = l ? arc_idx_find_raw(&a->idx, l, str_len(l)) : nullptr;
    }
    if (t && (t->flags & (ARC_F_HARDLINK | ARC_F_DIR | ARC_F_SYMLINK | ARC_F_SPECIAL | ARC_F_UNSAFE))) t = nullptr;
    if (!t) return -ENOENT;
    *data = t;
    return 1;
}

static int decode_to(const PkgArc *a, const ArcItem *data, int fd)
{
    TryFrame f;
    volatile intptr_t r = -EIO;
    if (os_try_begin(&f) == 0) {
        r = arc_extract_item(&a->src, data, fd);
        os_try_end(&f);
    }
    return (int)r;
}

int pkg_arc_check(const PkgArc *a)
{
    intptr_t null = os_openat(AT_FDCWD, "/dev/null", O_WRONLY | O_CLOEXEC, 0);
    if (os_is_err(null)) return (int)null;
    uint64_t total = 0;
    int r = 0;
    for (uint32_t i = 0; i < a->idx.count && r >= 0; i++) {
        const ArcItem *data = nullptr;
        r = file_data(a, &a->idx.items[i], &data);
        if (r > 0 && (data->size > PKG_UNPACKED_MAX || (total += data->size) > PKG_UNPACKED_MAX)) r = -EFBIG;
        if (r > 0) r = decode_to(a, data, (int)null);
    }
    (void)os_close((int)null);
    return r < 0 ? r : 0;
}

int pkg_arc_extract(const PkgArc *a, const ArcItem *it, const char *dest)
{
    const ArcItem *data = nullptr;
    int r = file_data(a, it, &data);
    if (r <= 0) return r;
    intptr_t fd = os_openat(AT_FDCWD, dest, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (os_is_err(fd)) return (int)fd;
    r = decode_to(a, data, (int)fd);
    intptr_t c = os_close((int)fd);
    if (r == 0 && c < 0) r = (int)c;
    return r < 0 ? r : 1;
}
