/* Differential harness for small src/fs modules against their frozen asm (ref_ prefix). Prints OK or the first mismatch.
 * dir_diff_mark: random DirModels with colliding names, directories, sizes, "..", preset selection flags. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "duop_fs.h"

extern int ref_dir_diff_mark(DirModel *, DirModel *);

/* the models here are whole */
intptr_t DirModel_step_load(DirModel *m, size_t n) { (void)m; (void)n; return 0; }
void DirModel_ensure_all_stats(DirModel *m) { (void)m; }
static int g_no_mem;
void *mem_alloc(size_t n) { return g_no_mem ? NULL : malloc(n); }
void mem_free(void *p) { free(p); }
void mem_zero(void *p, size_t n) { memset(p, 0, n); }

static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 20); }

static void fill(DirModel *m, int n)
{
    static const char *names[] = {"..", "a", "b", "abc", "dir", "x.txt", "X.txt", "long_name_here", "é", "a b", "."};
    memset(m, 0, sizeof *m);
    m->entries = calloc(n + 1, sizeof(FileEntry));
    m->name_pool = calloc(1, 1024);
    uint32_t used = 0;
    for (int i = 0; i < n; i++) {
        const char *nm = names[rnd() % (sizeof names / sizeof *names)];
        size_t l = strlen(nm) + 1;
        memcpy(m->name_pool + used, nm, l);
        FileEntry *e = &m->entries[i];
        e->name_off = used;
        used += (uint32_t)l;
        e->size = rnd() % 4 ? (int64_t)(rnd() % 3) * 100 : (int64_t)rnd() - 100;
        e->flags = (rnd() % 3 == 0 ? FE_IS_DIR : 0) | (rnd() % 2 ? FE_SELECTED : 0) | (rnd() % 5 == 0 ? FE_IS_HIDDEN : 0) | (rnd() % 7 == 0 ? FE_STAT_READY : 0);
    }
    m->raw_count = m->count = (uint64_t)n;                             /* everything is on show */
    m->order = calloc(n + 1, sizeof *m->order);
    for (int i = 0; i < n; i++) m->order[i] = (uint32_t)i;
}

/* search results: what lies in a marked folder loses its own mark, with and without the memory for the index */
static int nested(int no_mem)
{
    /* the last two: the filter hides "h", so the mark below it stays */
    static const struct { const char *name; int dir, mark, want; } rows[] = {
        {"a", 1, 1, 1}, {"a/b", 1, 1, 0}, {"a/b/c", 0, 1, 0}, {"a/x", 0, 0, 0}, {"ab", 0, 1, 1}, {"ab/c", 0, 1, 0}, {"d/e", 1, 0, 0}, {"d/e/f", 0, 1, 1}, {"z", 0, 1, 1}, {"h/i", 0, 1, 1}, {"h", 1, 1, 1}};
    enum { N = sizeof rows / sizeof *rows };
    for (int view = 0; view < 2; view++) {
        DirModel m;
        memset(&m, 0, sizeof m);
        m.virtual_mode = view ? 1 : 0;
        m.entries = calloc(N, sizeof(FileEntry));
        m.name_pool = calloc(1, 256);
        m.raw_count = N;
        m.count = N - 1;
        m.order = calloc(N, sizeof *m.order);
        uint32_t used = 0;
        for (int i = 0; i < N; i++) {
            m.entries[i] = (FileEntry){.name_off = used, .flags = (rows[i].dir ? FE_IS_DIR : 0) | (rows[i].mark ? FE_SELECTED : 0)};
            strcpy(m.name_pool + used, rows[i].name);
            used += (uint32_t)strlen(rows[i].name) + 1;
            m.order[i] = (uint32_t)i;
        }
        g_no_mem = no_mem;
        dm_unmark_nested(&m);
        g_no_mem = 0;
        for (int i = 0; i < N; i++) {
            uint32_t want = (rows[i].dir ? FE_IS_DIR : 0) | ((view ? rows[i].want : rows[i].mark) ? FE_SELECTED : 0);
            if (m.entries[i].flags != want) { printf("dm_unmark_nested: %s has flags %x, not %x (view %d, no_mem %d)\n", rows[i].name, m.entries[i].flags, want, view, no_mem); return 1; }
        }
        free(m.entries); free(m.name_pool); free(m.order);
    }
    return 0;
}

int main(void)
{
    if (nested(0) || nested(1)) return 1;
    puts("OK dm_unmark_nested: marks below a marked folder go, in lists only");
    for (int it = 0; it < 200000; it++) {
        DirModel a, b, o;
        int n = (int)(rnd() % 12), k = (int)(rnd() % 12);
        fill(&a, n);
        fill(&o, k);
        b = a;
        b.entries = malloc((size_t)(n + 1) * sizeof(FileEntry));
        memcpy(b.entries, a.entries, (size_t)(n + 1) * sizeof(FileEntry));
        g_no_mem = it % 7 == 0;
        DirModel *oth = it % 97 == 0 ? NULL : &o, *act = it % 89 == 0 ? NULL : &a;
        int ra = ref_dir_diff_mark(act, oth), rb = dir_diff_mark(act ? &b : NULL, oth);
        g_no_mem = 0;
        if (ra != rb || (act && memcmp(a.entries, b.entries, (size_t)n * sizeof(FileEntry)))) { printf("dir_diff_mark differs (iter %d: %d vs %d)\n", it, ra, rb); return 1; }
        free(a.order); free(o.order); free(a.entries); free(a.name_pool); free(b.entries); free(o.entries); free(o.name_pool);
    }
    puts("OK dir_diff_mark: 200000 random model pairs identical");
    return 0;
}
