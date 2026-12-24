/* src/app/cli_ssh_bin.c - which Duop goes to the server (freestanding C23; include/duop_ssh.h): this very file when the machines are alike,
 * --binary FILE, or the file of the release, downloaded once after a question into ~/.cache/duop/<version>/ and checked against SHA256SUMS
 * every time it is used. */
#include "duop_cli.h"
#include "duop_hash.h"
#include "duop_oop.h"
#include "duop_config.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_ssh.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "i18n_slots.h"
#include "version.h"

#define RELEASES "https://github.com/BlackKostia/duop/releases/download/v" DUOP_VERSION "/"
enum { EM_X86_64_ = 62, EM_AARCH64_ = 183, LOOK_BUF = 65536, SUMS_CAP = 8192 };

static char g_dir[PATH_MAX], g_kept[PATH_MAX], g_sums[PATH_MAX], g_part[PATH_MAX];

int ssh_file_look(SshFile *f, const char *path)
{
    *f = (SshFile){.path = path};
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return (int)fd;
    uint8_t *b = mem_alloc(LOOK_BUF);
    intptr_t r = b ? 0 : -ENOMEM;
    ShaCtx sha;
    sha256_init(&sha);
    while (b && (r = sys_read_retry((int)fd, b, LOOK_BUF)) > 0) {
        static const uint8_t elf64le[6] DUOP_NOT_STR = "\x7f" "ELF\x02\x01";
        if (!f->size && r >= 20 && !os_mem_cmp_fast(b, elf64le, sizeof elf64le)) f->machine = (uint32_t)b[18] | (uint32_t)b[19] << 8;
        sha256_update(&sha, b, (size_t)r);
        f->size += (uint64_t)r;
    }
    sha256_final_hex(&sha, f->sum);
    mem_free(b);
    (void)os_close((int)fd);
    return (int)r;
}

/* the sum of duop-linux-<arch> in SHA256SUMS is that of f */
static bool sum_listed(const char *name, const SshFile *f)
{
    char *text = mem_alloc(SUMS_CAP);
    if (!text) return false;
    bool ok = false;
    if (data_read_file(g_sums, text, SUMS_CAP) > 0) {
        size_t n = str_len(name);
        for (const char *p = text; *p && !ok;) {
            size_t len = 0;
            while (p[len] && p[len] != '\n') len++;
            ok = len == 66 + n && !os_mem_cmp_fast(p, f->sum, 64) && !os_mem_cmp_fast(p + 66, name, n);
            p += len + (p[len] == '\n');
        }
    }
    mem_free(text);
    return ok;
}

static bool kept_paths(const char *name)
{
    const char *base = env_getenv(g_envp, "XDG_CACHE_HOME"), *home = env_getenv(g_envp, "HOME");
    bool xdg = base && base[0] == '/';
    if (!xdg && (!home || home[0] != '/')) return false;
    if (path_join(g_dir, xdg ? base : home, xdg ? "duop/" DUOP_VERSION : ".cache/duop/" DUOP_VERSION, PATH_MAX) < 0) return false;
    if (path_join(g_kept, g_dir, name, PATH_MAX) < 0 || path_join(g_sums, g_dir, "SHA256SUMS", PATH_MAX) < 0) return false;
    return path_join(g_part, g_dir, "download.part", PATH_MAX) >= 0;
}

static bool kept_good(const char *name, uint32_t machine, SshFile *out)
{
    return ssh_file_look(out, g_kept) == 0 && out->machine == machine && sum_listed(name, out);
}

/* a yes on the terminal; without one the answer is no */
static bool ask(const char *host, const char *arch, const char *url)
{
    uint8_t termios[64];
    if (os_ioctl(STDIN_FD, 0x5401 /* TCGETS */, termios) < 0) return false;
    cli_say(STDERR_FD, LS_ssh_ask, (const char *const[]){host, arch, url}, 3);
    char c = 0, first = 0;
    while (os_read(STDIN_FD, &c, 1) == 1 && c != '\n')
        if (!first && c != ' ') first = c;
    return c == '\n' && (first == 'y' || first == 'Y');
}

static bool fetch_to(const char *url, const char *final)
{
    bool ok = pkg_fetch_url(g_envp, url, g_part) == 0 && os_renameat2(AT_FDCWD, g_part, AT_FDCWD, final, 0) == 0;
    if (!ok) (void)os_unlinkat(AT_FDCWD, g_part, 0);
    return ok;
}

static bool fetch(const char *name, uint32_t machine, SshFile *out)
{
    char url[256];
    (void)str_copy(url, RELEASES, sizeof url);
    (void)str_cat(url, name, sizeof url);
    pkg_mkdir_p(g_dir);
    return fetch_to(RELEASES "SHA256SUMS", g_sums) && fetch_to(url, g_kept) && kept_good(name, machine, out);
}

bool ssh_binary(const Ssh *s, const char *arch, SshFile *out)
{
    uint32_t machine = !str_cmp(arch, "x86_64") ? EM_X86_64_ : EM_AARCH64_;
    if (s->binary) {
        if (ssh_file_look(out, s->binary) == 0 && out->machine == machine) return true;
        cli_say(STDERR_FD, LS_ssh_binary_bad, (const char *const[]){s->binary, arch}, 2);
        return false;
    }
    if (ssh_file_look(out, "/proc/self/exe") == 0 && out->machine == machine) return true;
    char name[32];
    (void)str_copy(name, "duop-linux-", sizeof name);
    (void)str_cat(name, arch, sizeof name);
    bool place = kept_paths(name);
    if (place && kept_good(name, machine, out)) return true;
    if (place && (s->yes || ask(s->host, arch, RELEASES))) {
        if (fetch(name, machine, out)) return true;
        cli_say(STDERR_FD, LS_ssh_download_bad, (const char *const[]){RELEASES}, 1);
    }
    cli_say(STDERR_FD, LS_ssh_need_binary, (const char *const[]){s->host, arch}, 2);
    return false;
}
