/* src/core/secret.c - the password of an encrypted archive while it is needed (freestanding C23; include/duop_secret.h).
 * Locking the page may fail (RLIMIT_MEMLOCK); the password then works all the same. */
#include "duop_crypto.h"
#include "duop_pal.h"
#include "duop_secret.h"

#define PAGE 4096

bool g_secret_ask;
static uint8_t *g_page;
static size_t g_len;
static bool g_worker;

uint64_t secret_work_max(void) { return g_worker ? UINT64_MAX : 256ull << 20; }

void secret_after_fork(void)
{
    g_worker = true;
    if (g_len) (void)os_mlock(g_page, PAGE);
}

int secret_set(const void *pw, size_t n)
{
    if (!n || n > SECRET_MAX) return -EINVAL;
    if (!g_page) {
        intptr_t p = os_mmap(nullptr, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE_ANON, -1, 0);
        if (os_is_err(p)) return -ENOMEM;
        g_page = (uint8_t *)p;
        (void)os_madvise(g_page, PAGE, MADV_DONTDUMP);
    }
    secret_forget();
    (void)os_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    (void)os_mlock(g_page, PAGE);
    os_mem_copy_fast(g_page, pw, n);
    g_len = n;
    return 0;
}

const uint8_t *secret_get(size_t *n)
{
    *n = g_len;
    return g_len ? g_page : nullptr;
}

void secret_forget(void)
{
    if (g_len) secret_wipe(g_page, PAGE);
    g_len = 0;
}
