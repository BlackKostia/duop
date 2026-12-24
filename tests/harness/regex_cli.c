/* Freestanding harness for src/core/regex*.c. Script on stdin: "P <flags> <pattern>" compiles ("ok" or "bad"), "T <line>" searches ("1" / "0"), "B <n>" searches
 * n times in one long line. Lines are taken as they are, bytes and all. */
#include "script_cli.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_regex.h"

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    Regex *r = nullptr;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        if (line[0] == 'P') {
            regex_free(r);
            int e = regex_new(line + 4, (uint32_t)(line[2] - '0'), &r);
            sc_put(!e ? "ok\n" : e == -EINVAL ? "bad\n" : "memory\n");
        } else {
            sc_put(!r ? "-\n" : regex_search(r, (const uint8_t *)line + 2, str_len(line + 2)) ? "1\n" : "0\n");
        }
    }
    regex_free(r);
    sc_flush();
    return 0;
}
