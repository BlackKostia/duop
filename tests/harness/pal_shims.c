/* Core helpers that PAL assembly still imports from not-yet-migrated modules; harness-only stand-ins. */
#include <stddef.h>
#include <stdint.h>

void *memcpy(void *restrict d, const void *restrict s, size_t n);
__attribute__((weak)) void *mem_copy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }

/* what src/fs/isolate.c and arc_job.c name of modules a harness may leave out */
__attribute__((weak)) void os_uring_atfork_reset(void) {}
__attribute__((weak)) void *g_fs_progress;
__attribute__((weak)) int fs_progress_cancelled(void) { return 0; }
