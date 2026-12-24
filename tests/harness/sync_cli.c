/* tests/harness/sync_cli.c - two folders compared and made alike by the background worker (src/fs/sync_*.c), without the interface.
 *
 *   prog LEFT RIGHT size|bytes MODE [ROW=ACT...]       MODE: newer right mirror_right left mirror_left, or - to stop after the comparison
 * Prints "<kind> <act> <files>:<size> <files>:<size> <name>" for each row, "same <n> odd <n>", waits for a line of input when $WAIT is set, then runs it and
 * prints "run <result> copied <n> deleted <n> changed <n> failed <n> <the line of the report>". */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sync.h"
#include "duop_sys.h"
#include "duop_task.h"
#include "duop_tui.h"

extern const LangStrings lang_en_table;
const LangStrings *i18n_get(void) { return &lang_en_table; }

static char g_out[1 << 20];
static size_t g_n;

static void say(const char *s) { g_n += str_copy(g_out + g_n, s, sizeof g_out - g_n); }
static void num(int64_t v)
{
    if (v < 0) say("-");
    g_n += u64_to_dec((uint64_t)(v < 0 ? -v : v), g_out + g_n);
}
static void flush(void)
{
    (void)sys_write_all(1, g_out, g_n);
    g_n = 0;
}

static int64_t run(TaskJob *job)
{
    int64_t res = 0, until = os_clock_ms() + 60000;
    g_copy_verify = nullptr;
    const char *at = env_getenv(g_envp, "CANCEL_AT");
    if (fs_task_start(job) < 0) os_exit(98);
    static TaskSnap s;
    while (!fs_task_poll(&res)) {
        fs_task_snapshot(&s);
        if (at && s.done_bytes) fs_task_cancel();
        if (fs_task_check_conflict(nullptr, nullptr, nullptr)) os_exit(96);
        if (os_clock_ms() > until) os_exit(97);
        (void)os_poll_in(fs_task_wake_fd(), 2);
    }
    return res;
}

static void show(const SyncPlan *p)
{
    static const char *const K[] = {"?", "left", "right", "left_new", "right_new", "diff", "kind", "unread"}, *const A[] = {"skip", "to_right", "to_left", "delete"};
    for (uint32_t i = 0; i < p->head->rows; i++) {
        const SyncRow *r = p->row[i];
        say(K[r->kind]), say(" "), say(A[r->act]);
        for (int k = 0; k < 2; k++) say(" "), num((int64_t)r->side[k].files), say(":"), num((int64_t)r->side[k].size);
        say(" "), say(r->name), say("\n");
    }
    say("same "), num(p->head->same), say(" odd "), num(p->head->odd), say("\n");
    flush();
}

/* one lane only (task_lane.c: tests/test_c_task_lane.py) */
int task_lane(void);
int task_lane(void) { return 0; }

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)auxv;
    static const char *const M[] = {"newer", "right", "mirror_right", "left", "mirror_left"};
    static TaskJob job;
    static char path[PATH_MAX];
    SyncPlan p;
    g_envp = envp;
    signals_install();
    if (argc < 5) os_exit(99);
    int fd = tmp_open_unique("sync", "", path, PATH_MAX);
    if (fd < 0) os_exit(95);
    (void)os_unlinkat(AT_FDCWD, path, 0);
    job.op = TASK_OP_SFTP + SFTP_OP_COMPARE;
    job.count = (uint32_t)fd;
    job.join_dst = argv[3][0] == 'b';
    (void)str_copy(job.src_dir, argv[1], PATH_MAX);
    (void)str_copy(job.dst, argv[2], PATH_MAX);
    const SftpReport *rep = sftp_task_prepare(envp);
    if (!rep) os_exit(94);
    int64_t res = run(&job);
    if (res) {
        say("compare "), num(res), say(" "), say(rep->line), say("\n");
        flush();
        return 1;
    }
    if (sync_plan_load(fd, &p) < 0) os_exit(93);
    for (uint32_t m = 0; m < SYNC_MODES; m++)
        if (!str_cmp(M[m], argv[4])) sync_mode(&p, m);
    for (int i = 5; i < argc; i++)
        for (uint32_t k = 0; k < p.head->rows; k++) {
            size_t n = str_len(p.row[k]->name);
            if (!str_starts_with(argv[i], p.row[k]->name) || argv[i][n] != '=') continue;
            uint8_t act = (uint8_t)(argv[i][n + 1] - '0');
            if (!sync_allowed(p.row[k], act)) os_exit(92);
            p.row[k]->act = act;
        }
    show(&p);
    if (argv[4][0] == '-') return 0;
    char c;
    if (env_getenv(envp, "WAIT")) (void)sys_read_retry(0, &c, 1);
    if (sync_plan_store(fd, &p) < 0) os_exit(91);
    job.op = TASK_OP_SFTP + SFTP_OP_SYNC;
    res = run(&job);
    say("run "), num(res), say(" copied "), num(rep->copied), say(" deleted "), num(rep->deleted), say(" changed "), num(rep->changed), say(" failed "), num(rep->failed);
    say(" "), say(rep->line), say("\n");
    flush();
    return 0;
}

void os_uring_atfork_reset(void) {}
