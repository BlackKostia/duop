/* include/duop_diff.h - line differences of two files (src/fs/text_diff.c, text_diff_file.c). Freestanding C23. */
#pragma once
#include "duop_abi.h"

#define DIFF_MAX_BYTES (64ull << 20)                          /* of either file */
#define DIFF_MAX_LINES (1u << 20)                              /* of either file */
#define DIFF_MAX_WORK (1ull << 28)                             /* steps of the search (about a second); beyond it there is no result, never half of one */

enum { DIFF_OK = 0, DIFF_SAME = 1, DIFF_BINARY = 2, DIFF_TOO_BIG = 3, DIFF_TOO_FAR = 4 };   /* or -errno */

typedef struct DiffSide {
    const uint8_t *p;                                          /* the text */
    uint64_t len;
    uint64_t *off;                                             /* off[i] .. off[i + 1): line i with its '\n' */
    uint32_t n;                                                /* lines */
} DiffSide;

typedef struct DiffHunk {                                      /* lines a .. a + an of the first file became lines b .. b + bn of the second */
    uint32_t a, an, b, bn;
    uint64_t row;                                              /* its first row side by side */
} DiffHunk;

typedef struct TextDiff {
    DiffSide s[2];
    DiffHunk *h;
    uint32_t hn;
    uint64_t rows;                                             /* rows side by side */
} TextDiff;

/* the fewest changed lines that turn s[0] into s[1] (p and len are set by the caller, the rest here): DIFF_OK, DIFF_TOO_BIG, DIFF_TOO_FAR or
 * -ENOMEM; free it in every case with text_diff_free */
int text_diff_run(TextDiff *d);
void text_diff_free(TextDiff *d);                              /* what text_diff_run allocated */

/* the files at the two paths, mapped: any DIFF_* or -errno; *where is the first differing byte for DIFF_BINARY. Only DIFF_OK leaves something to
 * text_diff_close */
int text_diff_open(const char *a, const char *b, TextDiff *d, uint64_t *where);
void text_diff_close(TextDiff *d);

/* row r side by side: the line of each file (-1 none) and the hunk it lies in (-1: the lines are equal) */
typedef struct DiffRow { int64_t line[2], hunk; } DiffRow;
DiffRow text_diff_row(const TextDiff *d, uint64_t r);

/* the window with both texts (src/ui/diff_dialog.c): takes d over (it is empty afterwards), also when there is no memory (nullptr) */
typedef struct App App;
typedef struct Dialog Dialog;
Dialog *DiffDialog_new(App *app, TextDiff *d, const char *name_a, const char *name_b);
