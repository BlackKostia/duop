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
#define ARC_CACHE_MAX_FILE (32ull << 20)      /* a larger index (~ 300 000 members) is not stored */

extern uint64_t g_arc_lazy_cap;               /* 0: the per-codec budgets; else at most this many bytes decoded for a lazy member (the app sets a quarter of arc_open_max_mb) */

/* bytes of the unpacked stream a lazy source may decode in the UI process to reach the end of a member: gzip, xz, lzma, cpio and rpm payloads, 7z 128 MiB,
 * zstd 512 MiB, bzip2 16 MiB (about a second each), capped by g_arc_lazy_cap */
uint64_t arc_lazy_budget(int type);
/* stores the index of the open archive at path (s fully unpacked, x finished): 1 stored, 0 not worth it (not compressed, lazy, below ARC_CACHE_MIN, too many
 * members), or -errno (no cache folder, a write failed: nothing is left behind) */
int arc_cache_store(const char *path, const ArcSource *s, const ArcIndex *x, const ArcParseInfo *info);
/* 1: a cache of the archive at path (of ARC_* type) matched: x holds the finished index (initialised by the caller), info the parse report and s a lazy source
 * (arc_source_close frees it); 0: no usable cache (missing, stale, damaged), s and x untouched; -errno: the archive itself cannot be read */
int arc_cache_load(const char *path, int type, ArcSource *s, ArcIndex *x, ArcParseInfo *info);
