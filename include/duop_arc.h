/* include/duop_arc.h - C view of the archive layer (src/fs/arc_*.c, archive_vfs.c): the archive kinds and the archive as a virtual folder
 * of a DirModel. The engine itself is include/duop_arcvfs.h. */
#pragma once
#include "duop_fs.h"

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

/* by name (arc_detect.c) */
int arc_is_archive(const char *name);                          /* by extension: ARC_TAR / ARC_TGZ / ARC_ZIP (also zip-based .docx / .jar / .apk ...), 0 */
bool arc_unsupported_format(const char *name);                 /* a known archive / compression format that is not implemented yet (.xz .bz2 .7z .rar .zst ...) */

/* the virtual folder (archive_vfs.c on arc_source.c / arc_index.c / arc_tar.c / arc_zip.c: include/duop_arcvfs.h) */
void arc_populate(DirModel *m);                                /* the entries of ctx->sub as a listing */
void arc_free_ctx(DirModel *m);
void arc_nest_forget(void);                                       /* they belong to another process now (app_keep.c) */
void arc_nest_cleanup_all(void);                                  /* quitting: the temp files of the nested archives still open */
int arc_nav_up_model(DirModel *m);                             /* -1: not in an archive; else the cursor */
int arc_enter_model(DirModel *m, const FileEntry *ent);        /* 0 not an archive, 1 entered, 2 "..", 3 entered but damaged / incomplete, 4 an archive that cannot be read,
                                                                  5 too large to open here, 6 a format that is not supported yet */
intptr_t arc_extract_entry(DirModel *m, const FileEntry *ent, char *out_tmp_path);   /* the member into a temp file: 0, or -errno (ENOKEY, EKEYREJECTED encrypted, EOPNOTSUPP method, EBADMSG checksum) */

int ds_append_entry(DirModel *m, const char *rel_name, const FileStat *st);   /* dir_search.c */
int ds_append_parent(DirModel *m);
