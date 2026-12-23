/* Freestanding harness for src/fs/drop_stack.c and drop_stack_pane.c (included below; the allocations of the list are counted). Script on stdin:
 *   A <path>  "A <r>"     R <path>  "R <0|1>"     H <path>  "H <0|1>"     N  "N <count>"     G  every path in order, "G <path>"     C  clear
 *   M <from> <to>  rename     V <path>  leaving     S  settle     F <k>  the k-th allocation from now fails     L  "L <allocations not freed>"
 *   Q <n>  adds /q/0 .. /q/<n-1>: "Q <the sum of the results>"
 *   D <dir>  a fresh model of dir     P [<filter>]  the stack in it: "P r= mode= count= dirs= files= bytes= ino= path=", then every row "- <flags> <mode> <width> <full path>"
 *   X  DirModel_reload of it: "X mode= count="     Y <dir>  DirModel_chdir: "Y r= mode= count=" */
#include "script_cli.h"
#include "duop_oop.h"
#include "duop_stack.h"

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
#include DS_SRC
#undef mem_alloc
#undef mem_free
#include DSP_SRC

static uint64_t num(const char *s)
{
    uint64_t v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (uint64_t)(*s - '0');
    return v;
}

static void kv(const char *k, int64_t v) { sc_put(k); sc_num(v); }

static void show(DirModel *m, const char *filter)
{
    static char full[PATH_MAX];
    (void)str_copy(m->filter, filter, FILTER_MAX);
    int r = drop_stack_populate(m);
    kv("P r=", r); kv(" mode=", m->virtual_mode); kv(" count=", (int64_t)m->count); kv(" dirs=", m->dir_count); kv(" files=", m->file_count);
    kv(" bytes=", (int64_t)m->total_bytes); kv(" ino=", (int64_t)m->dir_ino); sc_put(" path="); sc_put(m->path); sc_put("\n");
    for (uint64_t i = 0; i < m->count; i++) {
        const FileEntry *e = DirModel_get_entry(m, (intptr_t)i);
        (void)entry_full_path(full, m, e);
        kv("- ", e->flags); kv(" ", e->mode); kv(" ", e->disp_width); sc_put(" "); sc_put(full); sc_put("\n");
    }
}

static int64_t add_many(uint64_t n)
{
    int64_t sum = 0;
    for (uint64_t i = 0; i < n; i++) {
        char p[40] = "/q/";
        (void)u64_to_dec(i, p + 3);
        sum += drop_stack_add(p);
    }
    return sum;
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)auxv;
    DirModel_init_env(envp);
    DirModel *m = nullptr;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *a = line[0] && line[1] ? line + 2 : line + 1, *b = a;
        while (*b && *b != ' ') b++;
        if (*b) *b++ = 0;
        switch (line[0]) {
        case 'A': kv("A ", drop_stack_add(a)); break;
        case 'R': kv("R ", drop_stack_remove(a)); break;
        case 'H': kv("H ", drop_stack_has(a)); break;
        case 'N': kv("N ", drop_stack_count()); break;
        case 'L': kv("L ", g_live); break;
        case 'G':
            for (uint32_t i = 0; drop_stack_get(i); i++) { sc_put("G "); sc_put(drop_stack_get(i)); sc_put("\n"); }
            continue;
        case 'C': drop_stack_clear(); continue;
        case 'M': drop_stack_rename(a, b); continue;
        case 'V': drop_stack_leaving(a); continue;
        case 'S': drop_stack_settle(); continue;
        case 'F': g_fail_in = (int64_t)num(a); continue;
        case 'Q': kv("Q ", add_many(num(a))); break;
        case 'D': m = DirModel_new(a); continue;
        case 'P': show(m, a); continue;
        case 'X': (void)DirModel_reload(m); kv("X mode=", m->virtual_mode); kv(" count=", (int64_t)m->count); break;
        case 'Y': kv("Y r=", DirModel_chdir(m, a)); kv(" mode=", m->virtual_mode); kv(" count=", (int64_t)m->count); break;
        default: continue;
        }
        sc_put("\n");
    }
    sc_flush();
    return 0;
}
