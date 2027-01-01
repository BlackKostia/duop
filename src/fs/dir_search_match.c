/* src/fs/dir_search_match.c - glob / substring name matching and file content grep (freestanding C23; replaces
 * dir_search_match.s). */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define SEARCH_GREP_SZ 32768

/* the bytes of the letter at s, for '?' and '*' */
static size_t letter_len(const char *s)
{
    size_t n = 1;
    while (((uint8_t)s[n] & 0xC0) == 0x80) n++;
    return n;
}

/* the bytes that the same letter takes at a and b, 0 when they differ */
static size_t same_letter(const char *a, const char *b)
{
    uint8_t x[2], y[2];
    size_t n = str_fold(a, x);
    return n == str_fold(b, y) && x[0] == y[0] && (n == 1 || x[1] == y[1]) ? n : 0;
}

/* Case-insensitive glob with '*' and '?'; backtracks to the last '*' only. */
int ds_glob_ci(const char *str, const char *pat)
{
    const char *star_pat = nullptr, *star_str = nullptr;
    for (;;) {
        if (*pat == '*') {
            star_pat = ++pat;
            star_str = str;
            continue;
        }
        if (!*str) break;
        if (*pat == '?') { str += letter_len(str); pat++; continue; }
        size_t n = same_letter(str, pat);
        if (n) { str += n; pat += n; continue; }
        if (!star_pat) return 0;
        str = star_str += letter_len(star_str);
        pat = star_pat;
    }
    while (*pat == '*') pat++;
    return *pat == 0;
}

int ds_match_mask(const char *name, const char *mask, int has_glob)
{
    if (!mask || !*mask) return 1;
    return has_glob ? ds_glob_ci(name, mask) : str_contains_ci(name, mask);
}

static bool in_buf(const char *buf, size_t len, const char *pat, size_t n)
{
    for (size_t i = 0; i + n <= len; i++) {
        i += os_mem_find_byte(buf + i, len - n + 1 - i, (uint8_t)pat[0]);
        if (i + n > len) return false;
        if (!os_mem_cmp_fast(buf + i, pat, n)) return true;
    }
    return false;
}

/* The file is read in 32 KiB windows, whatever its bytes are; the last pat_len - 1 bytes are carried over so a match may straddle windows. */
int ds_grep_file(int dirfd, const char *name, const char *pat, size_t pat_len, char *buf)
{
    char small[256];
    if (!pat_len) return 1;
    if (!buf || pat_len >= sizeof small) return 0;
    mem_copy(small, pat, pat_len);
    str_small(small, pat_len);
    intptr_t fd = os_openat(dirfd, name, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);          /* some files of /proc and /sys would wait for news */
    if (os_is_err(fd)) return 0;
    int found = 0;
    size_t carry = 0;
    while (!found && !ds_poll(-1)) {
        intptr_t n = sys_read_retry((int)fd, buf + carry, SEARCH_GREP_SZ - carry);
        if (n <= 0) break;
        size_t len = carry + (size_t)n;
        str_small(buf, len);
        found = in_buf(buf, len, small, pat_len);
        carry = pat_len - 1 > len ? len : pat_len - 1;
        for (size_t i = 0; i < carry; i++) buf[i] = buf[len - carry + i];
    }
    os_close((int)fd);
    return found;
}
