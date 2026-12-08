/* include/duop_arc.h - C view of the archive layer (src/fs/archive_*.c): the in-memory .tar / .tar.gz / .zip index and its
 * virtual-folder view in a DirModel. The layouts are the assembler's (pkg_archive.s and pkg_manager.s still use them). */
#pragma once
#include "duop_fs.h"

#define ARC_MAX_FILE 4194304         /* at most 4 MiB of an archive are read */
#define ARC_MAX_ENTRIES 1024
#define ARC_MAX_UNCOMP 67108864      /* 64 MiB: the largest ZIP entry inflated */
#define ARC_TAR 1
#define ARC_TGZ 2
#define ARC_ZIP 3
#define ARC_GZ 4                     /* a single gzip-compressed file (not a tar): one virtual member (arc_source.c) */
#define ARC_TZST 5                   /* a tar compressed with Zstandard (.tar.zst) */
#define ARC_ZST 6                    /* a single Zstandard-compressed file (not a tar): one virtual member */
#define ARC_TXZ 7                    /* a tar compressed with xz (.tar.xz) */
#define ARC_XZ 8                     /* a single xz-compressed file (not a tar): one virtual member */
#define ARC_TBZ 9                    /* a tar compressed with bzip2 (.tar.bz2) */
#define ARC_BZ 10                    /* a single bzip2-compressed file (not a tar): one virtual member */
#define ARC_TLZ 11                   /* a tar compressed with LZMA1 (.tar.lzma, .tlz) */
#define ARC_LZMA 12                  /* a single .lzma file (not a tar): one virtual member */
#define ARC_AR 13                    /* an ar archive: .a, .ar, .deb (members in place, arc_ar.c) */
#define ARC_CPIO 14                  /* a cpio archive: .cpio, an initramfs (members in place, arc_cpio.c) */
#define ARC_CPIOZ 15                 /* a cpio compressed as a whole: .cpio.gz / .xz / .zst / .bz2 / .lzma (unpacked to a temporary file) */
#define ARC_RPM 16                   /* an rpm package: its payload is a compressed cpio (unpacked to a temporary file) */
#define ARC_7Z 18                    /* a 7z archive: .7z (its folders unpacked to a temporary file, arc_7z.c) */
#define ARC_ISO 17                   /* an ISO 9660 disc image: .iso (members in place, arc_iso.c) */
#define ARC_UNSUPPORTED 99           /* arc_detect_file: a known format that is not implemented yet */

typedef struct ArcEntry {            /* 288 bytes */
    char name[256];
    uint64_t off;                    /* tar: data offset; zip: local header offset */
    uint64_t size;                   /* uncompressed */
    uint64_t comp_size;
    uint32_t method;                 /* 0 stored, 8 deflate */
    uint32_t is_dir;
} ArcEntry;
_Static_assert(sizeof(ArcEntry) == 288, "AENT_SIZE of the assembler");

typedef struct ArcCtx {
    uint32_t type;                   /* ARC_TAR / ARC_TGZ / ARC_ZIP */
    uint32_t count;
    uint8_t *raw;                    /* the archive (a .tar.gz already gunzipped) */
    uint64_t raw_len;
    ArcEntry *entries;               /* ARC_MAX_ENTRIES slots */
    char sub[PATH_MAX];              /* the folder shown inside the archive ("" or "a/b/") */
    char orig[PATH_MAX];             /* the real directory the archive was entered from */
    char file[PATH_MAX];             /* the archive file */
} ArcCtx;
_Static_assert(sizeof(ArcCtx) == 32 + 3 * PATH_MAX, "ACTX_SIZE of the assembler");

/* parsing (archive_parse.c): untrusted input, every offset checked without overflow */
int arc_is_archive(const char *name);                          /* by extension: ARC_TAR / ARC_TGZ / ARC_ZIP (also zip-based .docx / .jar / .apk ...), 0 */
bool arc_unsupported_format(const char *name);                 /* a known archive / compression format that is not implemented yet (.xz .bz2 .7z .rar .zst ...) */
void arc_parse_tar(ArcCtx *ctx);
void arc_parse_zip(ArcCtx *ctx);
void *arc_ungzip(const uint8_t *src, uint64_t src_len, uint64_t *out_len);   /* mem_alloc'd data or NULL */

/* the virtual folder (archive_vfs.c on arc_source.c / arc_index.c / arc_tar.c / arc_zip.c: include/duop_arcvfs.h). ArcEntry / ArcCtx and the
 * parsers above are the package manager's (pkg_archive.c) until it moves to the new engine. */
void arc_populate(DirModel *m);                                /* the entries of ctx->sub as a listing */
void arc_free_ctx(DirModel *m);
void arc_nest_cleanup_all(void);                                  /* quitting: the temp files of the nested archives still open */
int arc_nav_up_model(DirModel *m);                             /* -1: not in an archive; else the cursor */
int arc_enter_model(DirModel *m, const FileEntry *ent);        /* 0 not an archive, 1 entered, 2 "..", 3 entered but damaged / incomplete, 4 an archive that cannot be read,
                                                                  5 too large to open here, 6 a format that is not supported yet */
intptr_t arc_extract_entry(DirModel *m, const FileEntry *ent, char *out_tmp_path);   /* the member into a temp file: 0, or -errno (EACCES encrypted, EOPNOTSUPP method, EBADMSG checksum) */

int ds_append_entry(DirModel *m, const char *rel_name, const FileStat *st);   /* dir_search.c */
int ds_append_parent(DirModel *m);
