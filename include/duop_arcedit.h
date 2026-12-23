/* include/duop_arcedit.h - changing an existing archive (src/fs/arc_edit.c; docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 7).
 *
 * arc_edit deletes, renames or adds members of a .tar, .tar.gz, .tar.zst or .zip by writing the whole archive again into a temporary sibling
 * (arc_pack with an edit hook) and putting it in place of the old one only when it is complete, fsynced, and the old file is still the one
 * that was read (device, inode, size, modification time): the original is never touched before that rename, so a crash or a kill at any point
 * leaves either the old archive or the new one. Members keep their order, names, modes, times and link targets; the data of a zip member
 * is verified and copied as it is packed (its method and size stay), and the comment of a zip stays; owners and extra metadata (PAX records, zip extra fields) are not carried over. The archive keeps its permissions. */
#pragma once
#include "duop_arcpack.h"

#define ARC_EDIT_DELETE 1      /* names: "<folder>\0<entry>\0...": each entry (a folder with everything below it) leaves the archive */
#define ARC_EDIT_RENAME 2      /* names: "<folder>\0<entry>\0", to: its new name inside folder ('/' in it moves the entry below folder) */
#define ARC_EDIT_ADD 3         /* names: "<folder on disk>\0<name>\0...", to: the archive folder they go into ("" or "a/b/") */

typedef struct ArcEditOpts {
    uint32_t op, level;        /* ARC_EDIT_*; the compression level of what is written (0 .. 9, as arc_pack); not of the members a zip already has */
    const char *names;
    uint32_t count;            /* entries after the folder */
    const char *to;
} ArcEditOpts;

typedef struct ArcEditReport {
    uint64_t kept, removed, renamed;   /* members of the old archive written again (renamed ones included), left out, renamed */
    uint64_t dropped;                  /* members with ".." in their names: never written again */
    ArcPackReport pack;                /* the files added (ARC_EDIT_ADD: kept = names the archive already holds, not added) and the output */
} ArcEditReport;

/* 0, or: -EROFS (30) a format that cannot be written (7z, iso, deb, cpio, rpm, a compressed single file, a tar.xz / .bz2 / .lzma), -EBADMSG a damaged
 * archive (it would lose data), -EOPNOTSUPP members that cannot be written back (devices, encrypted or unknown methods), -ENOENT nothing matched,
 * -EEXIST the new name is taken, -EINVAL a bad name, -ELOOP the archive is reached through a symlink, -ESTALE (116) it changed meanwhile,
 * -ECANCELED, or the error of reading or writing. On any error the archive is exactly as it was. */
intptr_t arc_edit(const char *archive, const ArcEditOpts *o, ArcEditReport *r);
