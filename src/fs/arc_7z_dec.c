/* src/fs/arc_7z_dec.c - the folders of a .7z archive (freestanding C23): a chain of coders that turns one pack stream into the folder's data.
 *
 * Supported: a linear chain of one codec - Copy, LZMA, LZMA2, Deflate, Deflate64, BZip2 - behind up to three filters - BCJ for x86, PowerPC,
 * IA-64, ARM, ARM-Thumb, SPARC, ARM64 and Delta - which are the filters of xz (xz_filter.c) under other ids. The codec's output goes through
 * the filters (outermost last) to the sink. A folder with an encrypted coder (AES) is -EACCES; BCJ2 (four inputs), PPMd, RISC-V and other
 * coders are -EOPNOTSUPP: the reader shows such files and says why they cannot be opened. Sizes are checked: a codec must produce exactly
 * its unpacked size, the folder exactly its own. */
#include "duop_arc7z_int.h"
#include "duop_bzip2.h"
#include "duop_inflate.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_xz_int.h"

enum : uint64_t {
    ID_COPY = 0x00, ID_LZMA2 = 0x21, ID_LZMA = 0x030101, ID_DEFLATE = 0x040108, ID_DEFLATE64 = 0x040109, ID_BZIP2 = 0x040202,
    ID_DELTA = 0x03, ID_ARM64 = 0x0A, ID_RISCV = 0x0B, ID_BCJ_X86 = 0x03030103, ID_PPC = 0x03030205, ID_IA64 = 0x03030401, ID_ARM = 0x03030501,
    ID_ARMT = 0x03030701, ID_SPARC = 0x03030805, ID_BCJ2 = 0x0303011B, ID_AES = 0x06F10701,
};

typedef struct Chain { uint32_t coder[SZ_MAX_CODERS], n; } Chain;          /* outermost first, the codec last */

/* the xz id of a filter coder, 0 when it is none */
static uint32_t xz_filter_id(uint64_t id)
{
    switch (id) {
    case ID_DELTA: return 0x03;
    case ID_BCJ_X86: return 0x04;
    case ID_PPC: return 0x05;
    case ID_IA64: return 0x06;
    case ID_ARM: return 0x07;
    case ID_ARMT: return 0x08;
    case ID_SPARC: return 0x09;
    case ID_ARM64: return 0x0A;
    case ID_RISCV: return 0x0B;
    default: return 0;
    }
}

static bool is_codec(uint64_t id) { return id == ID_COPY || id == ID_LZMA2 || id == ID_LZMA || id == ID_DEFLATE || id == ID_DEFLATE64 || id == ID_BZIP2; }

/* the coders from the folder's output down to its pack stream; every coder must have one input and one output (coder i: in i, out i) */
static int chain(const SzFolder *f, Chain *ch)
{
    for (uint32_t i = 0; i < f->n_coders; i++) {
        if (f->coders[i].id == ID_AES) return -EACCES;
        if (f->coders[i].n_in != 1 || f->coders[i].n_out != 1) return -EOPNOTSUPP;   /* BCJ2 and other multi-stream coders */
    }
    if (f->n_packed != 1) return -EOPNOTSUPP;
    uint32_t c = f->n_out;
    for (uint32_t o = 0; o < f->n_out && c == f->n_out; o++) {
        bool bound = false;
        for (uint32_t b = 0; b < f->n_binds; b++) bound |= f->bind_out[b] == o;
        if (!bound) c = o;
    }
    ch->n = 0;
    while (c < f->n_coders) {
        if (ch->n == f->n_coders) return -EINVAL;                             /* a cycle */
        ch->coder[ch->n++] = c;
        uint32_t next = f->n_coders;
        for (uint32_t b = 0; b < f->n_binds; b++)
            if (f->bind_in[b] == c) next = f->bind_out[b];
        if (next == f->n_coders) return f->packed[0] == c ? 0 : -EINVAL;      /* the codec: its input is the pack stream */
        c = next;
    }
    return -EINVAL;
}

int sz_folder_support(const SzFolder *f)
{
    Chain ch;
    int r = chain(f, &ch);
    if (r) return r;
    if (!is_codec(f->coders[ch.coder[ch.n - 1]].id)) return -EOPNOTSUPP;
    for (uint32_t i = 0; i + 1 < ch.n; i++) {
        uint32_t x = xz_filter_id(f->coders[ch.coder[i]].id);
        if (!x || x == 0x0B) return -EOPNOTSUPP;                              /* not a filter, or RISC-V (no reference to test against) */
    }
    return ch.n > 4 ? -EOPNOTSUPP : 0;
}

static intptr_t to_filters(void *ctx, const uint8_t *p, size_t n) { return xz_out_write((XzOut *)ctx, p, n); }

static intptr_t copy_out(const uint8_t *p, uint64_t n, const CodecSink *sink, CodecResult *res)
{
    res->consumed = res->produced = 0;
    for (uint64_t done = 0; done < n;) {
        size_t k = n - done < CODEC_CHUNK ? (size_t)(n - done) : CODEC_CHUNK;
        intptr_t r = sink->write(sink->ctx, p + done, k);
        if (r < 0) return r;
        done += k;
        res->produced = done;
    }
    res->consumed = n;
    return 0;
}

static intptr_t codec(const SzCoder *k, uint64_t usize, const uint8_t *p, uint64_t n, const CodecSink *sink, CodecResult *res)
{
    res->consumed = res->produced = 0;
    switch (k->id) {
    case ID_COPY: return n == usize ? copy_out(p, n, sink, res) : -EINVAL;
    case ID_LZMA:
        if (k->props_len != 5) return -EINVAL;
        return lzma1_decode(k->props[0], load_le32(k->props + 1), usize, p, n, usize, sink, res);
    case ID_LZMA2:
        if (k->props_len != 1 || k->props[0] > 40) return -EINVAL;
        return lzma2_raw_decode(k->props[0] == 40 ? 0xFFFFFFFFu : (2u | (k->props[0] & 1u)) << (k->props[0] / 2 + 11), usize, p, n, sink, res);
    case ID_DEFLATE:
    case ID_DEFLATE64: return inflate_stream(p, n, k->id == ID_DEFLATE64 ? INFLATE_DEFLATE64 : 0, usize, sink, res);
    default: return bzip2_decode(p, n, usize, sink, res);
    }
}

static int filters(const SzFolder *f, const Chain *ch, XzFilters **out)
{
    *out = nullptr;
    if (ch->n == 1) return 0;
    XzFilters *x = xzf_new();
    if (!x) return -ENOMEM;
    for (uint32_t i = 0; i + 1 < ch->n; i++) {
        const SzCoder *k = &f->coders[ch->coder[i]];
        int r = xzf_add(x, xz_filter_id(k->id), k->props, k->props_len);
        if (r) {
            xzf_free(x);
            return r;
        }
    }
    *out = x;
    return 0;
}

intptr_t sz_decode_folder(const SzFolder *f, const uint8_t *pack, uint64_t pack_len, uint64_t max_out, const CodecSink *sink, uint64_t *produced)
{
    *produced = 0;
    int r = sz_folder_support(f);
    Chain ch;
    if (r || (r = chain(f, &ch))) return r;
    uint32_t cod = ch.coder[ch.n - 1];
    uint64_t usize = f->out_size[cod], fsize = sz_folder_size(f);
    if (fsize > max_out) return -EFBIG;
    XzOut o = {sink, fsize, 0, 0, nullptr, nullptr, nullptr};
    if ((r = filters(f, &ch, &o.flt))) return r;
    CodecSink mid = {to_filters, &o};
    CodecResult res;
    intptr_t rc = codec(&f->coders[cod], usize, pack, pack_len, &mid, &res);
    if (!rc && res.produced != usize) rc = -EINVAL;
    if (!rc && o.flt) rc = xzf_finish(&o);
    if (!rc && o.produced != fsize) rc = -EINVAL;
    *produced = o.produced;
    xzf_free(o.flt);
    return rc;
}
