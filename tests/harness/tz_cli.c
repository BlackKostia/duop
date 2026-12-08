/* Freestanding harness for src/core/tz_local.c. Script on stdin:  Z <TZ value> | Z -   (TZ unset: /etc/localtime), then  T <utc> ... -> offsets */
#include "script_cli.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tz.h"

static char g_tz[512];
static char *g_env[2];

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    g_envp = g_env;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        if (line[0] == 'Z' && line[1] == ' ') {
            if (line[2] == '-' && !line[3]) g_env[0] = nullptr;
            else {
                (void)str_copy(g_tz, "TZ=", sizeof g_tz);
                (void)str_cat(g_tz, line + 2, sizeof g_tz);
                g_env[0] = g_tz;
            }
            tz_reset();
        } else if (line[0] == 'T' && line[1] == ' ') {
            for (char *p = line + 2; *p;) {
                int neg = *p == '-';
                int64_t v = 0;
                for (p += neg; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
                sc_num(tz_offset_at(neg ? -v : v));
                sc_put(" ");
                while (*p == ' ') p++;
            }
            sc_put("\n");
        }
    }
    sc_flush();
    return 0;
}
