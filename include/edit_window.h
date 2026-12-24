/* edit_window.h - (not duop_*.h: those compile without build/duop_classes.h) what the parts of the editor's window share (src/ui/edit_*.c). */
#ifndef EDIT_WINDOW_H
#define EDIT_WINDOW_H
#include "duop_app.h"
#include "duop_classes.h"
#include "duop_edit.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define EDIT_TAB 4                                                     /* columns to the next stop */

enum { ASK_NOTHING, ASK_FIND, ASK_REPLACE, ASK_WITH, ASK_EACH, ASK_LINE, ASK_CLOSE, ASK_STALE };

typedef struct EditDialog {
    Dialog base;
    EditText *t;
    EditFile f;
    char title[PATH_MAX];
    void (*done)(App *app);
    uint64_t cur, mark, top;                                           /* mark: the other end of what is selected, or EDIT_NONE; top: the first line shown */
    int64_t left, want;                                                /* the first column shown; the column Up and Down keep to, or -1 */
    bool crlf, spaces;                                                 /* Enter and Tab write what the file has */
    int unit;
    bool pasting, erasing, closing, wrapped;                           /* erasing: the last key was Backspace or Delete; closing: once it is saved */
    int64_t drawn;
    int ask;
    char in[EDIT_WORD], find[EDIT_WORD], with[EDIT_WORD];              /* the line being typed, what was looked for last, what it becomes */
    char note[PATH_MAX + 256];
    int note_kind;                                                     /* MSG_* */
} EditDialog;

typedef struct EditChar { uint32_t cp, len; int w; } EditChar;         /* len 0: the end; '\n' has both bytes of CR LF; w -1: a tab, cp 0: no character */

/* edit_move.c */
EditChar edit_char(EditText *t, uint64_t at);
uint64_t edit_next(EditText *t, uint64_t at);
uint64_t edit_prev(EditText *t, uint64_t at);
int64_t edit_col(EditText *t, uint64_t begin, uint64_t at);            /* the column of `at` in the line that begins at `begin` */
uint64_t edit_at_col(EditText *t, uint64_t begin, int64_t col);
bool edit_selection(const EditDialog *v, uint64_t *from, uint64_t *to);
void edit_go(EditDialog *v, uint64_t at, bool select);
bool edit_move_key(EditDialog *v, const Event *e);                     /* arrows, pages, words, with Shift too */
int edit_rows(const EditDialog *v);

/* edit_type.c */
void edit_say(EditDialog *v, int kind, const char *text);
void edit_say_error(EditDialog *v, int err);
void edit_say_number(EditDialog *v, uint16_t slot, uint64_t n);
void edit_put(EditDialog *v, const char *s, size_t n, bool joined);    /* instead of what is selected */
bool edit_type_key(EditDialog *v, const Event *e);                     /* letters, Enter, Tab, Backspace, Delete, undo and the clipboard */

/* edit_prompt.c */
void edit_ask(EditDialog *v, int what);
bool edit_ask_key(EditDialog *v, const Event *e);                      /* every key while something is asked */
void edit_find_go(EditDialog *v, bool back);                           /* the next or the last place of v->find */
void edit_ask_draw(const EditDialog *v, ScreenBuffer *scr, const Theme *th, int y);

/* edit_draw.c */
void EditDialog_render(Widget *self, void *screen, void *theme);
int edit_gutter(const EditDialog *v);

/* edit_dialog.c */
void edit_save(EditDialog *v, bool force);
void edit_close(EditDialog *v);                                        /* v is gone after it */

#endif
