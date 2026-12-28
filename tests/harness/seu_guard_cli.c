/* Freestanding harness for src/fs/seu_guard.c: prints the 16-hex fingerprint of each NUL/newline-terminated argument.
 * Each argv (from the 1st on) is one string to fingerprint; a line "<hex>" is printed per argument, in order. */
#include "duop_seu.h"
#include "duop_pal.h"

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)envp; (void)auxv;
    char out[17];
    for (int a = 1; a < argc; a++) {
        uint64_t h = seu_fingerprint(argv[a]);
        for (int sh = 60, i = 0; sh >= 0; sh -= 4, i++) out[i] = "0123456789abcdef"[(h >> sh) & 15];
        out[16] = '\n';
        (void)os_write(1, out, 17);
    }
    return 0;
}
