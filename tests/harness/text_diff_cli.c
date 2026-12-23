/* Freestanding harness for src/fs/text_diff.c and text_diff_file.c (included below; allocations are counted). Script on stdin:
 *   F <a> <b>  text_diff_open: "F r= where= rows=", then for DIFF_OK the hunks "H a an b bn row" and "R ok" when text_diff_row walks every line of
 *              both files once and in order     O <k>  the k-th allocation from now fails     L  "L <allocations not freed>" */
#include "script_cli.h"
#include "duop_diff.h"
#include "duop_oop.h"

static int64_t g_live, g_fail_in;
static void *fake_alloc(size_t n)
{
    if (g_fail_in > 0 && --g_fail_in == 0) return nullptr;
    void *p = mem_alloc(n);
    if (p) g_live++;
    return p;
}
static void fake_free(void *p)
{
    if (p) g_live--;
    mem_free(p);
}
#define mem_alloc fake_alloc
#define mem_free fake_free
#include TD_SRC
#undef mem_alloc
#undef mem_free
#include TDF_SRC

static void walk(const TextDiff *d)
{
    int64_t next[2] = {0, 0}, last = -1;
    bool ok = true;
    for (uint64_t r = 0; r < d->rows; r++) {
        DiffRow w = text_diff_row(d, r);
        for (int k = 0; k < 2; k++)
            if (w.line[k] >= 0) ok = ok && w.line[k] == next[k]++;
        ok = ok && (w.line[0] >= 0 || w.line[1] >= 0);
        if (w.hunk < 0) {
            ok = ok && w.line[0] >= 0 && w.line[1] >= 0;
            if (!ok) break;
            const DiffSide *a = &d->s[0], *b = &d->s[1];
            uint64_t i = (uint64_t)w.line[0], j = (uint64_t)w.line[1], n = a->off[i + 1] - a->off[i];
            ok = n == b->off[j + 1] - b->off[j] && !os_mem_cmp_fast(a->p + a->off[i], b->p + b->off[j], n);
        } else {
            ok = ok && w.hunk >= last && w.hunk <= last + 1 && d->h[w.hunk].row <= r;
            last = w.hunk;
        }
        if (!ok) break;
    }
    sc_put(ok && next[0] == d->s[0].n && next[1] == d->s[1].n ? "R ok\n" : "R WRONG\n");
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *a = line[0] && line[1] ? line + 2 : line + 1, *b = a;
        while (*b && *b != ' ') b++;
        if (*b) *b++ = 0;
        if (line[0] == 'O') {
            g_fail_in = 0;
            while (*a >= '0' && *a <= '9') g_fail_in = g_fail_in * 10 + (*a++ - '0');
        } else if (line[0] == 'L') {
            sc_put("L "); sc_num(g_live); sc_put("\n");
        } else if (line[0] == 'F') {
            TextDiff d;
            uint64_t where = 0;
            int r = text_diff_open(a, b, &d, &where);
            sc_put("F r="); sc_num(r); sc_put(" where="); sc_num((int64_t)where); sc_put(" rows="); sc_num((int64_t)d.rows); sc_put("\n");
            if (r) continue;
            for (uint32_t i = 0; i < d.hn; i++) {
                const DiffHunk *h = &d.h[i];
                sc_put("H "); sc_num(h->a); sc_put(" "); sc_num(h->an); sc_put(" "); sc_num(h->b); sc_put(" "); sc_num(h->bn); sc_put(" ");
                sc_num((int64_t)h->row); sc_put("\n");
            }
            walk(&d);
            text_diff_close(&d);
        }
    }
    sc_flush();
    return 0;
}
