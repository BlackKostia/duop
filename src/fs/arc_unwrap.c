/* src/fs/arc_unwrap.c - the codec of a file that wraps another archive, chosen by the first bytes (freestanding C23): the compressed cpio of an rpm payload and a
 * .cpio.gz / .xz / .zst / .bz2 / .lzma. A stream that is not compressed but is a cpio passes through unchanged (an rpm may store its payload as it is). */
#include "duop_arccpio_int.h"
#include "duop_bzip2.h"
#include "duop_inflate.h"
#include "duop_pal.h"
#include "duop_xz.h"
#include "duop_zstd.h"

static intptr_t copy_through(const uint8_t *p, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    uint64_t done = 0;
    intptr_t r = 0;
    while (done < len && !r) {
        uint64_t n = len - done < CODEC_CHUNK ? len - done : CODEC_CHUNK;
        if (n > max_out - done) n = max_out - done;
        if (!n) r = -EFBIG;
        else if ((r = sink->write(sink->ctx, p + done, (size_t)n)) == 0) done += n;
    }
    res->consumed = r ? 0 : len;
    res->produced = done;
    return r;
}

intptr_t arc_unwrap_decode(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    const uint8_t *h = src;
    if (len >= 3 && h[0] == 0x1F && h[1] == 0x8B && h[2] == 8) return gzip_decode(src, len, max_out, sink, res);
    if (len >= 6 && !__builtin_memcmp(h, "\xFD" "7zXZ", 6)) return xz_decode(src, len, max_out, sink, res);
    if (len >= 4 && (!__builtin_memcmp(h, "\x28\xB5\x2F\xFD", 4) || ((h[0] & 0xF0) == 0x50 && h[1] == 0x2A && h[2] == 0x4D && h[3] == 0x18)))
        return zstd_decode(src, len, max_out, sink, res);
    if (len >= 4 && !__builtin_memcmp(h, "BZh", 3) && h[3] >= '1' && h[3] <= '9') return bzip2_decode(src, len, max_out, sink, res);
    if (len >= 4 && !__builtin_memcmp(h, "\x04\x22\x4D\x18", 4)) return -EOPNOTSUPP;                  /* lz4: recognised, not implemented */
    if (lzma_alone_plausible(h, len)) return lzma_alone_decode(src, len, max_out, sink, res);
    CpioHdr c;
    int hr = arc_cpio_header(h, len, &c);
    if (hr == 0 || hr == -EOPNOTSUPP) return copy_through(h, len, max_out, sink, res);                 /* no compression: a cpio as it is */
    return -EINVAL;
}
