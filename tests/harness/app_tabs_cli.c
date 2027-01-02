/* tests/harness/app_tabs_cli.c - behavioural harness for src/app/app_tabs.c
 * (App_cmd_tab_next / App_cmd_tab_prev: cycle the active pane's tabs with wraparound).
 * Script lines: "T <n|p|1..9> <tab_count> <active_tab> <switch_rc>". */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "script_cli.h"

static void sc_nl(void) { sc_put("\n"); }

static int64_t sc_tok_i64(char **pp)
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
static FilePane g_lp;
static DirModel g_lm;
static int g_switch_rc = 1;

/* fakes for the collaborators app_tabs.c calls */
int FilePane_tab_switch(FilePane *p, int idx)
{
    sc_put("switch idx="); sc_num(idx); sc_put(" p="); sc_num(p == &g_lp); sc_nl();
    if (g_switch_rc) p->active_tab = (uint32_t)idx;
    return g_switch_rc;
}
void App_sync_preview(App *app) { sc_put("sync "); sc_num(app == &g_app); sc_nl(); }

#include APP_TABS_SRC

static void init_state(void)
{
    mem_zero(&g_app, sizeof g_app);
    mem_zero(&g_lp, sizeof g_lp);
    mem_zero(&g_lm, sizeof g_lm);
    g_lp.model = (uint64_t)(uintptr_t)&g_lm;
    g_app.active_pane = (uint64_t)(uintptr_t)&g_lp;
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *p = line;
        char tag = *p++;
        if (tag != 'T') continue;
        while (*p == ' ') p++;
        char dir = *p++;
        init_state();
        g_lp.tab_count = (uint32_t)sc_tok_i64(&p);
        g_lp.active_tab = (uint32_t)sc_tok_i64(&p);
        g_switch_rc = (int)sc_tok_i64(&p);
        if (dir == 'n') App_cmd_tab_next(&g_app);
        else if (dir == 'p') App_cmd_tab_prev(&g_app);
        else App_cmd_tab_go(&g_app, dir - '1');
        sc_put("R active="); sc_num(g_lp.active_tab);
        sc_put(" nr="); sc_num(g_app.need_redraw); sc_nl();
    }
    sc_flush();
    return 0;
}
