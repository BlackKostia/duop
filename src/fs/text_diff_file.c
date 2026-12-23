/* src/fs/text_diff_file.c - two files for text_diff_run, and its result row by row (freestanding C23). */
#include "duop_diff.h"
#include "duop_oop.h"
#include "duop_pal.h"

#define SNIFF 8192u                                                    /* a NUL in the first bytes: not a text */
#define BLOCK 4096u

static int map_file(const char *path, DiffSide *s)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    if (fd < 0) return (int)fd;
    FileStat st;
    int r = os_fstat((int)fd, &st);
    if (r >= 0) r = (st.mode & S_IFMT) != S_IFREG ? -EINVAL : (uint64_t)st.size > DIFF_MAX_BYTES ? DIFF_TOO_BIG : DIFF_OK;
    if (!r && st.size) {
        s->p = os_mmap_file_ro((int)fd, (size_t)st.size);
        if (s->p) s->len = (uint64_t)st.size;
        else r = -ENOMEM;
    }
    (void)os_close((int)fd);
    return r;
}

/* the first byte that differs; the length of both when none does */
static uint64_t mismatch(const DiffSide *a, const DiffSide *b)
{
    uint64_t n = a->len < b->len ? a->len : b->len, i = 0;
    while (n - i >= BLOCK && !os_mem_cmp_fast(a->p + i, b->p + i, BLOCK)) i += BLOCK;
    while (i < n && a->p[i] == b->p[i]) i++;
    return i;
}

static bool binary(const DiffSide *s)
{
    size_t n = s->len < SNIFF ? (size_t)s->len : SNIFF;
    return n && os_mem_find_byte(s->p, n, 0) < n;
}

void text_diff_close(TextDiff *d)
{
    text_diff_free(d);
    for (int k = 0; k < 2; k++) {
        if (d->s[k].p) os_munmap((void *)(uintptr_t)d->s[k].p, d->s[k].len);
        d->s[k].p = nullptr;
    }
}

int text_diff_open(const char *a, const char *b, TextDiff *d, uint64_t *where)
{
    *d = (TextDiff){};
    int r = map_file(a, &d->s[0]);
    if (!r) r = map_file(b, &d->s[1]);
    if (!r) {
        *where = mismatch(&d->s[0], &d->s[1]);
        if (*where == d->s[0].len && *where == d->s[1].len) r = DIFF_SAME;
        else if (binary(&d->s[0]) || binary(&d->s[1])) r = DIFF_BINARY;
        else r = text_diff_run(d);
    }
    if (r) text_diff_close(d);
    return r;
}

DiffRow text_diff_row(const TextDiff *d, uint64_t r)
{
    uint32_t lo = 0, hi = d->hn;                                       /* hunks before lo start at or before r */
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->h[mid].row <= r) lo = mid + 1;
        else hi = mid;
    }
    if (!lo) return (DiffRow){{(int64_t)r, (int64_t)r}, -1};
    const DiffHunk *h = &d->h[lo - 1];
    uint64_t i = r - h->row, n = h->an > h->bn ? h->an : h->bn;
    if (i < n) return (DiffRow){{i < h->an ? (int64_t)(h->a + i) : -1, i < h->bn ? (int64_t)(h->b + i) : -1}, lo - 1};
    return (DiffRow){{(int64_t)(h->a + h->an + i - n), (int64_t)(h->b + h->bn + i - n)}, -1};
}
