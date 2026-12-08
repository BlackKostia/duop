/* src/fs/file_verify.c - a copied file read back and compared with its source (freestanding C23).
 *
 * With verify_copy in duoprc the copy engine calls fs_verify_same for every regular file once its data is written and flushed, before the
 * copy gets its name: the SHA-256 of the source and of the copy, read in 64 KiB chunks (a cancel is honoured between chunks). A copy that
 * differs - the source changed while it was copied, a device or memory fault, a bug in a copy path (FICLONE, copy_file_range) - is never
 * given its name: the engine removes it and reports -EBADMSG, and a move keeps its source. The copy is read back through the page cache
 * (what the kernel will write), not from the medium itself. */
#include "duop_hash.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sys.h"
#include "duop_task.h"

#define VERIFY_CHUNK 65536u

static intptr_t digest(int dir, const char *name, uint8_t *buf, char hex[65])
{
    intptr_t fd = os_openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0);
    if (fd < 0) return fd;
    ShaCtx ctx;
    sha256_init(&ctx);
    intptr_t r = 0;
    for (;;) {
        if (fs_progress_cancelled()) {
            r = -ECANCELED;
            break;
        }
        intptr_t n = sys_read_retry((int)fd, buf, VERIFY_CHUNK);
        if (n <= 0) {
            r = n;
            break;
        }
        sha256_update(&ctx, buf, (size_t)n);
    }
    (void)os_close((int)fd);                                           /* fault-checked: read-only descriptor */
    if (!r) sha256_final_hex(&ctx, hex);
    return r;
}

/* 0 when the copy (ddir, dname) holds the bytes of the source (sdir, sname), -EBADMSG when it does not, -errno / -ECANCELED / -ENOMEM */
intptr_t fs_verify_same(int sdir, const char *sname, int ddir, const char *dname)
{
    uint8_t *buf = mem_alloc(VERIFY_CHUNK);
    if (!buf) return -ENOMEM;
    char a[65], b[65];
    intptr_t r = digest(sdir, sname, buf, a);
    if (!r) r = digest(ddir, dname, buf, b);
    mem_free(buf);
    if (r) return r;
    return __builtin_memcmp(a, b, 64) ? -EBADMSG : 0;
}
