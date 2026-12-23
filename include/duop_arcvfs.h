/* include/duop_arcvfs.h - the archive virtual folder on the new engine (src/fs/archive_vfs.c, arc_source.c, arc_extract.c;
 * docs/ARCHIVE_TOOLS_PLAN.md, phase 1). An archive is memory-mapped, indexed once (ArcIndex) and shown one folder level at a time;
 * a member is extracted by streaming, so nothing is bounded by the size of the archive, of a member or by the number of members. */
#pragma once
#include "duop_arc.h"
#include "duop_arcparse.h"
#include "duop_codec.h"
#include "duop_task.h"

#ifndef ARC_OPEN_TGZ_MAX
#define ARC_OPEN_TGZ_MAX (512ull << 20)     /* a .tar.gz is unpacked to a temporary file to be indexed; the synchronous open (a worker is busy) allows at most this much: xz half, bzip2 a quarter.
                                               The normal open runs in the worker and is limited by arc_open_max_mb (include/duop_arclimits.h) */
#endif

typedef struct ArcPoint {                   /* an access point of a gzip / xz / bzip2 stream kept beside the index cache (src/fs/arc_points.c) */
    uint64_t in_bit, out;                   /* where decoding can start: the bit of the packed file, the position of the unpacked stream */
    uint64_t win_off;                       /* gzip: the history (wlen bytes) at this offset of the points file */
    uint32_t wlen, aux;                     /* gzip: the CRC-32 of the history; xz: the check id of the stream; bzip2: the block size level */
} ArcPoint;

typedef struct ArcSource {
    const uint8_t *data;                    /* the tar / zip bytes (for .tar.gz: the unpacked tar in an unlinked temporary file); NULL when lazy */
    uint64_t len;                           /* the bytes of data (lazy: of the unpacked stream) */
    void *map;                              /* what to os_munmap, and its length (lazy: the packed archive) */
    uint64_t map_len;
    int type;                               /* ARC_TAR / ARC_TGZ / ARC_ZIP / ARC_GZ / ARC_TZST / ARC_ZST */
    int64_t mtime;                          /* ARC_GZ: the time in the gzip header (0 when it has none) */
    uint64_t lazy_max;                      /* > 0: a lazy source from the index cache (duop_arccache.h): members are decoded from map, up to this many bytes of the stream */
    ArcPoint *points;                       /* lazy gzip: the access points (out ascending; mem_alloc'd), NULL when there are none */
    uint32_t npoints;
    int points_fd;                          /* the points file the histories are read from (open while points is set) */
} ArcSource;

/* a member that fails with -EFBIG can be had by unpacking the archive in the worker: a lazy one, or a .7z whose encrypted folders were left out */
static inline bool arc_source_grows(const ArcSource *s) { return s->lazy_max || s->type == ARC_7Z; }

typedef struct ArcVfs {                     /* DirModel.arc_ctx while virtual_mode == 2 */
    ArcSource src;
    ArcIndex idx;
    ArcParseInfo info;
    char sub[PATH_MAX];                     /* the folder shown ("" or "a/b/") */
    char orig[PATH_MAX];                    /* the real directory the archive was entered from */
    char file[PATH_MAX];                    /* the archive file (nested: the member extracted into a temp folder of its own) */
    struct ArcVfs *parent;                  /* the archive this one is a member of (NULL: a file of a real directory) */
    bool nested;                            /* file and its folder are temporary: removed when this context goes */
} ArcVfs;

/* The kind of the archive file at path by its contents, the extension deciding only where they say nothing: ARC_TAR / ARC_TGZ / ARC_ZIP / ARC_GZ / ARC_TZST / ARC_ZST
 * (a gzip that is not a tar), ARC_UNSUPPORTED (xz, bzip2, zstd, 7z, rar ... recognised, not implemented), 0 (not an archive). Never blocks (FIFOs). */
int arc_detect_file(const char *path);
int arc_type_by_name(const char *name);                /* the type the name's extension says (0: none) - which members Enter opens as nested archives */
/* the index of a source: tar and zip members, or the one member of a ARC_GZ / ARC_ZST (named after path without .gz / .zst) - 0 or the parser's error */
int arc_parse_source(const ArcSource *s, const char *path, ArcIndex *x, ArcParseInfo *info);
typedef intptr_t (*ArcDecodeFn)(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
ArcDecodeFn arc_decoder_of(int type);                                  /* the decompressor of a compressed type (ARC_TGZ, ARC_GZ, ...), NULL for tar and zip */
void *arc_map_file(const char *path, uint64_t *len, int *err);         /* a regular non-empty file mapped read-only (never blocks): the mapping, or NULL with *err = -errno */
int arc_source_adopt(ArcSource *s, int fd, int type, int64_t mtime);   /* the unpacked data in fd (what a worker wrote, from offset 0) becomes the source; fd is closed: 0 or -errno */
/* maps the archive (a .tar.gz / .gz / .tar.zst / .zst is decompressed to an unlinked temp file first): 0, -errno, or -EFBIG past ARC_OPEN_TGZ_MAX. Only regular non-empty files. */
int arc_source_open(ArcSource *s, const char *path, int type);
int arc_source_open_max(ArcSource *s, const char *path, int type, uint64_t max_unpacked);   /* the same with another limit for a .tar.gz (the worker's) */
void arc_source_close(ArcSource *s);
/* An extraction in progress: progress() is called after every chunk written (a negative result stops it and becomes the error), buf != NULL
 * collects the data in memory (at most cap bytes) instead of writing to a descriptor (the target of a symlink member). */
typedef struct ArcXfer {
    intptr_t (*progress)(void *ctx, uint64_t n);
    void *ctx;
    uint8_t *buf;
    size_t cap, len;
    intptr_t sink_err;              /* out: the failure of the write or of progress() - the data was fine, the destination is not */
    const CodecSink *out;           /* when set (and no buf): the bytes go here instead of fd (arc_edit.c streams them into the new archive) */
} ArcXfer;
intptr_t arc_extract_to(const ArcSource *s, const ArcItem *it, int fd, ArcXfer *x);   /* as arc_extract_item; x may be NULL */
/* writes the bytes of a regular member to fd, streaming: -EINVAL (not a plain member / damaged), -ENOKEY / -EKEYREJECTED (no / a wrong password), -EOPNOTSUPP (links, or a
 * compression method that is not implemented), -EBADMSG (CRC-32 or size mismatch), -EFBIG, or the write error; 0 when complete and verified */
/* the packed bytes of a zip member in place, comp_size of them: 0, or -EINVAL when its local header or its data is not there */
intptr_t arc_zip_packed(const ArcSource *s, const ArcItem *it, const uint8_t **p);
intptr_t arc_extract_item(const ArcSource *s, const ArcItem *it, int fd);
/* indexes v->src (already open) and makes v the archive of m's pane: 1, 3 (damaged: what was readable is listed), or 4 / 5 (unreadable / too many members) with v freed */
int arc_vfs_enter(DirModel *m, ArcVfs *v, const char *path);
int arc_vfs_enter_cached(DirModel *m, const char *path, int type);    /* entered from the index cache (a lazy source): 1 / 3, or 0 without a usable cache */

/* The anonymous scratch file an archive is unpacked into (arc_temp.c): in $TMPDIR, the archive's folder or the private /tmp folder, the first with `need` bytes free
 * (the roomiest when none has): the descriptor, or -errno. It has no name (O_TMPFILE, else created and unlinked); the descriptor is close-on-exec. */
intptr_t arc_temp_open(const char *archive, uint64_t need);

/* ---- the open in the background (arc_open_bg.c: the UI's half; arc_open_task.c: the worker's). The UI creates an unlinked temporary file, the forked
 * worker (TASK_OP_ARCOPEN: job->src_dir = the archive, job->count = the descriptor, job->join_dst = the type) unpacks into it with progress and
 * Esc, and arc_enter_finish maps the result and enters the archive. A crash of either process leaves no file behind. ---- */
#define ARC_ENTER_BACKGROUND 7                                         /* arc_enter_begin: start the worker, then arc_enter_finish */
#define ARC_ENTER_LOCKED 9                                             /* an encrypted member: a password is needed */
#define ARC_ENTER_WRONG_KEY 10                                         /* ... and the one given does not fit */
#define ARC_ENTER_NEED_DATA 8                                          /* a member of a lazy archive (index from the cache) lies too far in: arc_materialize_begin */
typedef struct ArcOpening {
    int fd;                                                            /* the temporary file (-1: none) */
    int type;                                                          /* ARC_* of the archive */
    bool keyed;                                                        /* a password is known and has to fit */
    bool stream;                                                       /* indexed while decoding, no temporary file: the index arrives through the cache */
    int64_t mtime;                                                     /* ARC_GZ: the time of the gzip header */
    char dir[PATH_MAX];                                                /* the folder the pane showed */
    char file[PATH_MAX];                                               /* the archive */
} ArcOpening;
/* as arc_enter_model for everything that needs no worker (folders, "..", tar, zip, text, formats not supported); ARC_ENTER_BACKGROUND with o filled for a compressed archive */
int arc_enter_begin(DirModel *m, const FileEntry *ent, ArcOpening *o);
/* the worker's result (0, -ECANCELED, -EFBIG, -ENOSPC ...) -> 1 / 3 entered, 5 too large, 4 not readable, 0 the pane left the folder meanwhile, or the -errno to report; closes o->fd */
int arc_open_code(intptr_t r);                                         /* the error of an open as a code of arc_enter_model: 4, 5, ARC_ENTER_LOCKED, ARC_ENTER_WRONG_KEY */
int arc_enter_finish(DirModel *m, ArcOpening *o, int64_t result);
void arc_opening_abort(ArcOpening *o);                                 /* the worker could not start: close the temporary file */
/* the pane shows a lazy archive: o prepared to unpack it in the worker as arc_enter_begin does (ARC_ENTER_BACKGROUND), 0 when that gives nothing more, or -errno */
int arc_materialize_begin(DirModel *m, ArcOpening *o);
/* the worker's result for arc_materialize_begin: the pane's archive gets the unpacked data (same index and folder) - 1, 0 when the pane shows something else,
 * 4 when the data does not match the index, 5 / 4 / -errno as arc_enter_finish; closes o->fd */
int arc_materialize_finish(DirModel *m, ArcOpening *o, int64_t result);
intptr_t arc_open_decode(const TaskJob *job, TaskShared *shm);          /* the worker's side: unpack job->src_dir into the descriptor job->count; 0 or -errno */
#define ARC_OPEN_KEYED 0x200u                                          /* ... : the encrypted members must come out too (g_secret_ask) */
#define ARC_OPEN_STREAM 0x100u                                         /* TaskJob.join_dst: index while decoding, keep no data (arc_open_index) */
bool arc_open_streams(int type);                                       /* a compressed tar or single file: the kinds the streaming open handles */
/* the worker's streaming open (src/fs/arc_open_index.c): decode the archive at path, index it on the way, store the index in the cache for the UI: 0 or -errno */
intptr_t arc_open_index(const char *path, int type, TaskShared *shm);

const char *arc_vfs_sub(const DirModel *m);   /* the folder of a model in virtual_mode 2 */
const char *arc_vfs_orig(const DirModel *m);  /* the real directory the archive was entered from */
const char *arc_vfs_file(const DirModel *m, bool *nested);   /* the real archive file at the top of the pane's chain; *nested: the pane is inside a member */
int arc_leave_model(DirModel *m);              /* out of every archive to the real folder: the cursor (on the archive file), -1 when not in one */
bool arc_vfs_goto(DirModel *m, const char *sub);   /* show folder sub ("a/b/") of the archive again when it still exists: true when it did */
