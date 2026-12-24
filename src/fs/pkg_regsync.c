/* src/fs/pkg_regsync.c - bringing the package registry up to date: a signed registry.tsv, checked before it replaces the one in use (freestanding C23).
 *
 * DUOP_PKG_REGISTRY names the source: an http(s) URL (downloaded) or a local file. Its signature is beside it, "<source>.sig": the 64 bytes of an
 * Ed25519 signature over the whole file. The key is DUOP_PKG_REGISTRY_KEY (64 hex digits: a registry of one's own) or the one built in
 * (include/duop_regkey.h). What is checked is what gets written: the file is read once.
 *
 * A signature alone would let an old registry come back, with package versions whose holes are known. So a signed registry carries "# serial: N"
 * in a line before its first package, and the highest one seen is kept in <root>/registry.serial with the key it belongs to; a lower one is refused.
 * The record is written before the registry: a crash between the two leaves the old registry, and the next update brings the same one again. */
#include "i18n_slots.h"
#include "duop_ed25519.h"
#include "duop_pkg.h"
#include "duop_regkey.h"
#include "duop_config.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"

enum { REG_CAP = 65536, SERIAL_MAX = 18 };       /* the largest registry; digits of a serial */

typedef struct Sync {
    char root[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX], src[PATH_MAX];
    char text[REG_CAP + 1];
    uint8_t sig[ED25519_SIG + 1], key[ED25519_KEY];
    char hex[2 * ED25519_KEY + 1];               /* the key as the record holds it */
    size_t len;
    uint64_t serial;
} Sync;

const char *pkg_registry_error(int r)
{
    const LangStrings *ls = i18n_get();
    switch (r) {
    case PKG_REG_UNSIGNED: return ls->s[LS_reg_unsigned];
    case PKG_REG_BAD_SIG: return ls->s[LS_reg_bad_sig];
    case PKG_REG_NO_KEY: return ls->s[LS_reg_no_key];
    case PKG_REG_NO_SERIAL: return ls->s[LS_reg_no_serial];
    case PKG_REG_OLD: return ls->s[LS_reg_old];
    case PKG_REG_BIG: return ls->s[LS_reg_big];
    default: return ls->s[LS_pkg_err];
    }
}

static bool is_url(const char *s) { return str_starts_with(s, "http://") || str_starts_with(s, "https://"); }

/* at most cap bytes of a file; an error on the way is an error, never a shorter registry: 0 / -errno */
static intptr_t read_file(const char *path, void *buf, size_t cap, size_t *got)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    if (os_is_err(fd)) return fd;
    intptr_t n = 1;
    *got = 0;
    while (*got < cap && (n = sys_read_retry((int)fd, (uint8_t *)buf + *got, cap - *got)) > 0) *got += (size_t)n;
    (void)os_close((int)fd);                                             /* fault-checked: read-only */
    return n < 0 ? n : 0;
}

/* the bytes of src (a URL, through a file in the package folder, or a path) into buf, at most cap: 0 / -1 */
static int obtain(char **envp, Sync *y, const char *src, void *buf, size_t cap, size_t *got)
{
    if (!is_url(src)) return read_file(src, buf, cap, got) < 0 ? -1 : 0;
    if (path_join(y->tmp, y->root, "registry.download", PATH_MAX) < 0) return -1;
    (void)os_unlinkat(AT_FDCWD, y->tmp, 0);                              /* fault-checked: a stray of an update that was killed */
    int r = pkg_fetch_url(envp, src, y->tmp);
    if (!r && read_file(y->tmp, buf, cap, got) < 0) r = -1;
    (void)os_unlinkat(AT_FDCWD, y->tmp, 0);                              /* fault-checked: ours */
    return r;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool load_key(char **envp, Sync *y)
{
    const char *s = cfg_getenv(envp, "DUOP_PKG_REGISTRY_KEY=");
    if (!s || !*s) s = DUOP_REGISTRY_KEY;
    if (str_len(s) != 2 * ED25519_KEY) return false;
    for (int i = 0; i < 2 * ED25519_KEY; i++) {
        int v = hex_digit(s[i]);
        if (v < 0) return false;
        y->key[i / 2] = (uint8_t)(y->key[i / 2] << 4 | v);
        y->hex[i] = "0123456789abcdef"[v];
    }
    return true;
}

/* 1 .. SERIAL_MAX digits up to the end of the line ('\r' allowed) */
static bool parse_serial(const char *p, const char *end, uint64_t *out)
{
    uint64_t v = 0;
    int n = 0;
    for (; p < end && *p >= '0' && *p <= '9' && n <= SERIAL_MAX; p++, n++) v = v * 10 + (uint64_t)(*p - '0');
    if (p < end && *p == '\r') p++;
    *out = v;
    return n && n <= SERIAL_MAX && (p == end || *p == '\n');
}

/* "# serial: N" among the comments before the first package */
static bool find_serial(Sync *y)
{
    static const char tag[] = "# serial: ";
    const char *p = y->text, *end = p + y->len;
    while (p < end && (*p == '#' || *p == '\n' || *p == '\r')) {
        if ((size_t)(end - p) > sizeof tag - 1 && !os_mem_cmp_fast(p, tag, sizeof tag - 1)) return parse_serial(p + sizeof tag - 1, end, &y->serial);
        while (p < end && *p != '\n') p++;
        if (p < end) p++;
    }
    return false;
}

/* the record "<key> <serial>\n": 0 when the registry may follow it, PKG_REG_OLD, or -1 when it cannot be read. Another key or no sound record: 0 */
static int check_serial(Sync *y)
{
    char rec[128];
    if (path_join(y->path, y->root, "registry.serial", PATH_MAX) < 0) return -1;
    size_t n = 0;
    intptr_t e = read_file(y->path, rec, sizeof rec, &n);
    if (e) return e == -ENOENT ? 0 : -1;
    const size_t k = 2 * ED25519_KEY;
    uint64_t seen;
    if (n < k + 2 || rec[k] != ' ' || os_mem_cmp_fast(rec, y->hex, k) || !parse_serial(rec + k + 1, rec + n, &seen)) return 0;
    return y->serial < seen ? PKG_REG_OLD : 0;
}

/* <root>/name replaced atomically: 0 / -1 */
static int put(Sync *y, const char *name, const void *buf, size_t len)
{
    if (path_join(y->path, y->root, name, PATH_MAX) < 0) return -1;
    intptr_t fd = tmp_open_atomic(y->path, y->tmp, 0644);
    if (os_is_err(fd)) return -1;
    return tmp_commit_atomic((int)fd, y->tmp, y->path, sys_write_all((int)fd, buf, len)) < 0 ? -1 : 0;
}

static int put_serial(Sync *y)
{
    char rec[128];
    size_t n = str_copy(rec, y->hex, sizeof rec);
    rec[n++] = ' ';
    n += u64_to_dec(y->serial, rec + n);
    rec[n++] = '\n';
    return put(y, "registry.serial", rec, n);
}

/* the signature, then the serial: 0 or PKG_REG_* / -1 */
static int check_signed(char **envp, Sync *y, const char *src)
{
    size_t got = 0;
    if (!load_key(envp, y)) return PKG_REG_NO_KEY;
    size_t n = str_len(src);
    if (n + 5 > PATH_MAX) return -1;
    (void)str_copy(y->src, src, PATH_MAX);
    (void)str_copy(y->src + n, ".sig", PATH_MAX - n);
    if (obtain(envp, y, y->src, y->sig, sizeof y->sig, &got) != 0) return PKG_REG_UNSIGNED;
    if (got != ED25519_SIG || !ed25519_verify(y->sig, y->key, y->text, y->len)) return PKG_REG_BAD_SIG;
    if (!find_serial(y)) return PKG_REG_NO_SERIAL;
    return check_serial(y);
}

int pkg_registry_update(char **envp, bool allow_unsigned)
{
    const char *src = cfg_getenv(envp, "DUOP_PKG_REGISTRY=");
    if (!src) return -1;
    Sync *y = mem_alloc(sizeof *y);
    if (!y) return -1;
    mem_zero(y, sizeof *y);
    pkg_get_root(envp, y->root, PATH_MAX);
    pkg_mkdir_p(y->root);
    int r = obtain(envp, y, src, y->text, sizeof y->text, &y->len);
    if (!r && y->len > REG_CAP) r = PKG_REG_BIG;                         /* never a part of it */
    if (!r && !allow_unsigned) {
        r = check_signed(envp, y, src);
        if (!r) r = put_serial(y);
    }
    if (!r) r = put(y, "registry.tsv", y->text, y->len);
    mem_free(y);
    return r;
}
