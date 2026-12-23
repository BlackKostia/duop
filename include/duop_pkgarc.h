/* include/duop_pkgarc.h - a package archive on the archive engine (src/fs/pkg_unpack.c): any format the archive layer reads. */
#pragma once
#include "duop_arcvfs.h"

typedef struct PkgArc {
    ArcSource src;
    ArcIndex idx;
    ArcParseInfo info;
} PkgArc;

/* The archive at path copied to a private temporary file, hashed on the way (out_sha_hex65: 65 bytes) and indexed; what is unpacked later is
 * what was hashed, whatever happens to path meanwhile. 0, or -errno (-EBADMSG: it ends early) with nothing left open. */
int pkg_arc_open(PkgArc *a, const char *path, char *out_sha_hex65);
void pkg_arc_close(PkgArc *a);
/* every member that would be installed decoded and verified, nothing written: 0, or the first error */
int pkg_arc_check(const PkgArc *a);
/* member it written to dest (0644, replaced): 1; 0 when it is not a file (a folder, a symlink, a device, a ".." name); -errno. A hard link is a copy of its target. */
int pkg_arc_extract(const PkgArc *a, const ArcItem *it, const char *dest);
