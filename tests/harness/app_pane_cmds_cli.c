/* tests/harness/app_pane_cmds_cli.c - behavioural harness for src/app/app_pane_cmds.c.
 * Script lines:
 *   S <sort_mode> <sort_desc>              -> App_cmd_sort
 *   R <sort_desc>                          -> App_cmd_sort_rev
 *   Y <count>                              -> App_cmd_copy_path
 *   P <n|p> <right_mode> <scroll>          -> App_cmd_preview_up / _down
 *   W <right_mode> <active: 0 left, 1 right> -> App_cmd_swap */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "script_cli.h"

static void sc_nl(void) { sc_put("\n"); }

static int64_t tok(char **pp)
{
    char *p = *pp;
    while (*p == ' ') p++;
    int neg = (*p == '-');
    if (neg) p++;
    int64_t v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    *pp = p;
    return neg ? -v : v;
}

static App g_app;
static FilePane g_pane, g_other;
static DirModel g_m;
static PreviewPane g_prv;
static FileEntry g_entries[1];
static uint32_t g_order[1];
static LangStrings g_ls;

/* fakes */
void DirModel_sort(DirModel *m) { (void)m; sc_put("sort\n"); }
uint32_t FilePane_cursor_entry(const FilePane *self) { (void)self; sc_put("entry\n"); return 7; }
void FilePane_cursor_to(FilePane *self, uint32_t entry) { (void)self; sc_put("back "); sc_num(entry); sc_nl(); }
const char *DirModel_entry_name(const DirModel *m, const FileEntry *e) { (void)m; (void)e; return "file.txt"; }
void osc52_copy_text(const char *s) { sc_put("osc |"); sc_put(s ? s : "-"); sc_put("|\n"); }
void App_set_status(App *app, const char *m, int k) { (void)app; (void)m; (void)k; sc_put("status\n"); }
void App_sync_preview(App *app) { (void)app; sc_put("sync\n"); }
void PreviewPane_scroll(PreviewPane *p, int delta) { (void)p; sc_put("scroll d="); sc_num(delta); sc_nl(); }
void App_events_swap(App *app) { (void)app; sc_put("events\n"); }
void App_vfs_swap(void) { sc_put("vfs\n"); }
void App_layout(App *app) { sc_put("layout l="); sc_num(app->left_pane == (uint64_t)(uintptr_t)&g_pane ? 1 : 2); sc_nl(); }
void App_set_active_pane(App *app, FilePane *p) { app->active_pane = (uint64_t)(uintptr_t)p; sc_put("active "); sc_num(p == &g_pane ? 1 : 2); sc_nl(); }
const LangStrings *i18n_get(void) { return &g_ls; }

#include APP_PANE_SRC

static void init_state(void)
{
    mem_zero(&g_app, sizeof g_app);
    mem_zero(&g_pane, sizeof g_pane);
    mem_zero(&g_m, sizeof g_m);
    g_pane.model = (uint64_t)(uintptr_t)&g_m;
    g_app.active_pane = (uint64_t)(uintptr_t)&g_pane;
    g_app.preview_pane = (uint64_t)(uintptr_t)&g_prv;
    g_m.entries = g_entries;
    g_m.order = g_order;
    g_order[0] = 0;
    (void)str_copy(g_m.path, "/dir", PATH_MAX);
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *p = line;
        char tag = *p++;
        init_state();
        if (tag == 'S') {
            g_m.sort_mode = (int32_t)tok(&p);
            g_m.sort_desc = (int32_t)tok(&p);
            App_cmd_sort(&g_app);
            sc_put("R mode="); sc_num(g_m.sort_mode); sc_put(" desc="); sc_num(g_m.sort_desc);
            sc_put(" cur="); sc_num(g_pane.cursor); sc_put(" scr="); sc_num(g_pane.scroll);
            sc_put(" nr="); sc_num(g_app.need_redraw); sc_nl();
        } else if (tag == 'R') {
            g_m.sort_desc = (int32_t)tok(&p);
            App_cmd_sort_rev(&g_app);
            sc_put("R desc="); sc_num(g_m.sort_desc); sc_put(" nr="); sc_num(g_app.need_redraw); sc_nl();
        } else if (tag == 'Y') {
            g_m.count = (uint64_t)tok(&p);
            App_cmd_copy_path(&g_app);
            sc_put("R nr="); sc_num(g_app.need_redraw); sc_nl();
        } else if (tag == 'P') {
            while (*p == ' ') p++;
            char dir = *p++;
            g_app.right_mode = (uint32_t)tok(&p);
            g_prv.scroll = (uint32_t)tok(&p);
            if (dir == 'n') App_cmd_preview_up(&g_app);
            else App_cmd_preview_down(&g_app);
            sc_put("R nr="); sc_num(g_app.need_redraw); sc_nl();
        } else if (tag == 'W') {
            g_app.right_mode = (uint32_t)tok(&p);
            bool right = tok(&p) != 0;
            g_app.left_pane = (uint64_t)(uintptr_t)&g_pane;
            g_app.right_pane = (uint64_t)(uintptr_t)&g_other;
            g_app.active_pane = right ? g_app.right_pane : g_app.left_pane;
            g_pane.hovered_row = g_other.hovered_col_hdr = 3;
            g_pane.dragging_scroll = g_other.dragging_scroll = 1;
            App_cmd_swap(&g_app);
            sc_put("R l="); sc_num(g_app.left_pane == (uint64_t)(uintptr_t)&g_pane ? 1 : 2);
            sc_put(" r="); sc_num(g_app.right_pane == (uint64_t)(uintptr_t)&g_pane ? 1 : 2);
            sc_put(" a="); sc_num(g_app.active_pane == (uint64_t)(uintptr_t)&g_pane ? 1 : 2);
            sc_put(" hover="); sc_num((int32_t)g_pane.hovered_row); sc_put(" "); sc_num((int32_t)g_other.hovered_col_hdr);
            sc_put(" drag="); sc_num(g_pane.dragging_scroll + g_other.dragging_scroll);
            sc_put(" nr="); sc_num(g_app.need_redraw); sc_nl();
        }
    }
    sc_flush();
    return 0;
}
