/* include/duop_arc7z_int.h - the pieces of the .7z reader (src/fs/arc_7z.c, arc_7z_hdr.c, arc_7z_dec.c). Internal to it.
 *
 * A 7z archive: a 32-byte signature header pointing at the "next header" at the end, which is either the header itself or a small folder
 * (usually LZMA) that decodes to it. The header lists pack streams (the compressed bytes after the signature header), folders (a coder chain
 * turning pack streams into one unpacked stream: LZMA, LZMA2, Copy, Deflate, BZip2 behind BCJ / Delta filters), the files each folder holds
 * one after the other (substreams) and the files' names, times and attributes. Everything is untrusted: counts are bounded, every read is
 * checked against the buffer. */
#pragma once
#include "duop_arcparse.h"
#include "duop_codec.h"

#define SZ_MAX_FILES (1u << 22)
#define SZ_MAX_FOLDERS (1u << 20)
#define SZ_MAX_CODERS 8                 /* coders of one folder */
#define SZ_MAX_STREAMS 16               /* in / out streams of one folder */
#define SZ_MAX_PACK (1u << 21)
#define SZ_HEADER_MAX (256u << 20)      /* the largest (decoded) header */

typedef struct SzCursor { const uint8_t *p; size_t n, pos; bool bad; } SzCursor;

typedef struct SzCoder {
    uint64_t id;                        /* the method id, its bytes big-endian (0x21 LZMA2, 0x030101 LZMA, 0x03030103 BCJ x86 ...) */
    uint32_t n_in, n_out;
    const uint8_t *props;
    uint32_t props_len;
} SzCoder;

typedef struct SzFolder {
    SzCoder coders[SZ_MAX_CODERS];
    uint32_t n_coders, n_in, n_out;     /* the totals of in / out streams over the coders */
    uint32_t bind_in[SZ_MAX_STREAMS], bind_out[SZ_MAX_STREAMS], n_binds;
    uint32_t packed[SZ_MAX_STREAMS], n_packed;   /* the in streams fed by pack streams */
    uint64_t out_size[SZ_MAX_STREAMS];  /* the unpacked size of every out stream */
    uint32_t first_pack;                /* its first pack stream (PackInfo order) */
    uint32_t n_sub;                     /* the files (substreams) it holds */
    uint32_t crc;
    bool has_crc;
} SzFolder;

typedef struct SzFile {
    uint32_t name;                      /* offset into Sz.names (UTF-8, NUL-terminated) */
    uint64_t size, mtime_ft;            /* FILETIME: 100 ns since 1601 */
    uint32_t attrib, crc;
    bool dir, empty, anti, has_mtime, has_attrib, has_crc;
    bool stream;                        /* it has data: the next substream (folder by folder) */
} SzFile;

typedef struct Sz {
    uint64_t pack_pos;                  /* the pack streams start 32 + pack_pos bytes into the archive */
    uint64_t *pack_size;
    uint32_t n_pack;
    SzFolder *folders;
    uint32_t n_folders;
    uint64_t *sub_size;                 /* the size of every substream, folder by folder */
    uint32_t *sub_crc;
    uint8_t *sub_has_crc;
    uint32_t n_sub;
    SzFile *files;
    uint32_t n_files;
    char *names;
    size_t names_len;
    uint8_t *hdr;                       /* a decoded (kEncodedHeader) header: coder properties point into it */
} Sz;

/* arc_7z_hdr.c */
uint64_t sz_number(SzCursor *c);
int sz_streams_info(SzCursor *c, Sz *s);                        /* PackInfo, UnpackInfo, SubStreamsInfo up to their kEnd: 0, -EINVAL, -ENOMEM */
int sz_header(SzCursor *c, Sz *s);                              /* a whole Header (after its kHeader byte) */
void sz_free(Sz *s);
uint64_t sz_folder_size(const SzFolder *f);                     /* the size of its unbound out stream (the folder's output) */
int sz_read(const uint8_t *arc, uint64_t len, Sz *s);           /* arc_7z.c: the header of the archive (an encoded one decoded first) */
/* arc_7z_dec.c: the output of folder f from its pack stream pack[0, pack_len): 0, -EINVAL, -EBADMSG, -EFBIG, -EOPNOTSUPP, -EACCES, a sink error */
intptr_t sz_decode_folder(const SzFolder *f, const uint8_t *pack, uint64_t pack_len, uint64_t max_out, const CodecSink *sink, uint64_t *produced);
int sz_folder_support(const SzFolder *f);                       /* 0, -EOPNOTSUPP (a coder not implemented), -EACCES (encrypted) */
