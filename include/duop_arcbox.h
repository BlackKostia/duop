/* include/duop_arcbox.h - the parsers and decoders of an archive in a process without rights (src/fs/arc_job.c, arc_box.c on isolate.c).
 *
 * arc_job: one child unpacks a packed archive into a descriptor and / or reads its index, and ends. arc_box: one child stays for as long as members of
 * the same archive are read and decodes what it is asked for. This side only copies bytes, checks numbers and adds the members to the index again.
 * In a process that is isolated already nothing here is called: the callers decode in place. */
#pragma once
#include "duop_arccache.h"
#include "duop_isolate.h"

typedef struct ArcJob {
    const char *path;                       /* the archive (a 7z is read again for its index) */
    int type;                               /* ARC_* */
    ArcDecodeFn decode;                     /* not NULL: m[0, len) is unpacked, into fd (-1: nowhere) */
    const void *m;
    uint64_t len, max;
    int fd;
    bool points;                            /* keep and store the access points of the stream */
    const ArcSource *src;                   /* decode NULL: the source the index is read from */
    ArcIndex *x;                            /* not NULL: the index wanted (the caller finishes it) and its report */
    ArcParseInfo *info;
    TaskShared *shm;                        /* not NULL: done_bytes follows what is unpacked */
    uint64_t produced;                      /* out: the unpacked bytes */
} ArcJob;
/* 0, -ECANCELED (the page of the task says so), -EIO (the child died) or the error of the decoder, the parser or the descriptor */
intptr_t arc_job_run(ArcJob *j);

/* arc_extract_to for a member that has to be decoded */
intptr_t arc_box_extract(const ArcSource *s, const ArcItem *it, int fd, ArcXfer *x);
intptr_t arc_box_password(const ArcSource *s, const ArcItem *it);           /* the password against one encrypted zip member: as zip_lock_open */
bool arc_box_owner(const ArcSource *s, const ArcItem *it, ArcOwner *o);     /* arc_tar_owner; false: the child died */
void arc_box_end(const ArcSource *s);                                       /* the child of s goes (NULL: whoever's it is) */

/* what the child runs (arc_source.c, arc_extract.c) */
int arc_parse_here(const ArcSource *s, const char *path, ArcIndex *x, ArcParseInfo *info);
intptr_t arc_extract_here(const ArcSource *s, const ArcItem *it, int fd, ArcXfer *x);
intptr_t arc_xfer_put(ArcXfer *x, int fd, const uint8_t *buf, size_t len);  /* bytes of a member to where x says: 0 or -errno */
