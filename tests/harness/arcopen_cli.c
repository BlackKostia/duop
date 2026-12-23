/* Freestanding harness for the archive open in the background, the archive limits and the archive preview
 * (src/fs/arc_open_bg.c, arc_open_task.c, arc_limits.c, arc_preview.c on archive_vfs.c / arc_source.c). Script on stdin:
 *   N <dir>            a pane model of dir                  L   the listing           U   arc_nav_up_model
 *   T <open> <mem> <r> arc_limits_set (MiB, MiB, ratio): "T open=<bytes> xz=<bytes> zstd=<bytes> ratio=<n>"
 *   E <name>           arc_enter_model (the synchronous open): "E r=<rc>" and the listing
 *   B <name>           arc_enter_begin on the visible entry: "B r=<rc> fd=<0|1> type=<n>" (the listing when it was not a background open)
 *   W [c]              the worker (arc_open_decode) in this process, "c": the UI asked for a cancel first: "W rc=<rc> done=<bytes> phase=<n> name=<shown>"
 *   D                  swap the temporary file of the open for /dev/full (a write fails with -ENOSPC)
 *   F                  arc_enter_finish with the worker's result: "F r=<rc>" and the listing           A   arc_opening_abort
 *   Y <archive> <need> arc_temp_open (the scratch file of an open; need = bytes it should have room for): "Y fd=<1|-errno> nlink=<n> at=<where it lives>"
 *   S <file>           arc_summary_try (the lines of the Properties dialog): "S r=<0|1> info=<line> facts=<line> comment=<line>"
 *   P <file>           arc_preview_try: "P n=<bytes>", then one "| <line>" per line (bytes \xNN-escaped)   Q <file> <cap>   the same into a buffer of cap bytes */
#include "script_cli.h"
#include "duop_arclimits.h"
#include "duop_arcvfs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_preview.h"
#include "duop_xz.h"
#include "duop_sys.h"
#include "duop_zstd.h"

int git_refresh(DirModel *m) { (void)m; return 0; }
void git_free_ctx(DirModel *m) { m->git_ctx = nullptr; }

static DirModel *g_m;
static ArcOpening g_op;
static int64_t g_result;
static TaskShared g_shm;
static char g_text[1 << 17];

static int sc_split(char *line, char **f, int max)
{
    int n = 0;
    while (*line && n < max) {
        while (*line == ' ') *line++ = 0;
        if (!*line) break;
        f[n++] = line;
        while (*line && *line != ' ') line++;
    }
    return n;
}

static FileEntry *find_visible(const char *name)
{
    intptr_t i = DirModel_find_by_name(g_m, name);
    return i < 0 ? nullptr : DirModel_get_entry(g_m, i);
}

static void put_listing(void)
{
    sc_put(" path="); sc_esc(g_m->path); sc_put(" vm="); sc_num(g_m->virtual_mode); sc_put(" n="); sc_num((int64_t)g_m->count);
    sc_put(" sub="); sc_esc(g_m->arc_ctx ? arc_vfs_sub(g_m) : "-");
    for (uint64_t i = 0; i < g_m->count; i++) {
        const FileEntry *e = &g_m->entries[g_m->order[i]];
        sc_put(" "); sc_esc(g_m->name_pool + e->name_off); sc_put(":"); sc_num(e->flags & (FE_IS_DIR | FE_IS_PARENT)); sc_put(":"); sc_num(e->size);
    }
}

static int64_t run_worker(bool cancel)
{
    TaskJob *job = mem_alloc(sizeof *job + 16);
    if (!job) return -ENOMEM;
    mem_zero(job, sizeof *job + 16);
    job->op = TASK_OP_ARCOPEN;
    job->count = (uint32_t)g_op.fd;
    job->join_dst = (uint32_t)g_op.type;
    (void)str_copy(job->src_dir, g_op.file, PATH_MAX);
    mem_zero(&g_shm, sizeof g_shm);
    if (cancel) g_shm.cancel = 1;
    g_fs_progress = &g_shm;
    int64_t rc = arc_open_decode(job, &g_shm);
    g_fs_progress = nullptr;
    mem_free(job);
    return rc;
}

static void preview(const char *path, int cap)
{
    if (cap > (int)sizeof g_text - 16) cap = (int)sizeof g_text - 16;
    __builtin_memset(g_text + cap, 0x5A, 16);                           /* a guard behind the buffer: the preview must never touch it */
    int n = arc_preview_try(path, g_text, cap);
    bool guard = true;
    for (int i = 0; i < 16; i++) guard = guard && (uint8_t)g_text[cap + i] == 0x5A;
    sc_put("P n="); sc_num(n); sc_put(guard ? " guard=ok" : " guard=BAD");
    if (n > 0) {
        sc_put("\n| ");
        for (int i = 0; i < n; i++) {
            char c[2] = {g_text[i], 0};
            if (c[0] == '\n') sc_put("\n| ");
            else sc_esc(c);
        }
    }
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)auxv;
    os_fault_guard_install();
    g_envp = envp;                                                     /* arc_temp_open reads $TMPDIR */
    g_op.fd = -1;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *f[4];
        int n = sc_split(line, f, 4);
        if (!n) continue;
        switch (f[0][0]) {
        case 'N': if (g_m) Object_free(&g_m->base); g_m = DirModel_new(f[1]); if (g_m) { while (g_m->is_loading) (void)DirModel_step_load(g_m, 0); }
                  sc_put("N"); if (g_m) put_listing(); break;
        case 'T': {
            uint32_t v[3] = {0, 0, 0};
            for (int i = 0; i < 3 && i + 1 < n; i++)
                for (const char *p = f[i + 1]; *p; p++) v[i] = v[i] * 10 + (uint32_t)(*p - '0');
            arc_limits_set(v[0], v[1], v[2]);
            sc_put("T open="); sc_num((int64_t)g_arc_open_max); sc_put(" xz="); sc_num(g_xz_dict_max); sc_put(" zstd="); sc_num((int64_t)g_zstd_window_max);
            sc_put(" ratio="); sc_num((int64_t)g_arc_bomb_ratio);
            break;
        }
        case 'E': { if (!g_m) continue; FileEntry *e = n > 1 ? find_visible(f[1]) : nullptr; if (e) DirModel_ensure_entry_stat(g_m, e);
                    int r = arc_enter_model(g_m, e); sc_put("E r="); sc_num(r); put_listing(); break; }
        case 'D': g_op.fd = (int)os_openat(AT_FDCWD, "/dev/full", O_WRONLY | O_CLOEXEC, 0); sc_put("D fd="); sc_num(g_op.fd >= 0); break;   /* the temp file is full */
        case 'B': {
            if (!g_m) continue;
            FileEntry *e = n > 1 ? find_visible(f[1]) : nullptr;
            if (e) DirModel_ensure_entry_stat(g_m, e);
            int r = arc_enter_begin(g_m, e, &g_op);
            sc_put("B r="); sc_num(r); sc_put(" fd="); sc_num(g_op.fd >= 0); sc_put(" type="); sc_num(g_op.type);
            if (r != ARC_ENTER_BACKGROUND) put_listing();
            break;
        }
        case 'W': g_result = run_worker(n > 1 && f[1][0] == 'c'); sc_put("W rc="); sc_num(g_result); sc_put(" done="); sc_num((int64_t)g_shm.done_bytes);
                  sc_put(" phase="); sc_num(g_shm.phase); sc_put(" name="); sc_esc(g_shm.cur_name); break;
        case 'F': { if (!g_m) continue; int r = arc_enter_finish(g_m, &g_op, g_result); sc_put("F r="); sc_num(r); sc_put(" fd="); sc_num(g_op.fd >= 0); put_listing(); break; }
        case 'A': arc_opening_abort(&g_op); sc_put("A fd="); sc_num(g_op.fd >= 0); break;
        case 'U': { if (!g_m) continue; int r = arc_nav_up_model(g_m); while (g_m->is_loading) (void)DirModel_step_load(g_m, 0);
                    sc_put("U r="); sc_num(r); put_listing(); break; }
        case 'L': if (!g_m) continue; sc_put("L"); put_listing(); break;
        case 'Y': if (n > 2) {
            uint64_t need = 0;
            for (const char *p = f[2]; *p; p++) need = need * 10 + (uint64_t)(*p - '0');
            intptr_t fd = arc_temp_open(f[1], need);
            sc_put("Y fd="); sc_num(fd >= 0 ? 1 : fd);
            if (fd >= 0) {
                char link[PATH_MAX], where[PATH_MAX];
                size_t k = str_copy(link, "/proc/self/fd/", sizeof link);
                (void)u64_to_dec((uint64_t)fd, link + k);
                intptr_t len = os_readlinkat(AT_FDCWD, link, where, sizeof where - 1);
                where[len > 0 ? len : 0] = 0;
                FileStat st = {0};
                (void)os_fstat((int)fd, &st);
                sc_put(" nlink="); sc_num((int64_t)st.nlink); sc_put(" cloexec="); sc_num(os_fcntl((int)fd, 1 /* F_GETFD */, 0) == 1); sc_put(" at="); sc_esc(where);
                (void)os_close((int)fd);
            }
            break;
        } else continue;
        case 'S': if (n > 1) {
            static ArcSummary s;
            int r = arc_summary_try(f[1], &s);
            sc_put("S r="); sc_num(r); sc_put(" info="); sc_esc(r ? s.info : ""); sc_put(" facts="); sc_esc(r ? s.facts : ""); sc_put(" comment="); sc_esc(r ? s.comment : "");
            break;
        } else continue;
        case 'P': if (n > 1) preview(f[1], (int)sizeof g_text); break;
        case 'Q': if (n > 2) { int cap = 0; for (const char *p = f[2]; *p; p++) cap = cap * 10 + (*p - '0'); preview(f[1], cap); } break;
        default: continue;
        }
        sc_put("\n");
        sc_flush();
    }
    if (g_m) Object_free(&g_m->base);
    sc_flush();
    return 0;
}
