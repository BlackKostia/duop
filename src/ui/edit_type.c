/* src/ui/edit_type.c - what the keys of the editor write, take away, copy and undo (freestanding C23; include/duop_edit.h). */
#include "edit_window.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define COPY_MAX (64u << 20)
#define TERMINAL_MAX 75000                                             /* more than this no terminal takes into its clipboard */
#define INDENT_MAX 240

static char *g_clip;                                                   /* the same for every file that is opened */
static size_t g_clip_n;

void edit_clip_free(void)
{
    mem_free(g_clip);
    g_clip = nullptr;
    g_clip_n = 0;
}

void edit_say(EditDialog *v, int kind, const char *text)
{
    (void)str_copy(v->note, text, sizeof v->note);
    v->note_kind = kind;
}

void edit_say_error(EditDialog *v, int err) { edit_say(v, MSG_ERR, fs_errno_message(err)); }

void edit_say_number(EditDialog *v, uint16_t slot, uint64_t n)
{
    char num[24];
    num[u64_to_dec(n, num)] = 0;
    edit_say(v, MSG_OK, i18n_get()->s[slot]);
    (void)str_cat(v->note, num, sizeof v->note);
}

static void change(EditDialog *v, uint64_t at, uint64_t del, const char *s, size_t n, bool joined)
{
    int r = edit_replace(v->t, at, del, s, n, joined);
    if (r) {
        edit_say_error(v, r);
        return;
    }
    edit_go(v, at + n, false);
}

void edit_put(EditDialog *v, const char *s, size_t n, bool joined)
{
    uint64_t from = v->cur, to = v->cur;
    (void)edit_selection(v, &from, &to);
    change(v, from, to - from, s, n, joined);
}

/* a new line begins where the one before it does */
static void enter(EditDialog *v)
{
    char s[INDENT_MAX + 2];
    uint64_t from = v->cur, to = v->cur;
    (void)edit_selection(v, &from, &to);
    size_t n = 0;
    if (v->crlf) s[n++] = '\r';
    s[n++] = '\n';
    if (!v->pasting) {
        uint64_t begin = edit_line_start(v->t, edit_line_at(v->t, from));
        size_t k = edit_read(v->t, begin, s + n, from - begin < INDENT_MAX ? (size_t)(from - begin) : INDENT_MAX);
        for (size_t i = 0; i < k && (s[n] == ' ' || s[n] == '\t'); i++) n++;
    }
    edit_put(v, s, n, false);
}

static void tab(EditDialog *v)
{
    static const char blanks[] = "        ";
    if (!v->spaces || v->pasting) {
        edit_put(v, "\t", 1, false);
        return;
    }
    int64_t col = edit_col(v->t, edit_line_start(v->t, edit_line_at(v->t, v->cur)), v->cur);
    edit_put(v, blanks, (size_t)(v->unit - col % v->unit), false);
}

/* Backspace takes one character, accents and all, or what is selected; held down it is one step of the undo */
static void erase(EditDialog *v, bool back)
{
    uint64_t from, to;
    bool joined = v->erasing;
    if (!edit_selection(v, &from, &to)) {
        from = back ? edit_prev(v->t, v->cur) : v->cur;
        to = back ? v->cur : edit_next(v->t, v->cur);
        v->erasing = from < to;
    } else {
        joined = false;
    }
    if (from < to) change(v, from, to - from, nullptr, 0, joined);
}

/* what is selected, or the whole line of the cursor */
static void picked(EditDialog *v, uint64_t *from, uint64_t *to)
{
    if (edit_selection(v, from, to)) return;
    *from = edit_line_start(v->t, edit_line_at(v->t, v->cur));
    *to = edit_line_end(v->t, v->cur);
    if (*to < edit_len(v->t)) (*to)++;
}

static bool copy(EditDialog *v, uint64_t from, uint64_t to)
{
    if (from == to) return false;
    char *s = to - from > COPY_MAX ? nullptr : mem_alloc((size_t)(to - from) + 1);
    if (!s) {
        edit_say_error(v, -ENOMEM);
        return false;
    }
    mem_free(g_clip);
    g_clip = s;
    g_clip_n = edit_read(v->t, from, s, (size_t)(to - from));
    s[g_clip_n] = 0;
    if (g_clip_n <= TERMINAL_MAX) osc52_copy_text(s);
    edit_say(v, MSG_OK, i18n_get()->s[LS_ed_copied]);
    return true;
}

static void again(EditDialog *v, bool undo)
{
    uint64_t at;
    if (undo ? edit_undo(v->t, &at) : edit_redo(v->t, &at)) edit_go(v, at, false);
    else edit_say(v, MSG_INFO, i18n_get()->s[undo ? LS_ed_no_undo : LS_ed_no_redo]);
}

static bool ctrl(EditDialog *v, int key)
{
    uint64_t from, to;
    switch (key) {
    case 'z': again(v, true); return true;
    case 'y': again(v, false); return true;
    case 'c':
        picked(v, &from, &to);
        (void)copy(v, from, to);
        return true;
    case 'x': case 'k':
        picked(v, &from, &to);
        if (copy(v, from, to)) change(v, from, to - from, nullptr, 0, false);
        return true;
    case 'v':
        if (g_clip_n) edit_put(v, g_clip, g_clip_n, false);
        return true;
    case 'a':
        v->mark = 0;
        v->cur = edit_len(v->t);
        return true;
    default: return false;
    }
}

bool edit_type_key(EditDialog *v, const Event *e)
{
    char s[8];
    bool letter = e->key >= 0x20 && e->key < KEY_UP && !(e->mods & (MOD_CTRL | MOD_ALT));
    if (e->key != KEY_BACKSPACE && e->key != KEY_DELETE) v->erasing = false;
    if (letter) {
        edit_put(v, s, (size_t)utf8_encode((uint32_t)e->key, s), false);
        return true;
    }
    if (v->pasting && e->key != KEY_ENTER && e->key != KEY_TAB) return true;      /* no pasted byte is a command */
    if (!v->pasting) edit_seal(v->t);
    if (e->mods & MOD_CTRL && e->lat < KEY_UP) return ctrl(v, e->lat);
    switch (e->key) {
    case KEY_ENTER: enter(v); return true;
    case KEY_TAB: tab(v); return true;
    case KEY_BACKSPACE: erase(v, true); return true;
    case KEY_DELETE: erase(v, false); return true;
    default: return false;
    }
}
