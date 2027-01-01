/* include/duop_arcpack_int.h - what the files of the archive writer share (src/fs/arc_pack.c: walking and output, tar_write.c, zip_write.c). */
#pragma once
#include "duop_arcpack.h"
#include "duop_codec.h"
#include "duop_config.h"
#include "duop_pal.h"
#include "duop_deflate.h"
#include "duop_zstd_enc.h"

#ifndef ARC_PACK_ZIP64_AT
#define ARC_PACK_ZIP64_AT 0xFFFF0000ull        /* an entry this big (or bigger) gets ZIP64 records; tests lower it */
#endif

/* zip: a member of another zip taken over as it is stored there - its packed bytes follow through zip_data */
typedef struct ZipRaw {
    uint64_t csize, usize;
    uint32_t crc;
    uint16_t method, flags;            /* flags: the bits 1 and 2 of the general flags (what they say depends on the method: LZMA's end marker) */
} ZipRaw;

typedef struct PackEntry {
    const char *name;                  /* path inside the archive, '/' separated; a folder's ends with '/' */
    const char *link;                  /* symlink target, else NULL */
    uint64_t size;                     /* bytes of data to come (0 for folders and links in a tar) */
    int64_t mtime;
    uint32_t mode;                     /* permission bits */
    uint32_t uid, gid;
    char type;                         /* '0' file, '5' folder, '2' symlink, '1' hard link */
    const ZipRaw *raw;                 /* zip: already packed (arc_edit.c), else NULL */
    const char *uname, *gname;         /* tar: the names of the owner and the group, or NULL */
} PackEntry;

/* ---- rewriting an existing archive (arc_edit.c drives arc_pack with this) ---- */
typedef struct Pack Pack;
typedef struct ArcPackEdit {
    FileStat lock;                     /* dst as it was read: it is replaced only while it is still that file (else -ESTALE) */
    int (*copy)(void *ctx, Pack *p);   /* writes what is kept of the old archive, before the names are walked: 0 or an error */
    bool (*taken)(void *ctx, const char *path);   /* an archive path (no trailing '/') the archive keeps: that file is not added */
    void *ctx;
    uint64_t total_files, total_bytes; /* what copy() will write, for the progress totals */
} ArcPackEdit;
int arc_pack_put(Pack *p, const PackEntry *e);                         /* one entry's header (its data follows through arc_pack_put_data) */
int arc_pack_put_data(Pack *p, const uint8_t *b, size_t n);
int arc_pack_put_end(Pack *p);
void arc_pack_put_comment(Pack *p, const uint8_t *text, uint32_t n);     /* the comment of a zip (at most 65535 bytes, valid until the end of the run) */
extern void (*g_pack_before_commit)(const char *dst);                  /* tests: runs just before the rename (NULL in the product) */

/* ---- what a run leaves out and stores once (arc_pack_sel.c) ---- */
#define PACK_LINKS_MAX (1u << 20)              /* files with hard links remembered; beyond, their other names hold the data again */
typedef struct PackLink { uint64_t dev, ino; uint32_t off, used; } PackLink;
typedef struct PackLinks { PackLink *slot; char *arena; size_t alen, acap; uint32_t cap, n; } PackLinks;
bool pack_excluded(const char *list, const char *path, size_t n, bool dir);         /* path[0, n): the archive path without a trailing '/' */
const char *pack_link_find(const PackLinks *t, uint64_t dev, uint64_t ino);         /* the first archive name of that file, or NULL */
void pack_link_add(PackLinks *t, uint64_t dev, uint64_t ino, const char *name);     /* best effort: out of memory or past the limit, nothing */
void pack_links_free(PackLinks *t);

/* ---- tar (tar_write.c): ustar headers, PAX extended headers for what ustar cannot say ---- */
typedef struct TarWriter {
    const CodecSink *out;
    uint64_t left;                     /* data bytes still due for the current entry */
    uint64_t size;                     /* its declared size, for the padding */
    char pax[2 * 4096 + 512];
} TarWriter;
int tar_begin(TarWriter *t, const PackEntry *e);
int tar_data(TarWriter *t, const uint8_t *p, size_t n);
int tar_end(TarWriter *t);             /* zeros for data that did not come, then the padding to 512 */
int tar_finish(TarWriter *t);          /* the two zero blocks */

/* ---- zip (zip_write.c): streamed entries with data descriptors, central directory at the end ---- */
typedef struct ZipWriter ZipWriter;
ZipWriter *zip_new(const CodecSink *out, int level);
int zip_begin(ZipWriter *z, const PackEntry *e);
int zip_data(ZipWriter *z, const uint8_t *p, size_t n);
int zip_end(ZipWriter *z);
void zip_comment(ZipWriter *z, const uint8_t *text, uint32_t n);
int zip_finish(ZipWriter *z);
void zip_free(ZipWriter *z);

/* ---- the output of a pack run (arc_pack_out.c): a temporary file next to dst, an optional gzip or zstd layer, commit by rename ---- */
typedef struct PackOut {
    int fd;
    char part[PATH_MAX], dst[PATH_MAX];
    uint64_t dev, ino;                 /* of the temporary file: it is never packed into itself */
    const FileStat *replace;           /* the archive being rewritten (dev, ino, size, mtime, mode), or NULL: dst must not exist */
    uint64_t bytes_out;
    int err;                           /* the first failure of the sink, kept for the caller */
    CodecSink file;                    /* raw bytes to the file */
    CodecSink top;                     /* where the tar / zip writer writes: the file, or the gzip layer */
    Deflate *def;
    ZstdEnc *zst;
    CodecSink gz_in, gz_out;
    uint32_t crc;
    uint64_t usize;
    bool gz_started;
} PackOut;
/* -EEXIST when dst exists (unless replace names the archive being rewritten), -errno when the file cannot be made */
int pack_out_open(PackOut *o, const char *dst, uint32_t format, uint32_t level, const FileStat *replace);
int pack_out_close(PackOut *o, bool commit);                                         /* gzip trailer / zstd end, fsync, rename (commit) or removal */
