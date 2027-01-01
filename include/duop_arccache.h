/* include/duop_arccache.h - the persistent index of compressed archives (src/fs/arc_cache.c; docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 9).
 *
 * Opening a .tar.gz / .tar.xz / ... unpacks it into a temporary file to index it. arc_cache_store keeps that index in
 * $XDG_CACHE_HOME/duop/arcidx (else ~/.cache/duop/arcidx, folders 0700, files 0600, replaced atomically): one of ARC_CACHE_SLOTS files chosen by
 * the archive's device and inode, keyed by device, inode, size, mtime (with nanoseconds) and the CRC-32 of the first and last 64 KiB, the whole
 * file under a CRC-32. arc_cache_load turns a matching cache into the index (replayed through arc_idx_add, so it obeys every rule of a fresh parse)
 * and a lazy ArcSource: the packed file mapped, nothing unpacked. A member of a lazy source is decoded on demand from the start of the stream up to
 * its end, allowed only within arc_lazy_budget(type) bytes; past it arc_extract_to says -EFBIG and the caller unpacks the archive for real. */
#pragma once
#include "duop_arcvfs.h"

#define ARC_CACHE_SLOTS 32u
#define ARC_CACHE_MIN (2ull << 20)            /* archives unpacking to less are opened again quickly: not stored */
#define ARC_CACHE_MAX_FILE (256ull << 20)     /* a larger index (~ 2 million members) is not stored */

#define ARC_POINTS_MAX 512u                   /* access points kept per archive (16 MiB of history at most) */

typedef struct ArcCacheKey {                  /* what identifies the state of an archive file */
    uint64_t dev, ino;
    int64_t size, mtime;
    uint32_t nsec, head, tail;                /* head / tail: CRC-32 of the first and the last 64 KiB */
} ArcCacheKey;

extern uint64_t g_arc_lazy_cap;               /* 0: the per-codec budgets; else at most this many bytes decoded for a lazy member (the app sets a quarter of arc_open_max_mb) */
extern uint64_t g_arc_point_step;             /* unpacked bytes between two access points at first (0: 1 MiB); doubled whenever ARC_POINTS_MAX is reached */

/* bytes of the unpacked stream a lazy source may decode in the UI process to reach the end of a member: gzip, xz, lzma, cpio and rpm payloads, 7z 128 MiB,
 * zstd 512 MiB, bzip2 16 MiB (about a second each), capped by g_arc_lazy_cap */
uint64_t arc_lazy_budget(int type);
/* stores the index of the open archive at path (s fully unpacked, x finished): 1 stored, 0 not worth it (not compressed, lazy, below ARC_CACHE_MIN, too many
 * members), or -errno (no cache folder, a write failed: nothing is left behind) */
int arc_cache_store(const char *path, const ArcSource *s, const ArcIndex *x, const ArcParseInfo *info);
/* stores an index of ARC_* type for an archive unpacking to ulen bytes whatever its size (the streaming open hands its index over this way): 1, 0 (too large
 * for a cache file), or -errno */
int arc_cache_put(const char *path, int type, uint64_t ulen, const ArcIndex *x, const ArcParseInfo *info);
/* the cache folder of the archive at path exists and a file can be made there (the streaming open needs it): a probe file is created and removed */
bool arc_cache_writable(const char *path);
/* 1: a cache of the archive at path (of ARC_* type) matched: x holds the finished index (initialised by the caller), info the parse report and s a lazy source
 * (arc_source_close frees it); 0: no usable cache (missing, stale, damaged), s and x untouched; -errno: the archive itself cannot be read */
int arc_cache_load(const char *path, int type, ArcSource *s, ArcIndex *x, ArcParseInfo *info);

/* the archive at path mapped read-only (*map, *len) and its key: 0, or -errno (not a regular non-empty file, cannot be read) */
int arc_cache_key(const char *path, ArcCacheKey *k, void **map, uint64_t *len);
/* the cache file of key k with extension ext (".idx", ".cpt") into out (PATH_MAX); make: create the folders on the way (0700). false without a usable home */
bool arc_cache_path(const ArcCacheKey *k, const char *ext, char *out, bool make);

/* ---- access points (src/fs/arc_points.c): the background open of a .tar.gz / .gz, .tar.xz / .xz, .tar.bz2 / .bz2 and .tar.zst / .zst decodes through arc_points_collect,
 * which keeps an access point every g_arc_point_step unpacked bytes (gzip: the bit position, the output position and its 32 KiB history; xz: a block
 * header and the check id; bzip2: a block magic and the level; zstd: the start of a frame) and stores them beside the index (".cpt", same key, CRC-32 per history and over the
 * table). A lazy source of that archive then decodes a member from the last point before it (gzip_resume / xz_resume / bzip2_resume / zstd_resume) instead of from
 * the start of the stream, so the budget bounds only the member's own size plus one step. A single-block .xz and a .zst of one frame have no points. ---- */
enum { ARC_PTS_GZIP = 1, ARC_PTS_XZ = 2, ARC_PTS_BZIP2 = 3, ARC_PTS_ZSTD = 4 };
int arc_points_codec(int type);                       /* the ARC_PTS_* of an archive type, 0 for one without access points (arc_cache.c) */
#define ARC_POINT_HISTORY 32768u
typedef struct ArcPoints {                            /* the points of a stream while it is decoded */
    ArcPoint *pt;                                     /* ARC_POINTS_MAX entries once the first point comes */
    uint8_t *hist;                                    /* ARC_POINTS_MAX histories of ARC_POINT_HISTORY bytes; NULL when the codec has none */
    uint32_t n;
    uint64_t step, next;
    bool off;                                         /* no memory: decoding goes on without points */
} ArcPoints;
bool arc_points_room(ArcPoints *c, bool history);     /* the two tables; false (and off) without memory */
uint8_t *arc_points_history(const ArcPoints *c, uint32_t i);
void arc_points_free(ArcPoints *c);
/* as the decoder of the stream at src (gzip, xz, bzip2 or zstd: by its magic) with the same arguments and result, the points left in c (the caller frees them in
 * every case). -EINVAL for another kind of stream */
intptr_t arc_points_collect(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res, ArcPoints *c);
void arc_points_store(const char *path, const void *src, uint64_t len, ArcPoints *c);   /* beside the index of the archive at path (packed: src), best effort */
/* both, for the archive at path */
intptr_t arc_points_decode(const char *path, const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
/* the stored points of the archive with key k (of ARC_* type) into the lazy source s (points, npoints, points_fd), when they match and the table is sound
 * (ascending points inside the archive and the unpacked stream, histories inside the file): else s stays as it is (arc_cache.c) */
void arc_points_load(const ArcCacheKey *k, int type, ArcSource *s);

#define ARC_PTS_MAGIC "DUOPACP"
#define ARC_PTS_VERSION 1u
typedef struct ArcPtsHdr {                    /* the head of a ".cpt" file: the ArcPoint table and the histories follow */
    char magic[8];
    uint32_t version, codec;                  /* ARC_PTS_* */
    uint64_t dev, ino;
    int64_t size, mtime;
    uint32_t nsec, head, tail, count;
    uint64_t step;
    uint32_t table_crc, header_crc;           /* the table; the 72 bytes before header_crc */
} ArcPtsHdr;
_Static_assert(sizeof(ArcPtsHdr) == 80, "the points header is 80 bytes");
