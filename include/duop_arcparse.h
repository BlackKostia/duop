/* include/duop_arcparse.h - the archive format parsers (src/fs/arc_tar.c, src/fs/arc_zip.c; docs/ARCHIVE_TOOLS_PLAN.md, phase 1).
 *
 * The input is untrusted and wholly in memory (an mmap). Every offset and length is compared as "does it fit in what remains" - no
 * sum that could wrap is ever formed - and the parsers only read inside [data, data + len). They fill an ArcIndex (arc_idx_finish is
 * the caller's) and report what they could not use in ArcParseInfo. */
#pragma once
#include "duop_arcidx.h"

typedef struct ArcParseInfo {
    uint32_t damaged;               /* the archive ends early or a header is invalid: what was read before is in the index */
    uint32_t skipped;               /* members that could not be listed (name too long, empty, NUL in the name) */
    uint32_t unsupported;           /* members using a feature that is not implemented (sparse files, multi-disk) */
    uint32_t encrypted;             /* zip members with the encryption flag */
    uint32_t overlap;               /* zip members whose data overlaps an earlier member (a zip bomb): flagged ARC_F_UNSAFE */
    uint64_t end;                   /* tar: offset of the end-of-archive block (or the data length) */
    uint64_t comment_off;           /* zip: the archive comment of the end record, comment_len bytes at data + comment_off */
    uint32_t comment_len, pad;
} ArcParseInfo;

/* a 512-byte block is a valid tar header: the checksum (unsigned or signed sum) matches */
bool arc_tar_checksum_ok(const uint8_t *h);
/* 0, -EINVAL when data is not this kind of archive (the first header / the end record is invalid), -ENOMEM, -EFBIG (too many members) */
int arc_tar_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
/* zip: the end record is searched from the back (an exact comment length wins), ZIP64 and a prefix (self-extractor stub, offsets relative
 * to the zip) are handled, members whose local header is missing are dropped (damaged), a multi-disk archive is -EOPNOTSUPP */
int arc_zip_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
/* ar (.a, .ar, .deb): members in place (off = the data); GNU / BSD long names, symbol tables skipped. 0, -EINVAL when data is no ar (magic or first header),
 * -EOPNOTSUPP for a thin archive, -ENOMEM, -EFBIG */
int arc_ar_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
bool arc_ar_plausible(const uint8_t *h, size_t n);             /* the head of a file is an ar: the magic and, when more follows, a valid first header */
