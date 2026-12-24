/* Freestanding harness for src/fs/task_claim.c and task_lane.c (compiled into this unit, paths in TL_CLAIM / TL_LANE). Script on stdin:
 *   J <slot> <op> <join> <src> <dst> [name ...]   the claim of a job: "J all= archive= takes= into= keys= src= dst="
 *   X <a> <b>    "X <0|1>": they clash (asked both ways: 2 when the answers differ)
 *   K <a> <b>    "K <0|1>": the first keys are the same
 *   G <lane>     chooses a lane       V <n>  gives every g_task_* a value of n (0: nothing runs)       D  "D <lane> <place>/<active>: values" */
#include "script_cli.h"
#include "duop_lane.h"

TaskShared *g_task_shm;
int64_t g_task_start_ms, g_task_pause_ms, g_task_pause_at, g_task_cancel_at;
int g_task_pid, g_task_paused, g_task_wake_fd, g_task_op;

#include TL_CLAIM
#include TL_LANE

static TaskClaim g_claims[8];
static char g_box[sizeof(TaskJob) + 65536];

static char *word(char **p)
{
    while (**p == ' ') ++*p;
    char *from = *p;
    while (**p && **p != ' ') ++*p;
    if (**p) *(*p)++ = 0;
    return from;
}

static int num(char **p)
{
    int v = 0;
    for (const char *s = word(p); *s >= '0' && *s <= '9'; s++) v = v * 10 + *s - '0';
    return v;
}

static void job(char *p)
{
    TaskJob *j = (TaskJob *)(void *)g_box;
    mem_zero(g_box, sizeof g_box);
    TaskClaim *c = &g_claims[num(&p) & 7];
    j->op = (uint32_t)num(&p);
    j->join_dst = (uint32_t)num(&p);
    (void)str_copy(j->src_dir, word(&p), PATH_MAX);
    (void)str_copy(j->dst, word(&p), PATH_MAX);
    if (j->dst[0] == '-') j->dst[0] = 0;
    for (char *s; *(s = word(&p)); j->count++) j->names_len += str_copy(j->names + j->names_len, s, 256) + 1;
    task_claim(j, c);
    sc_put("J all="); sc_num(c->all); sc_put(" archive="); sc_num(c->archive); sc_put(" takes="); sc_num(c->takes);
    sc_put(" into="); sc_num(c->into); sc_put(" keys="); sc_num(c->keys);
    sc_put(" src="); sc_put(c->src); sc_put(" dst="); sc_put(c->dst); sc_put("\n");
}

static void set(int n)
{
    g_task_shm = (TaskShared *)(uintptr_t)(unsigned)n;
    g_task_start_ms = n * 10 + 1;
    g_task_pause_ms = n * 10 + 2;
    g_task_pause_at = n * 10 + 3;
    g_task_cancel_at = n * 10 + 4;
    g_task_pid = n ? n * 10 + 5 : 0;
    g_task_paused = n * 10 + 6;
    g_task_wake_fd = n * 10 + 7;
    g_task_op = n * 10 + 8;
}

static void dump(void)
{
    const int64_t v[] = {(int64_t)(uintptr_t)g_task_shm, g_task_start_ms, g_task_pause_ms, g_task_pause_at, g_task_cancel_at, g_task_pid, g_task_paused, g_task_wake_fd, g_task_op};
    sc_put("D "); sc_num(task_lane()); sc_put(" "); sc_num(task_lane_place()); sc_put("/"); sc_num(task_lanes_active()); sc_put(":");
    for (size_t i = 0; i < sizeof v / sizeof *v; i++) { sc_put(" "); sc_num(v[i]); }
    sc_put("\n");
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *p; (p = sc_next_line(&script));) {
        char what = *p;
        if (!what) continue;
        p++;
        if (what == 'J') job(p);
        else if (what == 'G') task_lane_select(num(&p) & 3);
        else if (what == 'V') set(num(&p));
        else if (what == 'D') dump();
        else {
            const TaskClaim *a = &g_claims[num(&p) & 7], *b = &g_claims[num(&p) & 7];
            bool r = task_claims_clash(a, b);
            sc_put(what == 'K' ? "K " : "X ");
            sc_num(what == 'K' ? a->key[0] == b->key[0] : r != task_claims_clash(b, a) ? 2 : r);
            sc_put("\n");
        }
    }
    sc_flush();
    return 0;
}
