/* Freestanding harness for src/fs/proc_locks.c and proc_locks_job.c. Script on stdin:
 *   S <path>        proc_hold_target + proc_hold_scan here: "T r= dir=", "P pid how name" for each, "E hidden"
 *   J <path>        the same through hold_job_*: "J state= n= hidden=" after the P lines      X <path>  the job is stopped at once
 *   D <path>        the job is frozen: the deadline (300 ms) ends it
 *   K <pid> <path>  SIGTERM to that holder: "K r"      k <pid> <path>  the same with another start time (the PID was reused)      W <ms> waits */
#include "script_cli.h"
#include "duop_locks.h"
#include "duop_pal.h"

static ProcHold g_v[64];
static int g_n;
static HoldTarget g_t;
static HoldJob g_j;

static bool keep(void *ctx, const ProcHold *p)
{
    (void)ctx;
    g_v[g_n++] = *p;
    return g_n < 64;
}

static void show(const ProcHold *p)
{
    sc_put("P "); sc_num(p->pid); sc_put(" "); sc_num(p->how); sc_put(" "); sc_esc(p->name); sc_put("\n");
}

static int scan(const char *path, bool print)
{
    g_n = 0;
    int r = proc_hold_target(path, &g_t);
    if (print) { sc_put("T r="); sc_num(r); sc_put(" dir="); sc_num(r ? 0 : g_t.dir); sc_put("\n"); }
    if (r) return r;
    r = proc_hold_scan(&g_t, 0, keep, nullptr);
    for (int i = 0; print && i < g_n; i++) show(&g_v[i]);
    if (print) { sc_put("E "); sc_num(r); sc_put("\n"); }
    return r;
}

static void job(const char *path, char how)
{
    int r = hold_job_start(&g_j, path);
    if (r) { sc_put("J r="); sc_num(r); sc_put("\n"); return; }
    if (how == 'X') hold_job_stop(&g_j);
    if (how == 'D') { (void)os_kill(g_j.pid, SIGSTOP); g_j.deadline = os_clock_ms() + 300; g_j.n = 0; }
    while (g_j.state == HOLD_RUNNING) {
        (void)os_poll_in(g_j.fd, 20);
        (void)hold_job_poll(&g_j);
    }
    for (uint32_t i = 0; i < g_j.n; i++) show(&g_j.v[i]);
    sc_put("J state="); sc_num(g_j.state); sc_put(" n="); sc_num(g_j.n); sc_put(" hidden="); sc_num(g_j.hidden); sc_put("\n");
}

static void term(char *a, bool reused)
{
    int pid = 0, r = -9999;
    while (*a >= '0' && *a <= '9') pid = pid * 10 + (*a++ - '0');
    (void)scan(a + 1, false);
    for (int i = 0; i < g_n; i++) {
        if (g_v[i].pid != pid) continue;
        g_v[i].start += reused;
        r = proc_hold_term(&g_v[i]);
        break;
    }
    sc_put("K "); sc_num(r); sc_put("\n");
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char c = line[0], *a = c && line[1] ? line + 2 : line;
        if (c == 'S') (void)scan(a, true);
        else if (c == 'J' || c == 'X' || c == 'D') job(a, c);
        else if (c == 'K' || c == 'k') term(a, c == 'k');
        else if (c == 'W') { int ms = 0; while (*a) ms = ms * 10 + (*a++ - '0'); (void)os_poll_in(-1, ms); }
    }
    sc_flush();
    return 0;
}
