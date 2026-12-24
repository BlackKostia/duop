/* Freestanding harness for src/core/edit_text.c and edit_find.c. Script on stdin, one command a line; `\n`, `\r` and `\\` in texts, `\-` is nothing:
 *   N <text>             a new text                       R <at> <del> <joined> <text>   edit_replace
 *   S seal  U undo  Y redo  V saved                       F <from> <what>  B <before> <what>   next / previous place
 *   A <from> <what>|<with>   replace all                  L <n>  start of line n     E <at>  line of `at` and its end
 * Every command answers a line; after N R U Y A the whole text follows, escaped, with its length, newlines and whether it is dirty. M <n>: the n-th
 * allocation from now on fails. */
#include "script_cli.h"
#include "duop_edit.h"
#include "duop_oop.h"
#include "duop_pal.h"

static int64_t g_fail = -1;
static void *lab_alloc(size_t n) { return g_fail >= 0 && !g_fail-- ? nullptr : mem_alloc(n); }
static void *lab_realloc(void *p, size_t n) { return g_fail >= 0 && !g_fail-- ? nullptr : mem_realloc(p, n); }
#define mem_alloc lab_alloc
#define mem_realloc lab_realloc
#include "edit_text.c"                                                 /* from src/core, or the mutant's folder */
#include "edit_find.c"
#undef mem_alloc
#undef mem_realloc

static size_t plain(char *s)
{
    char *o = s, *b = s;
    for (; *s; s++) {
        if (*s != '\\') { *o++ = *s; continue; }
        s++;
        if (*s == 'n') *o++ = '\n';
        else if (*s == 'r') *o++ = '\r';
        else if (*s == '\\') *o++ = '\\';
    }
    *o = 0;
    return (size_t)(o - b);
}

static void say_num(uint64_t n)
{
    char b[24];
    b[u64_to_dec(n, b)] = 0;
    sc_put(b);
    sc_put(" ");
}

static uint64_t num(char **p)
{
    uint64_t n = 0;
    while (**p >= '0' && **p <= '9') n = n * 10 + (uint64_t)(*(*p)++ - '0');
    if (**p == ' ') (*p)++;
    return n;
}

static void tell(EditText *t)
{
    size_t n;
    say_num(edit_len(t));
    say_num(edit_lines(t));
    say_num(edit_dirty(t));
    for (uint64_t at = 0;; at += n) {
        const uint8_t *s = edit_chunk(t, at, &n);
        if (!n) break;
        for (size_t i = 0; i < n; i++) {
            char c[2] = {(char)s[i], 0};
            sc_put(c[0] == '\n' ? "\\n" : c[0] == '\r' ? "\\r" : c[0] == '\\' ? "\\\\" : c);
        }
    }
    sc_put("\n");
}

static void place(uint64_t at) { if (at == EDIT_NONE) sc_put("- "); else say_num(at); }

static void one(EditText **t, char *line)
{
    char *p = line + 2, *bar;
    uint64_t at = 0, n = 0;
    EditFind *f;
    switch (line[0]) {
    case 'N': {
        edit_text_free(*t);
        size_t len = plain(p);
        char *d = mem_alloc(len + 1);
        mem_copy(d, p, len);
        *t = edit_text_new(d, len);
        break;
    }
    case 'R': {
        uint64_t del;
        at = num(&p), del = num(&p), n = num(&p);
        sc_put(edit_replace(*t, at, del, p, plain(p), n != 0) ? "memory " : "ok ");
        break;
    }
    case 'S': edit_seal(*t); return;
    case 'V': edit_saved(*t); return;
    case 'M': g_fail = (int64_t)num(&p); return;
    case 'U': sc_put(edit_undo(*t, &at) ? "ok " : "no "); say_num(at); break;
    case 'Y': sc_put(edit_redo(*t, &at) ? "ok " : "no "); say_num(at); break;
    case 'F': case 'B':
        at = num(&p);
        (void)plain(p);
        f = edit_find_new(*t, p);
        place(line[0] == 'F' ? edit_find_next(f, at) : edit_find_prev(f, at));
        edit_find_free(f);
        sc_put("\n");
        return;
    case 'A':
        at = num(&p);
        for (bar = p; *bar != '|'; bar++) {}
        *bar++ = 0;
        (void)plain(p);
        (void)plain(bar);
        sc_put(edit_replace_all(*t, at, p, bar, &n, &at) ? "memory " : "ok ");
        say_num(n);
        break;
    case 'L': say_num(edit_line_start(*t, num(&p))); sc_put("\n"); return;
    case 'E': at = num(&p); say_num(edit_line_at(*t, at)); say_num(edit_line_end(*t, at)); sc_put("\n"); return;
    default: return;
    }
    tell(*t);
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    EditText *t = nullptr;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) one(&t, line);
    edit_text_free(t);
    sc_flush();
    return 0;
}
