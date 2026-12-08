/* src/fs/arc_iso_name.c - names and dates of ISO 9660 (freestanding C23): the plain "NAME.EXT;1" form, Joliet's UCS-2 big-endian names and the 7-byte record date. */
#include "duop_arciso_int.h"

/* the end of the name without ";<digits>" (and, for level-1 names, without the dot that ends a name that has no extension) */
static size_t cut_version(const uint8_t *s, size_t n)
{
    size_t i = n;
    while (i && s[i - 1] >= '0' && s[i - 1] <= '9') i--;
    return i && i < n && s[i - 1] == ';' ? i - 1 : n;
}

size_t iso_name_plain(const uint8_t *id, size_t n, char *out, size_t cap)
{
    size_t e = cut_version(id, n);
    if (e && id[e - 1] == '.') e--;
    if (!e || e >= cap) return 0;
    __builtin_memcpy(out, id, e);
    out[e] = 0;
    return e;
}

static size_t put_utf8(uint32_t c, char *o)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 0x3F)); o[2] = (char)(0x80 | (c & 0x3F)); return 3; }
    o[0] = (char)(0xF0 | c >> 18);
    o[1] = (char)(0x80 | (c >> 12 & 0x3F));
    o[2] = (char)(0x80 | (c >> 6 & 0x3F));
    o[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

size_t iso_name_ucs2(const uint8_t *id, size_t n, char *out, size_t cap)
{
    if (n & 1) return 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 2) {
        uint32_t c = (uint32_t)id[i] << 8 | id[i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n && (id[i + 2] & 0xFC) == 0xDC) {            /* a surrogate pair */
            c = 0x10000 + ((c - 0xD800) << 10) + (((uint32_t)id[i + 2] << 8 | id[i + 3]) - 0xDC00);
            i += 2;
        } else if (c >= 0xD800 && c < 0xE000) {
            c = 0xFFFD;                                                                         /* a lone surrogate */
        }
        if (o + 4 >= cap) return 0;
        o += put_utf8(c, out + o);
    }
    size_t e = cut_version((const uint8_t *)out, o);
    if (!e) return 0;
    out[e] = 0;
    return e;
}

/* days since 1970-01-01 of a proleptic Gregorian date (Howard Hinnant's algorithm) */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

int64_t iso_date7(const uint8_t *d)
{
    if (!d[1] || d[1] > 12 || !d[2] || d[2] > 31 || d[3] > 23 || d[4] > 59 || d[5] > 60) return 0;
    int64_t days = days_from_civil(1900 + d[0], d[1], d[2]);
    return days * 86400 + d[3] * 3600 + d[4] * 60 + d[5] - (int64_t)(int8_t)d[6] * 900;      /* the offset from GMT in quarter hours */
}
