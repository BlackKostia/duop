/* src/fs/arc_cpio_hdr.c - the member headers of the cpio parser (freestanding C23): "newc" / "crc" (070701 / 070702), "odc" (070707) and the old binary format
 * (0o070707 as a 16-bit word, either byte order). All numbers are validated: a digit that is none makes the header invalid, never a guess. */
#include "duop_arccpio_int.h"
#include "duop_oop.h"
#include "duop_pal.h"

/* n digits of base 16 or 8 */
static bool digits(const uint8_t *p, unsigned n, unsigned base, uint64_t *out)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned c = p[i], d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return false;
        if (d >= base) return false;
        v = v * base + d;
    }
    *out = v;
    return true;
}

static int newc_header(const uint8_t *h, CpioHdr *c)
{
    uint64_t f[13];
    for (unsigned i = 0; i < 13; i++)
        if (!digits(h + 6 + 8 * i, 8, 16, &f[i])) return -EINVAL;
    *c = (CpioHdr){110, 4, (uint32_t)f[1], (uint32_t)f[4], (int64_t)f[5], f[0], f[7] << 32 | f[8], f[11], f[6]};
    return 0;
}

static int odc_header(const uint8_t *h, CpioHdr *c)
{
    uint64_t dev, ino, mode, nlink, mtime, namesize, filesize, skip;
    if (!digits(h + 6, 6, 8, &dev) || !digits(h + 12, 6, 8, &ino) || !digits(h + 18, 6, 8, &mode) || !digits(h + 24, 6, 8, &skip) || !digits(h + 30, 6, 8, &skip) ||
        !digits(h + 36, 6, 8, &nlink) || !digits(h + 42, 6, 8, &skip) || !digits(h + 48, 11, 8, &mtime) || !digits(h + 59, 6, 8, &namesize) || !digits(h + 65, 11, 8, &filesize))
        return -EINVAL;
    *c = (CpioHdr){76, 1, (uint32_t)mode, (uint32_t)nlink, (int64_t)mtime, ino, dev, namesize, filesize};
    return 0;
}

/* the old binary header: 13 words of 16 bits, mtime and filesize in two words each, the high one first */
static int bin_header(const uint8_t *h, bool big, CpioHdr *c)
{
    uint32_t w[13];
    for (unsigned i = 0; i < 13; i++) w[i] = big ? (uint32_t)h[2 * i] << 8 | h[2 * i + 1] : (uint32_t)h[2 * i + 1] << 8 | h[2 * i];
    *c = (CpioHdr){26, 2, w[3], w[6], (int64_t)((uint64_t)w[8] << 16 | w[9]), w[2], w[1], w[10], (uint64_t)w[11] << 16 | w[12]};
    return 0;
}

int arc_cpio_header(const uint8_t *h, uint64_t avail, CpioHdr *c)
{
    if (avail >= 110 && !__builtin_memcmp(h, "07070", 5) && (h[5] == '1' || h[5] == '2')) return newc_header(h, c);
    if (avail >= 110 && !__builtin_memcmp(h, "07070X", 6)) return -EOPNOTSUPP;
    if (avail >= 76 && !__builtin_memcmp(h, "070707", 6)) return odc_header(h, c);
    if (avail >= 26 && ((h[0] == 0x71 && h[1] == 0xC7) || (h[0] == 0xC7 && h[1] == 0x71))   /* 0o070707 as a word: C7 71 little-endian, 71 C7 big-endian */) return bin_header(h, h[0] == 0x71, c);
    return -EINVAL;
}

/* the head of a file is a cpio archive: a header that parses, a type that exists and a first name that is text. The two-byte binary magic needs all of this to
 * stand against random data. */
bool arc_cpio_plausible(const uint8_t *h, size_t n)
{
    CpioHdr c;
    if (arc_cpio_header(h, n, &c) != 0) return false;
    uint32_t type = c.mode & 0170000;
    bool trailer = c.namesize == 11 && c.mode == 0;                              /* an archive of no members: only "TRAILER!!!" */
    if (!trailer && type != 0100000 && type != 040000 && type != 0120000 && type != 020000 && type != 060000 && type != 010000 && type != 0140000) return false;
    if (c.namesize < 1 || c.namesize > 4096 || c.hdr + c.namesize > n) return false;
    for (uint64_t i = 0; i + 1 < c.namesize; i++)
        if (h[c.hdr + i] < 0x20 || h[c.hdr + i] == 0x7F) return false;
    return h[c.hdr + c.namesize - 1] == 0;
}
