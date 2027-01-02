/* src/fs/task_page.c - the shared page of a job (freestanding C23; include/duop_task.h).
 *
 * The page is a file in the private folder of the process (tmpfile.c), so that a Duop that is started later can look at the job. Without room for the file
 * it is a page without a name: the job runs as well, only nobody else sees it. */
#include "duop_config.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_task.h"

static intptr_t file_page(char *path)
{
    static const char page[TASK_SHM_SIZE];
    intptr_t fd = tmp_open_unique("job", "", path, PATH_MAX);
    if (fd < 0) return -EIO;
    intptr_t r = sys_write_all((int)fd, page, sizeof page);            /* written, not truncated: a full disk says so here, not by a SIGBUS later */
    if (r >= 0) r = os_mmap(nullptr, TASK_SHM_SIZE, PROT_RW, MAP_SHARED, (int)fd, 0);
    (void)os_close((int)fd);
    if (r < 0 && r >= -4095) (void)os_unlinkat(AT_FDCWD, path, 0);     /* fault-checked: the page is not used */
    return r;
}

void task_page_own(TaskShared *s, const char *path)
{
    if (str_len(path) < sizeof s->file) (void)str_copy(s->file, path, sizeof s->file);
    __atomic_store_n(&s->boss, (int32_t)os_getpid(), __ATOMIC_RELEASE);
}

TaskShared *task_page_new(intptr_t *err)
{
    static char path[PATH_MAX];
    intptr_t m = file_page(path);
    if (m < 0 && m >= -4095) {
        path[0] = 0;
        m = os_mmap(nullptr, TASK_SHM_SIZE, PROT_RW, MAP_SHARED_ANON, -1, 0);
    }
    if (m < 0 && m >= -4095) {
        *err = m;
        return nullptr;
    }
    TaskShared *s = (TaskShared *)m;
    task_page_own(s, path);
    return s;
}

void task_page_drop(TaskShared *s)
{
    if (s->file[0] && s->boss == (int32_t)os_getpid()) (void)os_unlinkat(AT_FDCWD, s->file, 0);        /* fault-checked: a leftover goes with the folder */
    (void)os_munmap_raw(s, TASK_SHM_SIZE);
}

void task_quiet(void)
{
    (void)os_setsid();                                                 /* fault-checked: a fresh child leads no group */
    intptr_t null = os_openat(AT_FDCWD, "/dev/null", O_RDWR | O_CLOEXEC, 0);
    if (null < 0) return;
    for (int fd = STDIN_FD; fd <= STDERR_FD; fd++) (void)os_dup2((int)null, fd);       /* fault-checked: a terminal that stays open only looks busy */
    if (null > STDERR_FD) (void)os_close((int)null);
}
