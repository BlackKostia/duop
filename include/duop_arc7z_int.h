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
#include "duop_crypto.h"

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
    uint64_t hdr_locked;                /* its length when it was encrypted, else 0 */
} Sz;

/* arc_7z_hdr.c */
uint64_t sz_number(SzCursor *c);
int sz_streams_info(SzCursor *c, Sz *s);                        /* PackInfo, UnpackInfo, SubStreamsInfo up to their kEnd: 0, -EINVAL, -ENOMEM */
int sz_header(SzCursor *c, Sz *s);                              /* a whole Header (after its kHeader byte) */
void sz_free(Sz *s);
uint64_t sz_folder_size(const SzFolder *f);                     /* the size of its unbound out stream (the folder's output) */
/* arc_7z_key.c: the key of the encrypted folders, kept while they have the same one. tick: called with no bytes now and then, to be cancelled */
typedef struct SzKeys {
    Aes aes;
    uint8_t salt[16];
    uint32_t salt_len, cycles;
    bool have;
    uint64_t work_left;                 /* bytes still allowed (secret_work_max) */
    const CodecSink *tick;
} SzKeys;
void sz_keys_init(SzKeys *k, const CodecSink *tick);
void sz_keys_wipe(SzKeys *k);
/* p[0, n) decrypted with coder c, usize bytes of it into sink: 0, -ENOKEY (no password), -EOPNOTSUPP (too much work), -EINVAL, -ENOMEM, the sink's error */
intptr_t sz_decrypt(SzKeys *k, const SzCoder *c, const uint8_t *p, uint64_t n, uint64_t usize, const CodecSink *sink);
intptr_t sz_unlock(const Sz *s, const SzFolder *f, const uint8_t *p, uint64_t n, SzKeys *k);   /* the password against the encrypted folder f: 0, -EKEYREJECTED, as above */
intptr_t sz_key_error(intptr_t r);      /* what looks damaged after decrypting means a wrong password: -EKEYREJECTED */

/* arc_7z.c: the header of the archive, an encoded one decoded first. An encrypted one needs k (its password), or `tail`: where arc_7z_decode left it */
typedef struct SzOpen { SzKeys *k; const uint8_t *tail; uint64_t tail_len; } SzOpen;
int sz_read(const uint8_t *arc, uint64_t len, const SzOpen *o, Sz *s);

/* arc_7z_dec.c: the output of folder f from its pack stream pack[0, pack_len): 0, -EINVAL, -EBADMSG, -EOPNOTSUPP, sz_decrypt's, a sink error */
intptr_t sz_decode_folder(const SzFolder *f, const uint8_t *pack, uint64_t pack_len, const CodecSink *sink, SzKeys *k, uint64_t *produced);
#define SZ_LOCKED 1
int sz_folder_support(const SzFolder *f);                       /* 0, SZ_LOCKED (encrypted, readable with the password), -EOPNOTSUPP (a coder not implemented), -EINVAL */
bool sz_folder_stored(const SzFolder *f);                       /* not packed at all */
