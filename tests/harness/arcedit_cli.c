/* Freestanding harness for arc_edit (src/fs/arc_edit.c over arc_pack). Script on stdin, TAB-separated:
 *   E <archive> <op 1 delete / 2 rename / 3 add> <level> <to or -> <folder> [<entry> ...]
 *      -> "E rc=<r> kept=<n> removed=<n> renamed=<n> dropped=<n> files=<n> dirs=<n> links=<n> existing=<n> skipped=<n>"
 *   S   the next E finds its archive changed just before the rename (its time is moved): it must refuse (-ESTALE) and leave it alone */
#include "script_cli.h"
#include "duop_arcedit.h"
#include "duop_arcpack_int.h"
#include "duop_pal.h"

static int split_tabs(char *line, char **f, int max)
{
    int n = 0;
    while (*line && n < max) {
        f[n++] = line;
        while (*line && *line != '\t') line++;
        if (*line) *line++ = 0;
    }
    return n;
}

static uint64_t num(const char *s)
{
    uint64_t v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (uint64_t)(*s - '0');
    return v;
}

static void touch_it(const char *dst)                                  /* someone else writes the archive meanwhile */
{
    intptr_t fd = os_openat(AT_FDCWD, dst, O_WRONLY | O_CLOEXEC, 0);
    if (fd >= 0) {
        (void)sys_write_all((int)fd, "x", 1);
        (void)os_close((int)fd);
    }
    g_pack_before_commit = nullptr;
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    os_fault_guard_install();
    static char names[1 << 16];
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *f[256];
        int n = split_tabs(line, f, 256);
        if (n >= 1 && f[0][0] == 'S') {
            g_pack_before_commit = touch_it;
            continue;
        }
        if (n < 6 || f[0][0] != 'E') continue;
        size_t k = 0;
        for (int i = 5; i < n; i++) {
            for (const char *p = f[i]; *p; p++) names[k++] = *p;
            names[k++] = 0;
        }
        ArcEditOpts o = {(uint32_t)num(f[2]), (uint32_t)num(f[3]), names, (uint32_t)(n - 6), f[4][0] == '-' && !f[4][1] ? nullptr : f[4]};
        ArcEditReport r;
        intptr_t rc = arc_edit(f[1], &o, &r);
        sc_put("E rc="); sc_num(rc); sc_put(" kept="); sc_num((int64_t)r.kept); sc_put(" removed="); sc_num((int64_t)r.removed);
        sc_put(" renamed="); sc_num((int64_t)r.renamed); sc_put(" dropped="); sc_num((int64_t)r.dropped); sc_put(" files="); sc_num((int64_t)r.pack.files);
        sc_put(" dirs="); sc_num((int64_t)r.pack.dirs); sc_put(" links="); sc_num((int64_t)r.pack.links); sc_put(" existing="); sc_num((int64_t)r.pack.kept);
        sc_put(" skipped="); sc_num((int64_t)r.pack.skipped); sc_put("\n");
        sc_flush();
        g_pack_before_commit = nullptr;
    }
    sc_flush();
    return 0;
}
