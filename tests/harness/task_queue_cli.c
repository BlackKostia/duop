/* Freestanding harness for src/fs/task_queue.c (included below with mem_alloc / mem_free routed through counting fakes). Script on stdin:
 *   P <op> <join> <src> <dst> [name ...]   push a job built in ONE reused buffer (a queued copy must not change with it): "P r=<rc>"
 *   O                                      pop: "O op= count= join= src= dst= names=a;b;" or "O none" (the popped copy is freed)
 *   T <i>  take the one at i, printed as a pop      A   every waiting job from the oldest: "A src src ..."
 *   N   "N <count>"        C   clear        F <k>   the k-th allocation from now fails        L   "L live=<allocations not freed>"
 *   B <bytes>              push a job whose names hold one name of that many bytes, then pop it and compare: "B ok" / "B bad" */
#include "script_cli.h"
#include "duop_oop.h"
#include "duop_string.h"
#include "duop_task.h"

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
#include TQ_SRC
#undef mem_alloc
#undef mem_free

static char g_buf[sizeof(TaskJob) + 8192];

static int split(char *line, char **f, int max)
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

static int64_t num(const char *s) { int64_t v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return v; }

static void push(char **f, int n)
{
    TaskJob *j = (TaskJob *)(void *)g_buf;
    mem_zero(g_buf, sizeof g_buf);
    j->op = (uint32_t)num(f[1]);
    j->join_dst = (uint32_t)num(f[2]);
    (void)str_copy(j->src_dir, f[3], PATH_MAX);
    (void)str_copy(j->dst, f[4], PATH_MAX);
    size_t used = 0;
    for (int i = 5; i < n; i++) used += str_copy(j->names + used, f[i], 4096) + 1;
    j->names_len = used;
    j->count = (uint32_t)(n - 5);
    intptr_t r = task_queue_push(j);
    mem_zero(g_buf, sizeof g_buf);                                     /* the caller frees / reuses its job right away */
    sc_put("P r="); sc_num(r); sc_put("\n");
}

static void show(TaskJob *j)
{
    if (!j) { sc_put("O none\n"); return; }
    sc_put("O op="); sc_num(j->op); sc_put(" count="); sc_num(j->count); sc_put(" join="); sc_num(j->join_dst);
    sc_put(" src="); sc_put(j->src_dir); sc_put(" dst="); sc_put(j->dst); sc_put(" names=");
    for (size_t at = 0; at < j->names_len; at += str_len(j->names + at) + 1) { sc_put(j->names + at); sc_put(";"); }
    sc_put("\n");
    fake_free(j);
}

static void all(void)
{
    sc_put("A");
    const TaskJob *j;
    for (uint32_t i = 0; (j = task_queue_at(i)); i++) { sc_put(" "); sc_put(j->src_dir); }
    sc_put("\n");
}

static void big(size_t bytes)
{
    TaskJob *j = (TaskJob *)(void *)g_buf;
    mem_zero(g_buf, sizeof g_buf);
    for (size_t i = 0; i < bytes; i++) j->names[i] = (char)('a' + i % 26);
    j->names_len = bytes + 1;
    j->count = 1;
    j->op = TASK_OP_COPY;
    intptr_t r = task_queue_push(j);
    TaskJob *q = r > 0 ? task_queue_pop() : nullptr;
    bool ok = q && q->names_len == bytes + 1 && !q->names[bytes];
    for (size_t i = 0; ok && i < bytes; i++) ok = q->names[i] == (char)('a' + i % 26);
    fake_free(q);
    sc_put(ok ? "B ok\n" : "B bad\n");
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *f[40];
        int n = split(line, f, 40);
        if (!n) continue;
        switch (f[0][0]) {
        case 'P': if (n >= 5) push(f, n); break;
        case 'O': show(task_queue_pop()); break;
        case 'T': show(task_queue_take((uint32_t)num(f[1]))); break;
        case 'A': all(); break;
        case 'N': sc_put("N "); sc_num(task_queue_count()); sc_put("\n"); break;
        case 'C': task_queue_clear(); break;
        case 'F': g_fail_in = num(f[1]); break;
        case 'L': sc_put("L live="); sc_num(g_live); sc_put("\n"); break;
        case 'B': big((size_t)num(f[1])); break;
        default: break;
        }
    }
    sc_flush();
    return 0;
}
