/* include/duop_arcparse.h - the archive format parsers (src/fs/arc_tar.c, src/fs/arc_zip.c; docs/ARCHIVE_TOOLS_PLAN.md, phase 1).
 *
 * The input is untrusted and wholly in memory (an mmap). Every offset and length is compared as "does it fit in what remains" - no
 * sum that could wrap is ever formed - and the parsers only read inside [data, data + len). They fill an ArcIndex (arc_idx_finish is
 * the caller's) and report what they could not use in ArcParseInfo. */
#pragma once
#include "duop_arcidx.h"
#include "duop_codec.h"

typedef struct ArcParseInfo {
    uint32_t damaged;               /* the archive ends early or a header is invalid: what was read before is in the index */
    uint32_t skipped;               /* members that could not be listed (name too long, empty, NUL in the name) */
    uint32_t unsupported;           /* members using a feature that is not implemented (sparse files, multi-disk) */
    uint32_t encrypted;             /* zip members with the encryption flag */
    uint32_t overlap;               /* zip members whose data overlaps an earlier member (a zip bomb): flagged ARC_F_UNSAFE */
    uint64_t end;                   /* tar: offset of the end-of-archive block (or the data length) */
    uint64_t comment_off;           /* zip: the archive comment of the end record, comment_len bytes at data + comment_off */
    uint32_t comment_len;
    uint32_t secret;                /* the index holds what only the password gave away: it is not cached */
} ArcParseInfo;

/* a 512-byte block is a valid tar header: the checksum (unsigned or signed sum) matches */
bool arc_tar_checksum_ok(const uint8_t *h);
/* 0, -EINVAL when data is not this kind of archive (the first header / the end record is invalid), -ENOMEM, -EFBIG (too many members) */
int arc_tar_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
#define ARC_OWNER_MAX 256
typedef struct ArcOwner { uint32_t uid, gid; char uname[ARC_OWNER_MAX], gname[ARC_OWNER_MAX]; } ArcOwner;     /* "": the archive names nobody */
void arc_tar_owner(const uint8_t *data, const ArcItem *it, ArcOwner *o);   /* whose the member is; data: the tar that it was indexed from */
/* arc_tar_parse fed in pieces of any size (the background open indexes a compressed tar while decoding it, src/fs/arc_open_index.c): new -> feed* -> end gives
 * the index and report arc_tar_parse would give for the concatenation (payloads of x / g / L / K above 8 MiB, or more than 32 of them before one member, are
 * damage here). feed returns 0 or the error that ends it (-ENOMEM, -EFBIG); end frees the stream and returns 0, -EINVAL (no tar) or that error. */
typedef struct ArcTarStream ArcTarStream;
ArcTarStream *arc_tar_stream_new(ArcIndex *x, ArcParseInfo *info);
int arc_tar_stream_feed(ArcTarStream *t, const uint8_t *p, size_t n);
int arc_tar_stream_end(ArcTarStream *t);
/* zip: the end record is searched from the back (an exact comment length wins), ZIP64 and a prefix (self-extractor stub, offsets relative
 * to the zip) are handled, members whose local header is missing are dropped (damaged), a multi-disk archive is -EOPNOTSUPP */
int arc_zip_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
/* ar (.a, .ar, .deb): members in place (off = the data); GNU / BSD long names, symbol tables skipped. 0, -EINVAL when data is no ar (magic or first header),
 * -EOPNOTSUPP for a thin archive, -ENOMEM, -EFBIG */
int arc_ar_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
bool arc_ar_plausible(const uint8_t *h, size_t n);             /* the head of a file is an ar: the magic and, when more follows, a valid first header */
/* cpio (.cpio, the payload of an rpm, an initramfs): newc / crc, odc and the old binary format; concatenated archives and their zero padding; a hard-link group is
 * one member with the data of its last link. A part behind a trailer that is compressed is counted as unsupported. 0, -EINVAL (the first header is none),
 * -EOPNOTSUPP (stripped rpm payload), -ENOMEM, -EFBIG */
int arc_cpio_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
bool arc_cpio_plausible(const uint8_t *h, size_t n);           /* the head of a file is a cpio archive (a header that parses, a sane first name) */
/* decoders for archives that wrap another: the compression of a whole file (.cpio.gz / .xz / .zst / .bz2 / .lzma) and an rpm (lead, two headers, a compressed cpio) -
 * the cpio comes out through the sink. -EOPNOTSUPP for a codec that is not implemented */
intptr_t arc_unwrap_decode(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
intptr_t arc_rpm_decode(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
bool arc_rpm_plausible(const uint8_t *h, size_t n);            /* the head of a file is an rpm lead */
/* the whiteouts of a container image layer in a tar index (after arc_tar_parse): ".wh.<name>" becomes <name> flagged ARC_F_WHITEOUT | ARC_F_SPECIAL, ".wh..wh..opq" stays. */
void arc_oci_mark(ArcIndex *x);
/* ISO 9660 (.iso): the tree of the primary descriptor with Rock Ridge names / permissions / symlinks when announced, else Joliet, else the plain names; members in place. Iterative, each folder
 * extent is read once. 0, -EINVAL (no primary descriptor, a block size that is none), -ENOMEM, -EFBIG */
int arc_iso_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info);
bool arc_iso_plausible(const uint8_t *vd, size_t n);
/* .7z (arc_7z.c): arc_7z_decode writes every folder that can be decoded, the encrypted ones last (the codec contract; -ENOKEY, -EKEYREJECTED: see there); arc_7z_index builds the members from the
 * header of the archive a[0, alen) over that data; arc_7z_parse maps the archive file for it. 0, -EINVAL, -EBADMSG, -EOPNOTSUPP, -ENOMEM, -EFBIG */
intptr_t arc_7z_decode(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res);
int arc_7z_index(ArcIndex *x, const uint8_t *a, uint64_t alen, const uint8_t *data, uint64_t len, ArcParseInfo *info);
int arc_7z_parse(ArcIndex *x, const uint8_t *data, uint64_t len, const char *path, ArcParseInfo *info);
bool arc_7z_plausible(const uint8_t *h, size_t n);               /* the signature header with a valid CRC */           /* the 8 bytes at offset 32768 begin a primary volume descriptor */
extern uint32_t g_iso_dirs_max;                                 /* the folders one image may have (-EFBIG beyond): 2^21, lowered by tests */
