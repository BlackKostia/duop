/* Freestanding harness for src/core/ed25519.c and src/core/hash_sha512.c. Script on stdin, bytes in hex ("-" = none), one answer a line:
 *   S <data> <cut>             SHA-512, the data fed in two parts      V <key> <signature> <message>    ed25519_verify: 1 / 0
 *   T <n>                      n checks of the last V: milliseconds */
#include "script_cli.h"
#include "duop_ed25519.h"

static uint8_t g_b[3][1 << 18];
static size_t g_n[3];

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = 0;
    for (; s[0] && s[1]; s += 2) {
        int v = 0;
        for (int k = 0; k < 2; k++) v = v * 16 + (s[k] <= '9' ? s[k] - '0' : s[k] - 'a' + 10);
        out[n++] = (uint8_t)v;
    }
    return n;
}

static size_t dec(const char *s)
{
    size_t v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (size_t)(*s++ - '0');
    return v;
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char op = *line, *f[3] = {};
        for (int n = 0; *line; line++)
            if (*line == ' ') { *line = 0; if (n < 3) f[n++] = line + 1; }
        if (op == 'T') {
            int64_t t = os_clock_ms();
            for (size_t i = dec(f[0]); i; i--) if (!ed25519_verify(g_b[1], g_b[0], g_b[2], g_n[2])) return 3;
            sc_num(os_clock_ms() - t); sc_put("\n");
            continue;
        }
        for (int i = 0; i < 3; i++) g_n[i] = f[i] && f[i][0] != '-' && !(op == 'S' && i) ? unhex(f[i], g_b[i]) : 0;
        if (op == 'V') { sc_put(ed25519_verify(g_b[1], g_b[0], g_b[2], g_n[2]) ? "1\n" : "0\n"); continue; }
        Sha512 s;
        uint8_t out[SHA512_LEN];
        size_t cut = dec(f[1]);
        sha512_init(&s);
        sha512_update(&s, g_b[0], cut);
        sha512_update(&s, g_b[0] + cut, g_n[0] - cut);
        sha512_final(&s, out);
        for (int i = 0; i < SHA512_LEN; i++) {
            char t[3] = {"0123456789abcdef"[out[i] >> 4], "0123456789abcdef"[out[i] & 15], 0};
            sc_put(t);
        }
        sc_put("\n");
    }
    sc_flush();
    return 0;
}
