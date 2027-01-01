/* src/core/string.c - NUL-terminated string primitives and integer formatting (freestanding C23; replaces string.s). */
#include "duop_string.h"

static inline uint8_t lower(uint8_t c) { return (uint8_t)((uint8_t)(c - 'A') <= 25 ? c + 32 : c); }

size_t str_len(const char *s)
{
    return s ? os_str_len_fast(s) : 0;
}

size_t str_copy(char *dst, const char *src, size_t cap)
{
    if (!cap) return 0;
    size_t i = 0;
    if (src)
        for (size_t max = cap - 1; i < max && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
    return i;
}

size_t str_cat(char *dst, const char *src, size_t cap)
{
    size_t n = str_len(dst);
    if (n >= cap) return n;
    return n + str_copy(dst + n, src, cap - n);
}

int str_cmp(const char *a, const char *b)
{
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    while (*x && *x == *y) { x++; y++; }
    return (int)*x - (int)*y;
}

int str_casecmp(const char *a, const char *b)
{
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    while (lower(*x) == lower(*y)) {
        if (!*x) return 0;
        x++; y++;
    }
    return (int)lower(*x) - (int)lower(*y);
}

/* The letter at s in lower case: ASCII, Latin-1, Cyrillic up to U+045F and the Ukrainian G with upturn. Both cases take the same number of bytes: 2, or 1
 * for everything else, which comes back as it is. */
size_t str_fold(const char *s, uint8_t out[2])
{
    uint8_t c = (uint8_t)s[0], d;
    out[0] = lower(c);
    if ((c != 0xC3 && c != 0xD0 && c != 0xD1 && c != 0xD2) || ((d = (uint8_t)s[1]) & 0xC0) != 0x80) return 1;
    out[1] = d;
    if (c == 0xC3 && d <= 0x9E && d != 0x97) out[1] = (uint8_t)(d + 32);
    if (c == 0xD0 && d < 0xB0) {
        out[0] = d >= 0x90 && d < 0xA0 ? 0xD0 : 0xD1;
        out[1] = (uint8_t)(d < 0x90 ? d + 16 : d < 0xA0 ? d + 32 : d - 32);
    }
    if (c == 0xD2 && d == 0x90) out[1] = 0x91;
    return 2;
}

void str_small(char *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        uint8_t low[2];
        size_t k = i + 1 < n ? str_fold(s + i, low) : 1;
        if (i + 1 == n) low[0] = lower((uint8_t)s[i]);
        for (size_t j = 0; j < k; j++) s[i++] = (char)low[j];
    }
}

/* needle: n bytes that went through str_small. Plain ASCII takes the SIMD scan of the PAL */
int str_contains_small(const char *hay, const char *needle, size_t n)
{
    size_t ascii = 0;
    while (ascii < n && (uint8_t)needle[ascii] < 0x80) ascii++;
    if (ascii == n) return os_str_contains_ci_fast(hay, needle, n);
    for (; *hay; hay++) {
        size_t i = 0;
        uint8_t low[2];
        while (i < n && hay[i]) {
            size_t k = str_fold(hay + i, low);
            if (low[0] != (uint8_t)needle[i] || (k == 2 && (i + 1 == n || low[1] != (uint8_t)needle[i + 1]))) break;
            i += k;
        }
        if (i >= n) return 1;
        if (!hay[i]) return 0;                                         /* shorter than the needle from here on */
    }
    return 0;
}

/* without regard to the case; needles up to 255 bytes, a longer one is compared by its plain nested loop (ASCII only) */
int str_contains_ci(const char *hay, const char *needle)
{
    if (!*needle) return 1;
    char small[256];
    size_t n = str_len(needle);
    if (n < sizeof small) {
        (void)str_copy(small, needle, sizeof small);
        str_small(small, n);
        return str_contains_small(hay, small, n);
    }
    for (; *hay; hay++) {
        size_t j = 0;
        while (needle[j] && hay[j] && lower((uint8_t)hay[j]) == lower((uint8_t)needle[j])) j++;
        if (!needle[j]) return 1;
        if (!hay[j]) return 0;
    }
    return 0;
}

const char *str_chr(const char *s, int ch)
{
    for (;; s++) {
        if ((int)(uint8_t)*s == ch) return s;
        if (!*s) return nullptr;
    }
}

const char *str_rchr(const char *s, int ch)
{
    const char *hit = nullptr;
    for (;; s++) {
        if ((int)(uint8_t)*s == ch) hit = s;
        if (!*s) return hit;
    }
}

int str_starts_with(const char *s, const char *prefix)
{
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

size_t u64_to_dec(uint64_t v, char *buf)
{
    char t[20];
    size_t n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (size_t i = 0; i < n; i++) buf[i] = t[n - 1 - i];
    buf[n] = 0;
    return n;
}

size_t u64_to_hex(uint64_t v, char *buf, int min_digits)
{
    static const char hex[] = "0123456789abcdef";
    char t[32];
    size_t n = 0;
    do { t[n++] = hex[v & 15]; v >>= 4; } while (v);
    if (min_digits > 32) min_digits = 32;       /* the assembly version overran its 32-byte scratch here */
    while ((int)n < min_digits) t[n++] = '0';
    for (size_t i = 0; i < n; i++) buf[i] = t[n - 1 - i];
    buf[n] = 0;
    return n;
}
