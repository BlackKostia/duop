/* Freestanding harness: frozen asm fuzzy finder (ref_ prefix) next to src/fs/dir_fuzzy*.c and fs_write.c.
 *   score                        stdin lines "<query>\t<candidate>" -> "ref_score ref_mask c_score c_mask" per line
 *   list <ref|c|slow> <root> <cap> <max>   one walker on a tree: "<is_dir> <path>" per item; "cut=0|1" of the C first. slow: in the smallest
 *                                steps, with "steps=<n>" before; the list may only grow and the handle of the folder is closed at the end
 *   write <ref|c> <path>         fs_write_file of stdin into path: prints the return value */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

extern int ref_fuzzy_score(const char *, const char *, uint64_t *);
extern int ref_dir_fuzzy_collect(const char *, char *, int, FuzzyItem *, int);
extern int ref_fs_write_file(const char *, const void *, uint64_t);

static char g_out[1 << 16];
static size_t g_n;
static void flush(void) { (void)os_write(1, g_out, g_n); g_n = 0; }
static void put(const char *s) { while (*s) { if (g_n >= sizeof g_out - 8) flush(); g_out[g_n++] = *s++; } }
static void num(int64_t v)
{
    char t[24];
    if (v < 0) { put("-"); v = -v; }
    t[u64_to_dec((uint64_t)v, t)] = 0;
    put(t);
}

static char *field(char **p)
{
    char *s = *p;
    while (**p && **p != '\t' && **p != '\n') (*p)++;
    if (**p) *(*p)++ = 0;
    return s;
}

static size_t slurp(char *in, size_t cap)
{
    size_t n = 0;
    intptr_t r;
    while (n < cap - 1 && (r = os_read(0, in + n, cap - 1 - n)) > 0) n += (size_t)r;
    in[n] = 0;
    return n;
}

static int dec(const char *s)
{
    int v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v;
}

static int walk(const char *root, char *pool, int cap, FuzzyItem *items, int max, bool slow)
{
    FuzzyWalk *w = fuzzy_walk_new(root, pool, cap, items, max);
    if (!w) return -1;
    int steps = 1, n = 0;
    while (fuzzy_walk_step(w, slow ? 0 : 1000)) {
        if (w->count < n) put("SHRUNK\n");
        n = w->count;
        steps++;
    }
    n = w->count;
    if (w->fd >= 0 || fuzzy_walk_step(w, 1000) || w->count != n) put("NOT ENDED\n");
    if (slow) { put("steps="); num(steps); put("\n"); }
    put("cut="); num(w->cut); put("\n");
    fuzzy_walk_free(w);
    return n;
}

/* one walker alone: "<is_dir> <path>" per item, "cut=<n>" of the C first */
static void list(bool ref, bool slow, const char *root, int cap, int max)
{
    static char pool[1 << 20];
    static FuzzyItem items[20000];
    int n = ref ? ref_dir_fuzzy_collect(root, pool, cap, items, max) : walk(root, pool, cap, items, max, slow);
    for (int i = 0; i < n; i++) { num(items[i].is_dir); put(" "); put(items[i].path); put("\n"); }
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)envp; (void)auxv;
    if (argc < 2) return 2;
    if (!str_cmp(argv[1], "score")) {
        static char in[1 << 23];
        slurp(in, sizeof in);
        for (char *p = in; *p;) {
            char *q = field(&p), *c = field(&p);
            uint64_t ma = 0x1111, mb = 0x2222;
            int a = ref_fuzzy_score(q, c, &ma), b = fuzzy_score(q, c, &mb);
            num(a); put(" "); num((int64_t)(ma & 0x7FFFFFFFFFFFFFFFull)); put(" "); num((int64_t)(ma >> 63)); put(" ");
            num(b); put(" "); num((int64_t)(mb & 0x7FFFFFFFFFFFFFFFull)); put(" "); num((int64_t)(mb >> 63)); put("\n");
            if (a == b && ref_fuzzy_score(q, c, nullptr) != fuzzy_score(q, c, nullptr)) put("NULLMASK MISMATCH\n");
        }
    } else if (!str_cmp(argv[1], "list") && argc >= 6) {
        list(argv[2][0] == 'r', argv[2][0] == 's', argv[3], dec(argv[4]), dec(argv[5]));
    } else if (!str_cmp(argv[1], "write") && argc >= 4) {
        static char in[1 << 22];
        size_t n = slurp(in, sizeof in);
        int r = !str_cmp(argv[2], "ref") ? ref_fs_write_file(argv[3], in, n) : fs_write_file(argv[3], in, n);
        num(r); put("\n");
    }
    flush();
    return 0;
}
