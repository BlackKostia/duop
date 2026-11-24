/* src/fs/arc_rpm.c - an rpm package as a decoder of its payload (freestanding C23): a 96-byte lead, the signature header (padded to 8 bytes), the header and then a
 * cpio archive compressed with gzip, bzip2, xz, lzma or zstd (or not at all). The decoder hands the cpio to arc_cpio_parse. The headers are never interpreted
 * beyond their size: 16 bytes + 16 per index entry + the data store, bounds as rpm itself enforces (65535 entries, 256 MiB of data). Untrusted input:
 * every size is compared with what remains. */
#include "duop_arcparse.h"
#include "duop_pal.h"
#include "duop_string.h"

#define RPM_LEAD 96u

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

bool arc_rpm_plausible(const uint8_t *h, size_t n)
{
    return n >= RPM_LEAD && h[0] == 0xED && h[1] == 0xAB && h[2] == 0xEE && h[3] == 0xDB && (h[4] == 3 || h[4] == 4) && h[7] <= 1 && h[78] == 0 && h[79] == 5;
}

/* the size of the header structure at off (magic, index entries, data store); false when it is none. The size may reach past the end of the file: the caller compares it */
static bool header_size(const uint8_t *d, uint64_t len, uint64_t off, uint64_t *size)
{
    if (off > len || len - off < 16) return false;
    const uint8_t *h = d + off;
    if (h[0] != 0x8E || h[1] != 0xAD || h[2] != 0xE8 || h[3] != 0x01) return false;
    uint64_t entries = be32(h + 8), data = be32(h + 12);
    if (entries > 0xFFFF || data > (256u << 20)) return false;
    *size = 16 + 16 * entries + data;
    return true;
}

/* where the payload starts: 0, or -EINVAL when the file is no rpm or ends inside a header */
static intptr_t payload_offset(const uint8_t *d, uint64_t len, uint64_t *off)
{
    uint64_t sig, hdr;
    if (!arc_rpm_plausible(d, len < RPM_LEAD ? len : RPM_LEAD) || len < RPM_LEAD) return -EINVAL;
    if (!header_size(d, len, RPM_LEAD, &sig)) return -EINVAL;
    uint64_t at = RPM_LEAD + sig;
    at = (at + 7) & ~(uint64_t)7;                                              /* the signature header is padded to 8 bytes */
    if (!header_size(d, len, at, &hdr)) return -EINVAL;
    *off = at + hdr;                                                           /* at most 2 * (16 + 16 * 65535 + 256 MiB) + 96 + 7: no wrap */
    return *off < len ? 0 : -EINVAL;                                           /* a header that ends the file leaves no payload */
}

intptr_t arc_rpm_decode(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    uint64_t off;
    intptr_t r = payload_offset(src, len, &off);
    if (r) return r;
    r = arc_unwrap_decode((const uint8_t *)src + off, len - off, max_out, sink, res);
    if (r == 0) res->consumed += off;
    return r;
}
