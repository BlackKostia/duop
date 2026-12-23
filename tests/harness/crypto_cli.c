/* Freestanding harness for src/core/crypto_sha1.c and src/core/aes.c. Script on stdin, all bytes in hex ("-" = none), one answer in hex a line:
 *   S <data> <cut>                    SHA-1, the data fed in two parts        H <key> <data> <cut>   HMAC-SHA1
 *   P <password> <salt> <rounds> <n>  PBKDF2, n bytes                         E / D <key> <4 blocks>  AES, four blocks forth / back
 *   C <key> <iv> <data> <cut>         CBC back (cut in blocks), then the iv   R <key> <data> <cut>    CTR of WinZip
 *   Q <a> <b>                         secret_equal: 00 / 01                   T <c|r|p> <MiB or rounds>  speed: milliseconds in decimal */
#include "script_cli.h"
#include "duop_crypto.h"

static uint8_t g_b[4][1 << 20];
static size_t g_n[4];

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

static void hex(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char t[3] = {"0123456789abcdef"[p[i] >> 4], "0123456789abcdef"[p[i] & 15], 0};
        sc_put(t);
    }
    sc_put("\n");
}

static size_t dec(const char *s)
{
    size_t v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (size_t)(*s++ - '0');
    return v;
}

static void speed(char what, size_t n)
{
    static AesCtr c;
    uint8_t iv[16] = {};
    int64_t t = os_clock_ms();
    (void)aes_ctr_init(&c, g_b[0], 32);
    if (what == 'p') pbkdf2_sha1("password", 8, "saltsalt", 8, (uint32_t)n, iv, 16);
    for (size_t i = 0; i < n && what != 'p'; i++) {
        if (what == 'c') aes_cbc_decrypt(&c.aes, iv, g_b[3], sizeof g_b[3] / 16);
        else aes_ctr_xor(&c, g_b[3], sizeof g_b[3]);
    }
    sc_num(os_clock_ms() - t);
    sc_put("\n");
}

static void command(char op, char **f)
{
    static union { Sha1 s; HmacSha1 h; Aes a; AesCtr c; } u;
    uint8_t out[512];
    uint8_t *a = g_b[0], *b = g_b[1], *c = g_b[2];
    if (op == 'T') { speed(f[0][0], dec(f[1])); return; }
    for (int i = 0; i < 3; i++) g_n[i] = f[i] && f[i][0] != '-' ? unhex(f[i], g_b[i]) : 0;
    if (op == 'S') {
        size_t cut = dec(f[1]);
        sha1_init(&u.s);
        sha1_update(&u.s, a, cut);
        sha1_update(&u.s, a + cut, g_n[0] - cut);
        sha1_final(&u.s, out);
        hex(out, SHA1_LEN);
    } else if (op == 'H') {
        size_t cut = dec(f[2]);
        hmac_sha1_init(&u.h, a, g_n[0]);
        hmac_sha1_update(&u.h, b, cut);
        hmac_sha1_update(&u.h, b + cut, g_n[1] - cut);
        hmac_sha1_final(&u.h, out);
        hex(out, SHA1_LEN);
        for (size_t i = 0; i < sizeof u.h; i++)
            if (((uint8_t *)&u)[i]) { sc_put("NOT WIPED\n"); break; }
    } else if (op == 'P') {
        pbkdf2_sha1(a, g_n[0], b, g_n[1], (uint32_t)dec(f[2]), out, dec(f[3]));
        hex(out, dec(f[3]));
    } else if (op == 'E' || op == 'D' || op == 'C') {
        if (!aes_init(&u.a, a, g_n[0])) { sc_put("bad key\n"); return; }
        if (op == 'E') aes_encrypt4(&u.a, b);
        if (op == 'D') aes_decrypt4(&u.a, b);
        if (op != 'C') { hex(b, 64); return; }
        size_t cut = dec(f[3]);
        aes_cbc_decrypt(&u.a, b, c, cut);
        aes_cbc_decrypt(&u.a, b, c + cut * 16, g_n[2] / 16 - cut);
        hex(c, g_n[2]);
        hex(b, 16);
    } else if (op == 'R') {
        size_t cut = dec(f[2]);
        if (!aes_ctr_init(&u.c, a, g_n[0])) { sc_put("bad key\n"); return; }
        aes_ctr_xor(&u.c, b, cut);
        aes_ctr_xor(&u.c, b + cut, g_n[1] - cut);
        hex(b, g_n[1]);
    } else if (op == 'Q') {
        out[0] = secret_equal(a, b, g_n[0]);
        hex(out, 1);
    }
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *f[5] = {};
        int n = 0;
        for (char *s = line; *s; s++)
            if (*s == ' ') { *s = 0; if (n < 5) f[n++] = s + 1; }
        if (line[0]) command(line[0], f);
    }
    sc_flush();
    return 0;
}
