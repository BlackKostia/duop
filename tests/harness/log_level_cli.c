/* Freestanding harness for src/ui/log_level.c: for every line of stdin "<level> <the word>" */
#include "script_cli.h"
#include "duop_oop.h"
#include "duop_viewer.h"

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        size_t n = str_len(line), at, len;
        char *copy = mem_alloc(n + 1);                                 /* the end of the line is the end of the block: valgrind and MEMCHECK see a read behind it */
        if (!copy) return 1;
        mem_copy(copy, line, n);
        sc_num(log_level(copy, n, &at, &len));
        sc_put(" ");
        copy[at + len < n ? at + len : n] = 0;
        sc_put(len ? copy + at : "-");
        sc_put("\n");
        mem_free(copy);
    }
    sc_flush();
    return 0;
}
