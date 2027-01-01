/* src/fs/arc_source.c - opening an archive for the virtual folder: a read-only mapping of the file (tar, zip), or of the unpacked data
 * (.tar.gz / .tar.zst / .tar.xz / .tar.bz2 and a plain .gz / .zst / .xz / .bz2: decompressed once into an unlinked temporary file, so a crash can never leave it behind).
 * The decompression is waited for here (arc_source_open) or in the TaskWorker (arc_open_task.c); arc_source_adopt takes the file the worker filled.
 * A plain .gz / .zst / .xz / .bz2 is an archive of one member, the file it unpacks to. Decoders and parsers run without rights (arc_job.c). Freestanding C23. */
#include "duop_arcbox.h"
#include "duop_arcvfs.h"
#include "duop_bzip2.h"
#include "duop_inflate.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_xz.h"
#include "duop_zstd.h"

/* the decompressor of a compressed type, NULL for tar and zip */
ArcDecodeFn arc_decoder_of(int type)
{
    if (type == ARC_TGZ || type == ARC_GZ) return gzip_decode;
    if (type == ARC_TZST || type == ARC_ZST) return zstd_decode;
    if (type == ARC_TXZ || type == ARC_XZ) return xz_decode;
    if (type == ARC_TLZ || type == ARC_LZMA) return lzma_alone_decode;
    if (type == ARC_TBZ || type == ARC_BZ) return bzip2_decode;
    if (type == ARC_CPIOZ) return arc_unwrap_decode;
    if (type == ARC_RPM) return arc_rpm_decode;
    if (type == ARC_7Z) return arc_7z_decode;
    return nullptr;
}

static bool is_single(int type) { return type == ARC_GZ || type == ARC_ZST || type == ARC_XZ || type == ARC_BZ || type == ARC_LZMA; }
static bool may_be_empty(int type) { return is_single(type) || type == ARC_7Z; }   /* a 7z of empty files / folders unpacks to nothing */

/* the `produced` bytes of the unpacked data in ifd become the source's data (ifd is closed) */
static int map_unpacked(ArcSource *s, int ifd, uint64_t produced)
{
    if (!produced) {
        (void)os_close(ifd);
        return 0;                                                              /* data stays empty: nothing to map */
    }
    void *m = os_mmap_file_ro(ifd, (size_t)produced);
    (void)os_close(ifd);
    if (!m) return -ENOMEM;
    s->data = m;
    s->map = m;
    s->len = s->map_len = produced;
    return 0;
}

static int map_decoded(ArcSource *s, const char *archive, ArcDecodeFn decode, const uint8_t *gz, uint64_t gz_len, uint64_t max)
{
    char path[PATH_MAX];
    intptr_t fd = tmp_open_unique("arc_tar", ".tmp", path, sizeof path);
    if (os_is_err(fd)) return (int)fd;
    (void)os_unlinkat(AT_FDCWD, path, 0);                                     /* it lives as long as its descriptor and mapping */
    ArcJob j = {.path = archive, .type = s->type, .decode = decode, .m = gz, .len = gz_len, .max = max, .fd = (int)fd};
    intptr_t r = arc_job_run(&j);
    if (r < 0 || (!j.produced && !may_be_empty(s->type))) {                      /* an empty tar is damaged, an empty file is a file */
        (void)os_close((int)fd);
        return r < 0 ? (int)r : -EINVAL;
    }
    return arc_source_adopt(s, (int)fd, s->type, s->mtime);                   /* as long as the file is, whatever the child said */
}

int arc_source_adopt(ArcSource *s, int fd, int type, int64_t mtime)
{
    mem_zero(s, sizeof *s);
    s->type = type;
    s->mtime = mtime;
    FileStat st;
    int r = os_fstat(fd, &st);
    if (r < 0 || st.size < 0 || (!st.size && !may_be_empty(type))) {
        (void)os_close(fd);
        return r < 0 ? r : -EINVAL;
    }
    return map_unpacked(s, fd, (uint64_t)st.size);
}

/* the synchronous open decodes in the UI process, so a slower decoder may unpack less: bzip2 a quarter of the limit, xz half, the rest all of it */
static uint64_t open_cap(int type)
{
    return type == ARC_TBZ || type == ARC_BZ ? ARC_OPEN_TGZ_MAX >> 2 : type == ARC_TXZ || type == ARC_XZ || type == ARC_TLZ || type == ARC_LZMA ? ARC_OPEN_TGZ_MAX >> 1 : ARC_OPEN_TGZ_MAX;
}

int arc_source_open(ArcSource *s, const char *path, int type) { return arc_source_open_max(s, path, type, open_cap(type)); }

void *arc_map_file(const char *path, uint64_t *len, int *err)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);   /* a FIFO named like an archive must not block */
    if (os_is_err(fd)) {
        *err = (int)fd;
        return nullptr;
    }
    FileStat st;
    int r = os_fstat((int)fd, &st);
    if (r < 0 || (st.mode & S_IFMT) != S_IFREG || st.size <= 0) {
        (void)os_close((int)fd);
        *err = r < 0 ? r : -EINVAL;
        return nullptr;
    }
    void *m = os_mmap_file_ro((int)fd, (size_t)st.size);
    (void)os_close((int)fd);
    if (!m) {
        *err = -ENOMEM;
        return nullptr;
    }
    *len = (uint64_t)st.size;
    return m;
}

int arc_source_open_max(ArcSource *s, const char *path, int type, uint64_t max_unpacked)
{
    mem_zero(s, sizeof *s);
    s->type = type;
    uint64_t len = 0;
    int err = 0;
    void *m = arc_map_file(path, &len, &err);
    if (!m) return err;
    ArcDecodeFn decode = arc_decoder_of(type);
    if (!decode) {
        s->data = m;
        s->map = m;
        s->len = s->map_len = len;
        return 0;
    }
    TryFrame f;
    volatile int rc = -EIO;
    if (os_try_begin(&f) == 0) {                                              /* the file may be cut short under the mapping */
        if (type == ARC_GZ && len >= 10) s->mtime = load_le32((const uint8_t *)m + 4);   /* the gzip header time */
        rc = map_decoded(s, path, decode, m, len, max_unpacked);
        os_try_end(&f);
    }
    os_munmap(m, (size_t)len);
    return rc;
}

void arc_source_close(ArcSource *s)
{
    arc_box_end(s);
    if (s->map) os_munmap(s->map, (size_t)s->map_len);
    if (s->points) {
        mem_free(s->points);
        (void)os_close(s->points_fd);                                          /* fault-checked: read-only */
    }
    mem_zero(s, sizeof *s);
}

/* the one member of a plain .gz / .zst / .xz / .bz2 / .lzma: the file name without the suffix (or with ".out" when it has another name), the unpacked bytes in place */
static int single_member(ArcIndex *x, const ArcSource *s, const char *path)
{
    static const char *const sfx[] = {".gz", ".zst", ".xz", ".bz2", ".lzma", ".tgz", ".tzst", ".txz", ".tbz2", ".tbz", ".tlz"};
    char name[300];
    const char *base = path_basename(path);
    size_t n = str_len(base);
    if (n > 290) return -ENAMETOOLONG;
    __builtin_memcpy(name, base, n + 1);
    bool cut = false;
    for (size_t i = 0; i < sizeof sfx / sizeof sfx[0] && !cut; i++) {
        size_t k = str_len(sfx[i]);
        if (n > k && !str_casecmp(name + n - k, sfx[i])) {
            name[n - k] = 0;
            cut = true;
        }
    }
    if (!cut) (void)str_cat(name, ".out", sizeof name);
    if (!name[0]) (void)str_copy(name, "data", sizeof name);
    ArcItem proto = {0};
    proto.size = proto.comp_size = s->len;
    proto.mtime = s->mtime;
    proto.mode = 0644;
    return arc_idx_add(x, name, str_len(name), nullptr, 0, &proto);
}

int arc_parse_here(const ArcSource *s, const char *path, ArcIndex *x, ArcParseInfo *info)
{
    if (s->type == ARC_ZIP) return arc_zip_parse(x, s->data, s->len, info);
    if (s->type == ARC_AR) return arc_ar_parse(x, s->data, s->len, info);
    if (s->type == ARC_ISO) return arc_iso_parse(x, s->data, s->len, info);
    if (s->type == ARC_7Z) return arc_7z_parse(x, s->data, s->len, path, info);
    if (s->type == ARC_CPIO || s->type == ARC_CPIOZ || s->type == ARC_RPM) return arc_cpio_parse(x, s->data, s->len, info);
    if (s->type == ARC_GZ || s->type == ARC_ZST || s->type == ARC_XZ || s->type == ARC_BZ || s->type == ARC_LZMA) return single_member(x, s, path);
    int r = arc_tar_parse(x, s->data, s->len, info);
    if (r == 0) arc_oci_mark(x);                                                  /* the whiteouts of an image layer */
    return r;
}

int arc_parse_source(const ArcSource *s, const char *path, ArcIndex *x, ArcParseInfo *info)
{
    if (g_isolated) return arc_parse_here(s, path, x, info);
    mem_zero(info, sizeof *info);
    ArcJob j = {.path = path, .type = s->type, .fd = -1, .src = s, .x = x, .info = info};
    return (int)arc_job_run(&j);
}
