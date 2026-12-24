/* src/fs/proc_stray.c - children that were killed and must not be waited for (freestanding C23; duop_sys.h).
 *
 * A process stuck in the kernel (a dead network file system) ends when the kernel lets it: the UI never waits, a later call reaps it. */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sys.h"

static int32_t g_stray[8];                                             /* killed, not reaped yet */

void proc_reap_later(int pid)
{
    int status;
    for (int i = 0; i < 8; i++) {
        if (!g_stray[i] && pid) {
            g_stray[i] = pid;
            pid = 0;
        }
        if (g_stray[i] && os_wait4(g_stray[i], &status, WNOHANG, nullptr) != 0) g_stray[i] = 0;
    }
}
