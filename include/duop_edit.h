/* duop_edit.h - the editor on F4: the text with its undo (src/core/edit_text.c, edit_find.c), the file (src/fs/edit_file.c), the window
 * (src/ui/edit_*.c) and F4 itself (src/app/app_edit.c). Freestanding C23. */
#ifndef DUOP_EDIT_H
#define DUOP_EDIT_H
#include "duop_abi.h"
#include "duop_config.h"

#define EDIT_NONE UINT64_MAX

/* ---- the text: a table of pieces of what was read and of what was typed ---- */
typedef struct EditText EditText;

EditText *edit_text_new(char *data, size_t len);                       /* data: from mem_alloc, belongs to the text from now on; NULL: no memory, data still the caller's */
void edit_text_free(EditText *t);                                      /* NULL is fine */
uint64_t edit_len(const EditText *t);
uint64_t edit_lines(const EditText *t);                                /* newlines */
/* `del` bytes at `at` become the n bytes of s, one step of the undo; joined: part of the step before it. 0 or -ENOMEM, then nothing is changed */
DUOP_NODISCARD int edit_replace(EditText *t, uint64_t at, uint64_t del, const char *s, size_t n, bool joined);
void edit_seal(EditText *t);                                           /* what is typed next is a step of its own */
bool edit_undo(EditText *t, uint64_t *at);                             /* at: where the change is; false: nothing to undo, or no memory */
bool edit_redo(EditText *t, uint64_t *at);
bool edit_dirty(const EditText *t);                                    /* differs from what was saved last */
void edit_saved(EditText *t);

const uint8_t *edit_chunk(EditText *t, uint64_t at, size_t *n);        /* the bytes from `at` that lie together; n 0 at the end */
size_t edit_read(EditText *t, uint64_t at, void *buf, size_t n);
uint64_t edit_line_start(EditText *t, uint64_t line);                  /* of line 0, 1 ...; the end of the text when there is no such line */
uint64_t edit_line_at(EditText *t, uint64_t at);
uint64_t edit_line_end(EditText *t, uint64_t at);                      /* the newline at or behind `at`, or the end */

/* ---- searching ---- */
#define EDIT_WORD 256                                                  /* bytes of what is looked for, with the NUL */
typedef struct EditFind EditFind;
EditFind *edit_find_new(EditText *t, const char *what);                /* small letters only: any case; NULL: no memory */
void edit_find_free(EditFind *f);
uint64_t edit_find_next(EditFind *f, uint64_t from);                   /* begins at or behind `from`, or EDIT_NONE */
uint64_t edit_find_prev(EditFind *f, uint64_t before);                 /* the last one that begins in front of `before` */
int edit_replace_all(EditText *t, uint64_t from, const char *what, const char *with, uint64_t *count, uint64_t *end);      /* one step; 0 or -errno */

/* ---- the file ---- */
#define EDIT_MAX (256u << 20)
#define EDIT_BINARY 1                                                  /* edit_file_load: it has a NUL */
typedef struct EditFile {
    char path[PATH_MAX];                                               /* what is written: behind the symbolic links */
    FileStat st;                                                       /* as it was read or written last */
    bool readonly;
    char kept[PATH_MAX];                                               /* "", or where the text is after the file itself was written only partly */
} EditFile;
int edit_file_load(const char *path, EditFile *f, char **data, size_t *len);   /* 0, EDIT_BINARY or -errno (-EFBIG: more than EDIT_MAX) */
/* force: also when the file has changed since (-ESTALE) */
int edit_file_save(EditFile *f, EditText *t, bool force);
int edit_file_rescue(const EditFile *f, EditText *t, char out[PATH_MAX]);      /* <name>.save beside it, else in the home folder */
extern const char *g_edit_home;

/* ---- the window ---- */
struct App;
struct Dialog;
/* 0 and *out, EDIT_BINARY or -errno. title: the name to show; done: after the window is closed */
int EditDialog_new(struct App *app, const char *path, const char *title, void (*done)(struct App *app), struct Dialog **out);
void edit_dialog_rescue(struct Dialog *d);                             /* the program ends: a changed text goes to a file of its own */
void edit_clip_free(void);

/* ---- F4 ---- */
bool App_edit_open(struct App *app, const char *path, const char *title, void (*done)(struct App *app));      /* false: said why */
bool App_edit_internal(const struct App *app);                         /* `editor` of duoprc, else: no $EDITOR */
void App_edit_end(struct App *app);

#endif
