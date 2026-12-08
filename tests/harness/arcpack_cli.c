/* Freestanding harness for arc_pack (src/fs/arc_pack*.c, tar_write.c, zip_write.c). Script on stdin, TAB-separated:
 *   P <dst> <format 0 tar / 1 tgz / 2 zip> <level> <flags> <mtime> <base> <name> [<name> ...]
 *      -> "P rc=<r> files=<n> dirs=<n> links=<n> bytes=<in> skipped=<n> changed=<n> err=<first error> out=<bytes written>"
 *   H <size> <uid> <mtime> <type> <mode> <name> <link>   one tar header with no data (the sizes the writer must express) -> the header bytes as hex
 *   F <name>   the format arc_pack_format picks from the name -> "F <format or -1>"
 *   X [<pattern> ...]   the exclude patterns of the P lines that follow (none: no patterns)
 *   K <count>   the hard-link table alone: count pseudo-random (dev, ino) keys added, then looked up -> "K found=<n> right=<n> missing=<n>" */
#include "script_cli.h"
#include "duop_arcpack.h"
#include "duop_arcpack_int.h"
#include "duop_pal.h"

static int split_tabs(char *line, char **f, int max)
{
    int n = 0;
    while (*line && n < max) {
        f[n++] = line;
        while (*line && *line != '\t') line++;
        if (*line) *line++ = 0;
    }
    return n;
}

static uint64_t num(const char *s)
{
    uint64_t v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (uint64_t)(*s - '0');
    return v;
}

static int64_t snum(const char *s) { return *s == '-' ? -(int64_t)num(s + 1) : (int64_t)num(s); }

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    os_fault_guard_install();
    static char names[1 << 20], excl[1 << 16];
    bool have_excl = false;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char *f[256];
        int n = split_tabs(line, f, 256);
        if (n >= 8 && f[0][0] == 'P') {
            ArcPackOpts o = {(uint32_t)num(f[2]), (uint32_t)num(f[3]), (uint32_t)num(f[4]), 0, (int64_t)num(f[5]), have_excl ? excl : nullptr, nullptr, nullptr};
            size_t k = 0;
            for (const char *p = f[6]; *p; p++) names[k++] = *p;
            names[k++] = 0;
            for (int i = 7; i < n; i++) {
                for (const char *p = f[i]; *p; p++) names[k++] = *p;
                names[k++] = 0;
            }
            ArcPackReport r = {0};
            intptr_t rc = arc_pack(f[1], names, (uint32_t)(n - 7), &o, &r);
            sc_put("P rc="); sc_num(rc); sc_put(" files="); sc_num((int64_t)r.files); sc_put(" dirs="); sc_num((int64_t)r.dirs);
            sc_put(" links="); sc_num((int64_t)r.links); sc_put(" bytes="); sc_num((int64_t)r.bytes_in); sc_put(" skipped="); sc_num((int64_t)r.skipped);
            sc_put(" changed="); sc_num((int64_t)r.changed); sc_put(" err="); sc_num(r.first_error); sc_put(" out="); sc_num((int64_t)r.bytes_out);
            sc_put(" excluded="); sc_num((int64_t)r.excluded); sc_put("\n");
        } else if (n >= 2 && f[0][0] == 'K') {
            PackLinks t = {0};
            uint32_t cnt = (uint32_t)num(f[1]);
            uint64_t x = 0x2545F4914F6CDD1Dull, found = 0, right = 0, missing = 0;
            char nm[24];
            for (int pass = 0; pass < 3; pass++) {                     /* add, look up, look up keys never added */
                x = 0x2545F4914F6CDD1Dull + (uint64_t)(pass == 2);
                for (uint32_t i = 0; i < cnt; i++) {
                    x = x * 6364136223846793005ull + 1442695040888963407ull;
                    uint64_t dev = (x >> 60) & 3, ino = x >> 8;
                    nm[0] = 'n';
                    nm[1 + u64_to_dec(i, nm + 1)] = 0;
                    if (pass == 0) pack_link_add(&t, dev, ino, nm);
                    const char *got = pass ? pack_link_find(&t, dev, ino) : nullptr;
                    if (pass == 1) {
                        found += got != nullptr;
                        right += got && !str_cmp(got, nm);
                    }
                    if (pass == 2) missing += got == nullptr;
                }
            }
            pack_links_free(&t);
            sc_put("K found="); sc_num((int64_t)found); sc_put(" right="); sc_num((int64_t)right); sc_put(" missing="); sc_num((int64_t)missing); sc_put("\n");
        } else if (n >= 1 && f[0][0] == 'X' && !f[0][1]) {
            size_t k = 0;
            for (int i = 1; i < n; i++) {
                for (const char *p = f[i]; *p; p++) excl[k++] = *p;
                excl[k++] = 0;
            }
            excl[k] = 0;
            have_excl = n > 1;
        } else if (n >= 2 && f[0][0] == 'F') {
            sc_put("F ");
            sc_num(arc_pack_format(f[1]));
            sc_put("\n");
        } else if (n >= 7 && f[0][0] == 'H') {
            uint8_t hdr[2048];
            size_t len = arc_pack_tar_header_test(hdr, sizeof hdr, num(f[1]), (uint32_t)num(f[2]), snum(f[3]), f[4][0], (uint32_t)num(f[5]), f[6], n >= 8 ? f[7] : "");
            static const char hex[] = "0123456789abcdef";
            sc_put("H ");
            for (size_t i = 0; i < len; i++) {
                char t[3] = {hex[hdr[i] >> 4], hex[hdr[i] & 15], 0};
                sc_put(t);
            }
            sc_put("\n");
        }
        sc_flush();
    }
    sc_flush();
    return 0;
}
