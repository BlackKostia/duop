/* tests/harness/sftp_task_cli.c - the background worker with a job of the built-in sftp:// (src/fs/sftp_{task,tree,side,xfer,client}.c), without the interface.
 *
 *   prog ANSWER VERIFY COPY|MOVE|DELETE SRC_DIR DST NAME...       ANSWER: overwrite, skip, rename, cancel, or none (no conflict may come)
 *   prog - 0 MKDIR|NEWFILE URI | RENAME URI NEW_URI | CHMOD URI MODE[:UID:GID]
 * $CANCEL_AT=n cancels once n bytes are done. Prints "result <n> skipped <n> asked <n> done <bytes>/<total> <files>/<total> <the line of the report>". */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_task.h"
#include "duop_tui.h"

extern const LangStrings lang_en_table;
const LangStrings *i18n_get(void) { return &lang_en_table; }

static char g_line[2048];
static size_t g_n;

static void say(const char *s) { g_n += str_copy(g_line + g_n, s, sizeof g_line - g_n); }
static void num(int64_t v)
{
    if (v < 0) say("-");
    g_n += u64_to_dec((uint64_t)(v < 0 ? -v : v), g_line + g_n);
}

static uint64_t dec(const char **p, int base)
{
    uint64_t v = 0;
    for (; (uint8_t)(**p - '0') <= 9; (*p)++) v = v * (uint64_t)base + (uint64_t)(**p - '0');
    return v;
}

static const char *const OPS[] = {"COPY", "MOVE", "DELETE", "MKDIR", "NEWFILE", "RENAME", "CHMOD", "SAVE"};

/* one lane only (task_lane.c: tests/test_c_task_lane.py) */
int task_lane(void);
int task_lane(void) { return 0; }

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)auxv;
    g_envp = envp;
    signals_install();
    if (argc < 5) os_exit(99);
    static union { TaskJob job; char room[sizeof(TaskJob) + 65536]; } u;
    TaskJob *job = &u.job;
    uint32_t op = 0;
    while (str_cmp(OPS[op], argv[3])) op++;
    job->op = TASK_OP_SFTP + op + 1;
    (void)str_copy(job->src_dir, argv[4], PATH_MAX);
    if (argc > 5) (void)str_copy(job->dst, argv[5], PATH_MAX);
    for (int i = 6; i < argc && (op < 3 || op == 7); i++) {
        job->names_len += str_copy(job->names + job->names_len, argv[i], PATH_MAX) + 1;
        job->count++;
    }
    job->join_dst = job->count > 1;
    if (op == 6) {
        const char *p = argv[5];
        SftpRights r = {.mode = (uint32_t)dec(&p, 8)};
        if (*p == ':') {
            p++;
            r.own = 1;
            r.uid = (uint32_t)dec(&p, 10);
            p++;
            r.gid = (uint32_t)dec(&p, 10);
        }
        mem_copy(job->dst, &r, sizeof r);
    }
    g_copy_verify = argv[2][0] == '1' ? fs_verify_same : nullptr;
    const char *at = env_getenv(envp, "CANCEL_AT");
    uint64_t cancel_at = at ? dec(&at, 10) : UINT64_MAX;
    const SftpReport *rep = sftp_task_prepare(envp);
    if (!rep || fs_task_start(job) < 0) os_exit(98);
    static TaskSnap s;
    int64_t res = 0, asked = 0, until = os_clock_ms() + 60000;
    const char *a = argv[1];
    while (!fs_task_poll(&res)) {
        fs_task_snapshot(&s);
        if (s.done_bytes >= cancel_at) fs_task_cancel();
        if (fs_task_check_conflict(nullptr, nullptr, nullptr)) {
            asked++;
            if (a[0] == 'c') fs_task_cancel();
            else fs_task_reply_conflict(a[0] == 'o' ? CONFLICT_ACT_OVERWRITE : a[0] == 's' ? CONFLICT_ACT_SKIP : CONFLICT_ACT_RENAME, 0);
        }
        if (os_clock_ms() > until) os_exit(97);
        (void)os_poll_in(fs_task_wake_fd(), 2);
    }
    say("result "), num(res), say(" skipped "), num((int64_t)g_task_skipped), say(" asked "), num(asked), say(" ");
    say(rep->line);
    say("\n");
    (void)sys_write_all(1, g_line, g_n);
    return 0;
}

/* the worker needs them for other jobs only */
void os_uring_atfork_reset(void) {}
