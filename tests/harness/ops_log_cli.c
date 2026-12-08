/* Freestanding harness for src/fs/ops_log.c. Script on stdin:
 *   E <NAME=value>   add an environment entry (g_envp)          E -   empty environment
 *   M <bytes>        g_ops_log_max (the rotation threshold)
 *   W <op> <result> <bytes> <hex source|-> <hex target|->   ops_log_item: "W r=<rc>"
 *   R <n>            n lines "COPY OK" of a 60-byte source at once: "R r=<last rc>" */
#include "script_cli.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_task.h"

extern uint32_t g_ops_log_max;
static char *g_env[16];
static char g_env_buf[16][PATH_MAX];
static int g_nenv;
static char g_src[PATH_MAX], g_dst[PATH_MAX];

static int64_t num(const char *s)
{
    int neg = *s == '-';
    int64_t v = 0;
    for (s += neg; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0');
    return neg ? -v : v;
}

static const char *unhex(const char *h, char *out)
{
    if (h[0] == '-' && !h[1]) return nullptr;
    size_t n = 0;
    for (; h[0] && h[1]; h += 2) {
        int a = h[0] <= '9' ? h[0] - '0' : h[0] - 'a' + 10, b = h[1] <= '9' ? h[1] - '0' : h[1] - 'a' + 10;
        out[n++] = (char)(a << 4 | b);
    }
    out[n] = 0;
    return out;
}

static int split(char *line, char **f, int max)
{
    int n = 0;
    while (*line && n < max) {
        while (*line == ' ') *line++ = 0;
        if (!*line) break;
        f[n++] = line;
        while (*line && *line != ' ') line++;
    }
    return n;
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    g_envp = g_env;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *f[8];
        int n = split(line, f, 8);
        if (!n) continue;
        if (f[0][0] == 'E' && n >= 2) {
            if (f[1][0] == '-') { g_nenv = 0; g_env[0] = nullptr; continue; }
            (void)str_copy(g_env_buf[g_nenv], f[1], PATH_MAX);
            g_env[g_nenv] = g_env_buf[g_nenv];
            g_env[++g_nenv] = nullptr;
        } else if (f[0][0] == 'M' && n >= 2) {
            g_ops_log_max = (uint32_t)num(f[1]);
        } else if (f[0][0] == 'W' && n >= 6) {
            intptr_t r = ops_log_item((uint32_t)num(f[1]), (intptr_t)num(f[2]), (uint64_t)num(f[3]), unhex(f[4], g_src), unhex(f[5], g_dst));
            sc_put("W r="); sc_num(r); sc_put("\n");
        } else if (f[0][0] == 'R' && n >= 2) {
            intptr_t r = 0;
            for (int64_t i = num(f[1]); i > 0; i--) r = ops_log_item(TASK_OP_COPY, 0, 1, "/src/a-file-name-of-some-length-for-the-rotation-test", "/dst");
            sc_put("R r="); sc_num(r); sc_put("\n");
        }
    }
    sc_flush();
    return 0;
}
