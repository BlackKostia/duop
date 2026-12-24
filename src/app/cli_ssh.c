/* src/app/cli_ssh.c - `duop ssh [options] [user@]host [path]`: Duop on a server where nothing is installed (freestanding C23; include/duop_ssh.h).
 *
 *   1. ask the server for its system, machine and the SHA-256 of what an earlier visit left in ~/.cache/duop/<version>/
 *   2. copy what is missing or different: into a temporary name, checked by the server's own SHA-256, started once with --version, renamed
 *   3. start it in a terminal of the server; with --clean remove the copied files afterwards
 *
 * The language pack in use and the keyboard layouts go along: Duop finds them beside its binary. What the server prints is only looked at in
 * lines that start with the mark, and never shown as it is. The scripts have no ', !, \ or newline, so that every login shell passes them on. */
#include "duop_cli.h"
#include "duop_oop.h"
#include "duop_config.h"
#include "duop_pal.h"
#include "duop_ssh.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "i18n_slots.h"
#include "version.h"

enum { AUX_MAX = 6, REL_CAP = 72, ANSWER_CAP = 8192, WORD_CAP = 24 };
#define MARK "duop-ssh: "

/* b: the folder given or ~/.cache, d: that of this version; o answers, h prints the sum of a file */
#define SH_HEAD "set -f; b=${1:-$HOME/.cache}; d=$b/duop/" DUOP_VERSION "; shift; "
#define SH_FUNCS "o() { echo \"" MARK "$*\"; }; " \
    "h() { if command -v sha256sum >/dev/null 2>&1; then set -- $(sha256sum <\"$1\"); " \
    "elif command -v shasum >/dev/null 2>&1; then set -- $(shasum -a 256 <\"$1\"); " \
    "elif command -v openssl >/dev/null 2>&1; then set -- $(openssl dgst -sha256 -r <\"$1\"); else set -- none; fi; echo $1; }; "

static const char sh_probe[] = SH_HEAD SH_FUNCS "echo; o host $(uname -s) $(uname -m); "
    "for f in \"$@\"; do if [ -f \"$d/$f\" ]; then o sum $(h \"$d/$f\"); else o sum -; fi; done; "
    "[ -d \"$b/duop\" ] && { [ -O \"$b/duop\" ] || o owner; }; [ -d \"$d\" ] && { [ -O \"$d\" ] || o owner; }; exit 0";

/* name, mode, sum; the file is the standard input */
static const char sh_copy[] = SH_HEAD SH_FUNCS "umask 077; echo; f=$d/$1; mkdir -p \"${f%/*}\" 2>/dev/null || { o write; exit 3; }; "
    "[ -O \"$b/duop\" ] && [ -O \"$d\" ] || { o owner; exit 3; }; "
    "t=$f.$$; c() { rm -f \"$t\"; }; trap c 0; trap \"exit 3\" 1 2 15; "
    "cat >\"$t\" && chmod $2 \"$t\" || { o write; exit 3; }; "
    "s=$(h \"$t\"); [ \"$s\" = \"$3\" ] || { [ \"$s\" = none ] && o tool || o differs; exit 3; }; "
    "[ $2 = 600 ] || \"$t\" --version >/dev/null 2>&1 || { o exec; exit 3; }; "
    "mv -f \"$t\" \"$f\" || { o write; exit 3; }; o ok";

/* COLORTERM, language, path */
static const char sh_start[] = SH_HEAD "[ -n \"$1\" ] && export COLORTERM=\"$1\"; l=$2; p=$3; "
    "case $p in \"~\") p=$HOME;; \"~/\"*) p=$HOME/${p#??};; esac; "
    "set --; [ -n \"$l\" ] && set -- --lang \"$l\"; [ -n \"$p\" ] && set -- \"$@\" \"$p\"; exec \"$d/duop\" \"$@\"";

/* the names of the copied files */
static const char sh_clean[] = SH_HEAD "for f in \"$@\"; do rm -f \"$d/$f\"; done; "
    "rmdir \"$d/lang\" \"$d/layouts\" \"$d\" \"$b/duop\" 2>/dev/null; exit 0";

typedef struct Item {
    char path[PATH_MAX], rel[REL_CAP];
    SshFile f;
} Item;
static Item g_item[AUX_MAX];                                   /* [0]: Duop itself */
static uint32_t g_items;
static char g_lang_name[REL_CAP];                              /* id of the language pack, or "" */
static char g_answer[ANSWER_CAP];

/* ---- the command line ---- */
static bool takes_value(const char *a)
{
    static const char *const with[] = {"-p", "-i", "-J", "-F", "-o", "-l"};
    for (size_t i = 0; i < sizeof with / sizeof with[0]; i++)
        if (!str_cmp(a, with[i])) return true;
    return false;
}

/* one option before the host; returns how many arguments it takes */
static int option(Ssh *s, const char *a, const char *next)
{
    bool own = !str_cmp(a, "--dir") || !str_cmp(a, "--binary") || !str_cmp(a, "--lang");
    if (!str_cmp(a, "-h") || !str_cmp(a, "--help")) s->help = true;
    else if (!str_cmp(a, "--clean")) s->clean = true;
    else if (!str_cmp(a, "--yes")) s->yes = true;
    else if (str_starts_with(a, "--dir=")) s->dir = a + 6;
    else if (str_starts_with(a, "--binary=")) s->binary = a + 9;
    else if (str_starts_with(a, "--lang=")) return 1;
    else if (own && next) {
        if (a[2] == 'd') s->dir = next;
        else if (a[2] == 'b') s->binary = next;
        return 2;
    } else if (takes_value(a) && next) {
        s->opt[s->nopt++] = a;
        s->opt[s->nopt++] = next;
        return 2;
    } else if (a[1] && !a[2] && (a[1] == '4' || a[1] == '6' || a[1] == 'A' || a[1] == 'C' || a[1] == 'v')) s->opt[s->nopt++] = a;
    else if (!s->bad) s->bad = a;
    return 1;
}

static void parse(Ssh *s, int argc, char **argv)
{
    int i = 2;
    while (i < argc && argv[i][0] == '-' && str_cmp(argv[i], "--")) i += option(s, argv[i], i + 1 < argc ? argv[i + 1] : nullptr);
    if (i < argc && !str_cmp(argv[i], "--")) i++;
    if (i < argc) s->host = argv[i++];
    if (i < argc) s->path = argv[i++];
    if (i < argc && !s->bad) s->bad = argv[i];
    if (!s->bad && s->host && (!s->host[0] || s->host[0] == '-')) s->bad = s->host;      /* an option in disguise */
}

/* ---- what goes to the server ---- */
static void add_item(const char *path, const char *sub, const char *name)
{
    if (g_items >= AUX_MAX) return;
    Item *it = &g_item[g_items];
    if (path_join(it->rel, sub, name, REL_CAP) < 0) return;
    for (uint32_t i = 1; i < g_items; i++)
        if (!str_cmp(g_item[i].rel, it->rel)) return;                 /* the first folder of the search wins, as when they are loaded */
    if (str_copy(it->path, path, PATH_MAX) >= PATH_MAX - 1 || ssh_file_look(&it->f, it->path) != 0 || !it->f.size) return;
    g_items++;
}

static void found_lang(const char *path, const char *name)
{
    size_t n = str_len(name) - 5;                              /* minus ".lang" */
    if (g_lang_name[0] || n >= sizeof g_lang_name || i18n_find(name) != i18n_get_idx()) return;
    uint32_t had = g_items;
    add_item(path, "lang", name);
    if (g_items == had) return;
    mem_copy(g_lang_name, name, n);
    g_lang_name[n] = 0;
}

static void found_layout(const char *path, const char *name) { add_item(path, "layouts", name); }

static void collect(void)
{
    static const DataSpec langs = {"DUOP_LANGS=", "lang", ".lang", found_lang}, layouts = {"DUOP_LAYOUTS=", "layouts", ".layout", found_layout};
    g_items = 1;
    (void)str_copy(g_item[0].rel, "duop", REL_CAP);
    g_lang_name[0] = 0;
    if (i18n_get_idx() > 0) data_dirs_scan(g_envp, &langs);
    data_dirs_scan(g_envp, &layouts);
}

/* ---- the answers ---- */
/* the text after the mark in the next marked line, NUL-terminated; *p moves behind it */
static char *next_answer(char **p)
{
    while (**p) {
        char *line = *p, *e = line;
        while (*e && *e != '\n') e++;
        *p = *e ? e + 1 : e;
        *e = 0;
        if (e > line && e[-1] == '\r') e[-1] = 0;
        if (str_starts_with(line, MARK)) return line + sizeof MARK - 1;
    }
    return nullptr;
}

/* a word of the server, with nothing in it that a terminal could obey */
static const char *word(const char *s, char out[WORD_CAP])
{
    size_t n = 0;
    while (*s == ' ') s++;
    for (; *s && *s != ' ' && n < WORD_CAP - 1; s++) {
        char c = *s, l = (char)(c | 0x20);
        out[n++] = (l >= 'a' && l <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ? c : '?';
    }
    out[n] = 0;
    while (*s && *s != ' ') s++;
    return s;
}

typedef struct Probe {
    char system[WORD_CAP], machine[WORD_CAP];
    const char *sum[AUX_MAX];                                  /* in g_answer */
    bool answered, owner;
} Probe;

static int probe(const Ssh *s, Probe *pr)
{
    *pr = (Probe){0};
    ssh_cmd(sh_probe);
    ssh_cmd_arg(s->dir);
    for (uint32_t i = 0; i < g_items; i++) ssh_cmd_arg(g_item[i].rel);
    int rc = ssh_run(s, -1, g_answer, sizeof g_answer, false);
    char *p = g_answer;
    uint32_t n = 0;
    for (const char *a; rc == 0 && (a = next_answer(&p));) {
        if (str_starts_with(a, "host ")) {
            (void)word(word(a + 5, pr->system), pr->machine);
            pr->answered = true;
        } else if (str_starts_with(a, "sum ") && n < g_items) {
            pr->sum[n++] = a + 4;
        } else if (!str_cmp(a, "owner")) pr->owner = true;
    }
    return rc;
}

static void say_place(const Ssh *s, uint32_t slot)
{
    char at[PATH_MAX];
    (void)str_copy(at, s->dir[0] ? s->dir : "~/.cache", sizeof at);
    (void)str_cat(at, "/duop", sizeof at);
    cli_say(STDERR_FD, slot, (const char *const[]){at, s->host}, 2);
}

/* 0, the exit status of an interrupted or lost connection, or SSH_EX_FAIL: said */
static int copy_item(const Ssh *s, const Item *it)
{
    intptr_t fd = os_openat(AT_FDCWD, it->f.path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return SSH_EX_FAIL;
    ssh_cmd(sh_copy);
    ssh_cmd_arg(s->dir);
    ssh_cmd_arg(it->rel);
    ssh_cmd_arg(it == g_item ? "700" : "600");
    ssh_cmd_arg(it->f.sum);
    int rc = ssh_run(s, (int)fd, g_answer, sizeof g_answer, false);
    (void)os_close((int)fd);
    if (rc == -ECANCELED) return SSH_EX_INT;
    if (rc == SSH_LOST) return rc;
    char *p = g_answer;
    const char *a = next_answer(&p);
    if (rc == 0 && a && !str_cmp(a, "ok")) return 0;
    say_place(s, !a ? LS_ssh_no_answer : !str_cmp(a, "exec") ? LS_ssh_e_exec : !str_cmp(a, "tool") ? LS_ssh_e_tool :
                 !str_cmp(a, "differs") ? LS_ssh_e_differs : !str_cmp(a, "owner") ? LS_ssh_e_owner : LS_ssh_e_write);
    return SSH_EX_FAIL;
}

static int copy_missing(const Ssh *s, const Probe *pr)
{
    for (uint32_t i = 0; i < g_items; i++) {
        const Item *it = &g_item[i];
        if (pr->sum[i] && !str_cmp(pr->sum[i], it->f.sum)) continue;
        if (i == 0) {
            char size[24];
            format_size((int64_t)it->f.size, size);
            cli_say(STDERR_FD, LS_ssh_copying, (const char *const[]){s->host, size}, 2);
        }
        int rc = copy_item(s, it);
        if (rc && (i == 0 || rc != SSH_EX_FAIL)) return rc;       /* without a language pack Duop is English, no more */
    }
    return 0;
}

static int start(const Ssh *s)
{
    char safe[PATH_MAX];
    const char *path = s->path;
    if (path && path[0] == '-') {                              /* a folder, not an option */
        if (path_join(safe, ".", path, PATH_MAX) < 0) return SSH_EX_FAIL;
        path = safe;
    }
    ssh_cmd(sh_start);
    ssh_cmd_arg(s->dir);
    ssh_cmd_arg(env_getenv(g_envp, "COLORTERM"));
    ssh_cmd_arg(g_lang_name);
    ssh_cmd_arg(path);
    int rc = ssh_run(s, -1, nullptr, 0, true);
    uint8_t termios[64];
    if (rc == SSH_LOST && os_ioctl(STDOUT_FD, 0x5401 /* TCGETS */, termios) >= 0) term_exit_raw();   /* Duop there could not put this terminal back */
    if (rc == -ECANCELED) return SSH_EX_INT;
    return rc < 0 ? SSH_EX_FAIL : rc;
}

static void clean(const Ssh *s)
{
    ssh_cmd(sh_clean);
    ssh_cmd_arg(s->dir);
    for (uint32_t i = 0; i < g_items; i++) ssh_cmd_arg(g_item[i].rel);
    (void)ssh_run(s, -1, g_answer, sizeof g_answer, false);
}

static int visit(const Ssh *s)
{
    Probe pr;
    int rc = probe(s, &pr);
    if (rc == -ECANCELED) return SSH_EX_INT;
    if (rc == SSH_LOST) return rc;                             /* ssh has said why */
    if (rc < 0 || !pr.answered) {
        say_place(s, LS_ssh_no_answer);
        return SSH_EX_FAIL;
    }
    const char *m = pr.machine;
    const char *arch = !str_cmp(m, "x86_64") || !str_cmp(m, "amd64") ? "x86_64" : !str_cmp(m, "aarch64") || !str_cmp(m, "arm64") ? "aarch64" : nullptr;
    if (str_cmp(pr.system, "Linux") || !arch) {
        cli_say(STDERR_FD, LS_ssh_e_system, (const char *const[]){s->host, pr.system, m}, 3);
        return SSH_EX_FAIL;
    }
    if (pr.owner) {
        say_place(s, LS_ssh_e_owner);
        return SSH_EX_FAIL;
    }
    if (!ssh_binary(s, arch, &g_item[0].f)) return SSH_EX_FAIL;
    rc = copy_missing(s, &pr);
    if (rc == 0) rc = start(s);
    if (s->clean) clean(s);
    return rc;
}

int cli_ssh_main(int argc, char **argv)
{
    Ssh s = {.dir = "", .opt = mem_alloc((size_t)argc * sizeof(char *))};
    if (!s.opt) return SSH_EX_FAIL;
    parse(&s, argc, argv);
    int rc;
    if (s.help) {
        cli_say(STDOUT_FD, LS_ssh_usage, nullptr, 0);
        rc = 0;
    } else if (s.bad || !s.host) {
        const char *what = s.bad ? s.bad : "ssh";
        cli_say(STDERR_FD, LS_ssh_bad_use, &what, 1);
        rc = SSH_EX_USAGE;
    } else if (!ssh_find()) {
        cli_say(STDERR_FD, LS_ssh_no_program, nullptr, 0);
        rc = SSH_EX_FAIL;
    } else {
        signals_install();                                     /* Ctrl+C: ssh ends, then the shared connection is closed */
        collect();
        ssh_control_open(&s);
        rc = visit(&s);
        ssh_control_close(&s);
    }
    mem_free(s.opt);
    return rc;
}
