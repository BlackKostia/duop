/* src/fs/ops_log.c - the journal of file operations (freestanding C23): one TSV line per item the background worker copied, moved,
 * deleted or put in the trash, and per archive unpacked, tested or packed.
 *
 *   $XDG_STATE_HOME/duop/ops.log (else $HOME/.local/state/duop/ops.log), mode 0600, appended with O_APPEND (one write per line):
 *   <unix time> TAB <COPY|MOVE|DELETE|UNPACK|TEST|PACK|TRASH|UNDO> TAB <OK|ERR|CANCEL> TAB <bytes> TAB <errno> TAB <source> TAB <target or ->
 *
 * An errno with OK: the data arrived, an attribute (permission, time, xattr, ACL) was lost for that reason (copy_meta.c).
 *
 * Names are escaped (\\ \t \n \r and other control bytes as \xHH), so a name can neither break a line nor forge one. Above g_ops_log_max bytes (1 MiB)
 * the file becomes ops.log.1 (the previous one is dropped) before the next line. The journal is best effort: a missing home, a full disk or
 * a read-only directory never fails or slows down the operation itself (the result of ops_log_item is for tests). */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_task.h"

#define OPS_LINE_CAP (4 * PATH_MAX * 2 + 128)                          /* two paths, every byte escaped to at most 4 */

uint32_t g_ops_log_max = 1u << 20;                                      /* bytes before the journal is rotated (lowered by tests) */

static const char *env_value(const char *name, size_t n)
{
    for (char **e = g_envp; e && *e; e++)
        if (str_starts_with(*e, name) && (*e)[n]) return *e + n;
    return nullptr;
}

/* where Duop keeps the file `name` of its state, into out (PATH_MAX), the directories created; false without a home */
bool fs_state_path(char *out, const char *name)
{
    const char *state = env_value("XDG_STATE_HOME=", 15);
    if (state && state[0] == '/') {
        (void)str_copy(out, state, PATH_MAX);
    } else {
        const char *home = env_value("HOME=", 5);
        if (!home || home[0] != '/' || path_join(out, home, ".local", PATH_MAX) < 0) return false;
        (void)os_mkdirat(AT_FDCWD, out, 0700);                          /* fault-checked: may exist; the open below reports the rest */
        if (str_cat(out, "/state", PATH_MAX) >= PATH_MAX - 1) return false;
    }
    (void)os_mkdirat(AT_FDCWD, out, 0700);                              /* fault-checked: may exist */
    if (path_join(out, out, "duop", PATH_MAX) < 0) return false;
    (void)os_mkdirat(AT_FDCWD, out, 0700);                              /* fault-checked: may exist */
    return path_join(out, out, name, PATH_MAX) >= 0;
}

static size_t put_escaped(char *o, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    size_t n = 0;
    for (; *s; s++) {
        uint8_t c = (uint8_t)*s;
        if (c == '\\') { o[n++] = '\\'; o[n++] = '\\'; }
        else if (c == '\t') { o[n++] = '\\'; o[n++] = 't'; }
        else if (c == '\n') { o[n++] = '\\'; o[n++] = 'n'; }
        else if (c == '\r') { o[n++] = '\\'; o[n++] = 'r'; }
        else if (c < 0x20 || c == 0x7f) { o[n++] = '\\'; o[n++] = 'x'; o[n++] = hex[c >> 4]; o[n++] = hex[c & 15]; }
        else o[n++] = (char)c;
    }
    return n;
}

static const char *op_name(uint32_t op)
{
    static const char *const names[] = {"?", "COPY", "MOVE", "DELETE", "UNPACK", "TEST", "PACK", "OPEN", "TRASH", "EDIT", "UNDO"};
    return op < sizeof names / sizeof names[0] ? names[op] : "?";
}

static size_t format_line(char *o, uint32_t op, intptr_t result, uint64_t bytes, const char *src, const char *dst)
{
    int64_t t = os_time_sec();
    size_t n = u64_to_dec(t > 0 ? (uint64_t)t : 0, o);
    o[n++] = '\t';
    n += str_copy(o + n, op_name(op), 16);
    o[n++] = '\t';
    n += str_copy(o + n, result >= 0 ? "OK" : result == -ECANCELED ? "CANCEL" : "ERR", 8);
    o[n++] = '\t';
    n += u64_to_dec(bytes, o + n);
    o[n++] = '\t';
    n += u64_to_dec((uint64_t)(result < 0 ? -result : result), o + n);
    o[n++] = '\t';
    n += put_escaped(o + n, src ? src : "-");
    o[n++] = '\t';
    n += put_escaped(o + n, dst && dst[0] ? dst : "-");
    o[n++] = '\n';
    return n;
}

/* the open journal, rotated to ops.log.1 once it outgrew g_ops_log_max: the fd, or -errno */
static intptr_t open_log(const char *path, char *old)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    FileStat st;
    if (fd < 0 || os_fstat((int)fd, &st) < 0 || st.size < (int64_t)g_ops_log_max) return fd;
    (void)os_close((int)fd);                                            /* fault-checked: write descriptor with nothing written */
    (void)str_copy(old, path, PATH_MAX);
    if (str_cat(old, ".1", PATH_MAX) >= PATH_MAX - 1) return -ENAMETOOLONG;
    FileStat now;                                                      /* another worker may have rotated it a moment ago */
    intptr_t r = 0;
    if (os_statat(AT_FDCWD, path, &now, 0) >= 0 && now.ino == st.ino) r = os_renameat2(AT_FDCWD, path, AT_FDCWD, old, 0);       /* safe-overwrite: ops.log.1 is the previous rotation, by design */
    if (r < 0) return r;
    return os_openat(AT_FDCWD, path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
}

/* appends one line for an item of a task: 0, or -errno (ignored by the worker) */
intptr_t ops_log_item(uint32_t op, intptr_t result, uint64_t bytes, const char *src, const char *dst)
{
    char *buf = mem_alloc(OPS_LINE_CAP + 2 * PATH_MAX);
    if (!buf) return -ENOMEM;
    char *path = buf + OPS_LINE_CAP, *old = path + PATH_MAX;
    intptr_t r = -ENOENT;
    if (fs_state_path(path, "ops.log")) {
        size_t n = format_line(buf, op, result, bytes, src, dst);
        intptr_t fd = open_log(path, old);
        r = fd;
        if (fd >= 0) {
            r = sys_write_all((int)fd, buf, n);
            intptr_t c = os_close((int)fd);
            if (r >= 0) r = c < 0 ? c : 0;
        }
    }
    mem_free(buf);
    return r;
}
