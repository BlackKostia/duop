/* Freestanding harness for src/ui/viewer_follow.c (included below) on real files and real inotify; the clock is the script's. Script on stdin:
 *   N <path>  a viewer of path, its text mapped (R <path>: read into memory, as /proc is)     K  toggle     P  pause     E  resume     X  stop
 *   J <ms>  the clock goes on     T  tick     W <ms>  "W <what viewer_follow_timeout(ms) gives>"     O <n>  the view's top_off / top_line = n
 *   A <path> <text>  append text and a newline ('_' for none)     U <path> <size>  cut     M <from> <to>  rename     D <path>  unlink     G  the badge
 * After N K P E X T: "S len= total= top= redraw= data=<the last line>"; the calls of viewer_end and input_set_aux_fd are printed */
#include "script_cli.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"

static int64_t g_now = 100000;
static App g_app;
static int g_fd;
int64_t sys_clock_ms(void) { return g_now; }

void viewer_end(ViewerDialog *v)
{
    sc_put("end ");
    v->top_line = v->total_lines ? v->total_lines - 1 : 0;
    v->top_off = v->data_len ? v->data_len - 1 : 0;
}

void input_set_aux_fd(int slot, int fd)
{
    if (fd >= 0) g_fd = fd;
    sc_put("aux"); sc_num(slot); sc_put(fd < 0 ? "- " : "+ ");
}

const char *fs_errno_message(int e) { static char b[32]; b[0] = 'E'; (void)u64_to_dec((uint64_t)-e, b + 1); return b; }
void ScreenBuffer_set_pen(ScreenBuffer *s, uint32_t fg, uint32_t bg, uint32_t at) { (void)s; (void)bg; (void)at; sc_put(fg == 7 ? "warn " : "accent "); }
int ScreenBuffer_draw_text(ScreenBuffer *s, int x, int y, const char *t, int w) { (void)s; sc_num(x); sc_put(","); sc_num(y); sc_put("="); sc_put(t); sc_put(":"); sc_num(w); sc_put(" "); return 0; }

extern const LangStrings lang_en_table;
const LangStrings *i18n_get(void) { return &lang_en_table; }

#include "duop_viewer.h"
void viewer_filter_data(const ViewerDialog *v, bool more) { (void)v; (void)more; }

#include VF_SRC

static void state(const ViewerDialog *v)
{
    static char line[80];
    const uint8_t *d = (const uint8_t *)(uintptr_t)v->data;
    uint64_t e = v->data_len, b;
    if (e && d[e - 1] == '\n') e--;
    for (b = e; b && d[b - 1] != '\n' && e - b < 70; b--) {}
    if (e) mem_copy(line, d + b, e - b);
    line[e - b] = 0;
    sc_put("S len="); sc_num((int64_t)v->data_len); sc_put(" total="); sc_num((int64_t)v->total_lines); sc_put(" top="); sc_num((int64_t)v->top_line);
    sc_put("/"); sc_num((int64_t)v->top_off); sc_put(" redraw="); sc_num(g_app.need_redraw); sc_put(" data="); sc_put(line); sc_put("\n");
    g_app.need_redraw = 0;
}

static ViewerDialog *viewer(const char *path, bool map)
{
    ViewerDialog *v = mem_alloc(sizeof *v);
    if (!v) return nullptr;
    mem_zero(v, sizeof *v);
    v->base.app = (uint64_t)(uintptr_t)&g_app;
    v->base.base.w = 80;
    v->total_lines = ~0ull;
    (void)str_copy((char *)v->path, path, PATH_MAX);
    int fd = (int)os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    FileStat st = {};
    if (fd >= 0 && os_fstat(fd, &st) >= 0 && map && (st.mode & S_IFMT) == S_IFREG && st.size) {
        v->data = (uint64_t)(uintptr_t)os_mmap_file_ro(fd, (size_t)st.size);
        v->data_len = v->map_len = (uint64_t)st.size;
    } else if (!map) {
        v->data = (uint64_t)(uintptr_t) "text\n";
        v->data_len = 5;
    }
    if (map && !v->data) v->data = (uint64_t)(uintptr_t)mem_alloc(1);    /* as the viewer opens an empty file */
    if (fd >= 0) (void)os_close(fd);
    return v;
}

static uint64_t num(const char *s)
{
    uint64_t n = 0;
    while (*s >= '0' && *s <= '9') n = n * 10 + (uint64_t)(*s++ - '0');
    return n;
}

static void append(const char *path, char *text)
{
    int fd = (int)os_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    size_t n = str_len(text);
    if (n && text[n - 1] == '_') n--; else text[n++] = '\n';
    if (os_write(fd, text, n) < 0) sc_put("write failed\n");
    (void)os_close(fd);
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    ViewerDialog *v = nullptr;
    char *script = sc_read_all();
    Theme th = {.accent = 1, .warn_fg = 7};
    for (char *line; (line = sc_next_line(&script));) {
        char *a = line[0] && line[1] ? line + 2 : line + 1, *b = a;
        while (*b && *b != ' ') b++;
        if (*b) *b++ = 0;
        switch (line[0]) {
        case 'N': case 'R': v = viewer(a, line[0] == 'N'); break;
        case 'K': viewer_follow_toggle(v); break;
        case 'P': viewer_follow_pause(v); break;
        case 'E': viewer_follow_resume(v); break;
        case 'X': viewer_follow_stop(v); break;
        case 'T': viewer_follow_tick(); break;
        case 'J': g_now += (int64_t)num(a); continue;
        case 'O': v->top_off = v->top_line = num(a); continue;
        case 'W': sc_put("W "); sc_num(viewer_follow_timeout(a[0] == '-' ? -1 : (int)num(a))); sc_put("\n"); continue;
        case 'A': append(a, b); continue;
        case 'U': { int fd = (int)os_openat(AT_FDCWD, a, O_WRONLY | O_CLOEXEC, 0); if (os_ftruncate(fd, (int64_t)num(b)) < 0) sc_put("cut failed\n"); (void)os_close(fd); continue; }
        case 'M': if (os_renameat2(AT_FDCWD, a, AT_FDCWD, b, 0) < 0) sc_put("rename failed\n"); continue;
        case 'D': (void)os_unlinkat(AT_FDCWD, a, 0); continue;
        case 'G': sc_put("G "); viewer_follow_draw(v, nullptr, &th); sc_put("\n"); continue;
        case 'C': sc_put("C "); sc_num(os_watch_read(g_fd, nullptr, 0)); sc_put("\n"); continue;
        default: continue;
        }
        state(v);
    }
    sc_flush();
    return 0;
}
