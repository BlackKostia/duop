/* src/fs/sftp_part.c - a file whose transfer the connection did not survive: what is there stays, and the next copy goes on behind it (freestanding C23;
 * src/fs/sftp_tree.h).
 *
 * The unfinished file has a name nobody can guess. A note about it, $XDG_STATE_HOME/duop/part-<sha256 of source and target>, says how much of it surely
 * arrived and what the source was then. Another source, a shorter file, or a last MiB that is not the same: it is thrown away and the copy starts anew.
 * Whoever takes the note removes it first, so two copies never write to one file. */
#include "duop_fs.h"
#include "duop_hash.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "sftp_tree.h"

enum { TAIL = 1 << 20 };
#define MAGIC 0x3154524150505544ull                                    /* DUPPART1 */

typedef struct Note { uint64_t magic, done; SftpMark source; char tmp[40]; char sum[72]; } Note;

static void sum_of(const void *p, size_t n, char *hex65)
{
    ShaCtx sha;
    sha256_init(&sha);
    sha256_update(&sha, p, n);
    sha256_final_hex(&sha, hex65);
}

static bool note_path(const SftpTree *t, char *out)
{
    const char *part[4] = {t->from ? t->from->place : "", t->src, t->to ? t->to->place : "", t->last};
    char hex[72];
    ShaCtx sha;
    sha256_init(&sha);
    for (int i = 0; i < 4; i++) sha256_update(&sha, (const uint8_t *)part[i], str_len(part[i]) + 1);
    sha256_final_hex(&sha, hex);
    return fs_state_path(out, "part-") && str_cat(out, hex, PATH_MAX) < PATH_MAX - 1;
}

/* the note about this copy, which is gone then */
static bool take_note(const SftpTree *t, Note *n)
{
    char path[PATH_MAX], sum[72];
    if (!note_path(t, path)) return false;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return false;
    intptr_t r = sys_read_retry((int)fd, n, sizeof *n);
    (void)os_close((int)fd);
    if (os_unlinkat(AT_FDCWD, path, 0) < 0 || r != (intptr_t)sizeof *n || n->magic != MAGIC) return false;
    sum_of(n, offsetof(Note, sum), sum);
    n->tmp[sizeof n->tmp - 1] = 0;
    return !os_mem_cmp_fast(sum, n->sum, 65) && str_starts_with(n->tmp, ".duop-ovw.") && !str_chr(n->tmp, '/') && n->done;
}

/* the unfinished file as we left it, and nothing else under its name */
static bool sound(const SftpTree *t, uint64_t done)
{
    SftpAttrs a;
    return side_stat(t->to, t->tmp, false, &a) == SFTP_OK && (a.mode & S_IFMT) == S_IFREG && a.size >= done;
}

uint64_t sftp_part_take(SftpTree *t, const SftpMark *source, int fd)
{
    Note n;
    if (!take_note(t, &n)) return 0;
    size_t dir = (size_t)(path_basename(t->last) - t->last);
    if (dir + sizeof n.tmp > PATH_MAX) return 0;
    mem_copy(t->tmp, t->last, dir);
    (void)str_copy(t->tmp + dir, n.tmp, sizeof n.tmp);
    bool good = !os_mem_cmp_fast(&n.source, source, sizeof *source) && n.done <= source->size && sound(t, n.done);
    SftpWhy why = SFTP_OK;
    if (good) {                                                        /* its end, against the source */
        intptr_t mine = fd >= 0 ? fd : os_openat(AT_FDCWD, t->tmp, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
        uint64_t at = n.done > TAIL ? n.done - TAIL : 0;
        why = mine < 0 ? sftp_fail(mine) : sftp_get(t->to ? t->to : t->from, t->to ? t->tmp : t->src, (int)mine, SFTP_TAIL, &at, n.done, UINT64_MAX);
        if (fd < 0 && mine >= 0) (void)os_close((int)mine);
    }
    if (good && (!why || why == SFTP_ENDED)) {                         /* ended: the next request says so, and the note comes back */
        fs_progress_bytes(n.done);
        return n.done;
    }
    if (why != SFTP_CANCELLED) (void)side_remove(t->to, t->tmp, false);      /* best effort */
    else sftp_drop(t);
    t->tmp[0] = 0;
    return 0;
}

bool sftp_part_keep(SftpTree *t, const SftpMark *source, uint64_t done)
{
    char path[PATH_MAX];
    Note n = {.magic = MAGIC, .done = done, .source = *source};
    if (!done || !t->tmp[0] || !note_path(t, path)) return false;
    (void)str_copy(n.tmp, path_basename(t->tmp), sizeof n.tmp);
    sum_of(&n, offsetof(Note, sum), n.sum);
    (void)os_unlinkat(AT_FDCWD, path, 0);                              /* an old one: about a file that is gone */
    intptr_t fd = os_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    intptr_t r = sys_write_all((int)fd, &n, sizeof n);
    if (r >= 0) r = os_fsync((int)fd);
    intptr_t c = os_close((int)fd);
    if (r < 0 || c < 0) {
        (void)os_unlinkat(AT_FDCWD, path, 0);
        return false;
    }
    t->tmp[0] = 0;
    return true;
}
