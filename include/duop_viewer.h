/* duop_viewer.h - reading logs in the F3 viewer: lines that match, levels, compressed files (src/ui/viewer_filter.c, viewer_unpack.c, log_level.c). One viewer is open at a time, so each part keeps the state of one. */
#ifndef DUOP_VIEWER_H
#define DUOP_VIEWER_H
#include "duop_ui.h"

/* ---- the level of a line of a log, whatever its format ---- */
enum { LOG_NONE, LOG_ERROR, LOG_WARN, LOG_INFO, LOG_DEBUG };
#define LOG_LOOK 512                       /* the level is looked for in this much of a line */
int log_level(const char *s, size_t n, size_t *at, size_t *len);     /* s[*at .. *at + *len) is the word that says so (*len 0: no word) */

/* ---- only the lines that match an expression or have a level ---- */
bool viewer_filter_on(const ViewerDialog *v);                          /* the text view shows chosen lines only */
bool viewer_filter_key(ViewerDialog *v, const Event *e);               /* '/' '&' L, and every key of the line being typed */
void viewer_filter_scroll(ViewerDialog *v, int64_t delta);
void viewer_filter_home(ViewerDialog *v);
void viewer_filter_end(ViewerDialog *v);                               /* and stays there while lines are found */
bool viewer_filter_row(const ViewerDialog *v, int row, uint64_t *off, uint64_t *line);   /* what the row shows; false: nothing */
uint64_t viewer_filter_inside(const ViewerDialog *v);                  /* the first row begins this far inside its line */
void viewer_filter_wrapped(const ViewerDialog *v);                     /* lines are wrapped from now on, or no longer */
void viewer_filter_data(const ViewerDialog *v, bool more);             /* the text has changed; more: something was added to the end only */
void viewer_filter_leave(ViewerDialog *v);                             /* the place in the whole text becomes that of the first line shown */
void viewer_filter_stop(const ViewerDialog *v);
bool viewer_filter_draw(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, int room);   /* the line of the filter instead of the hint: true when there is one */
void viewer_filter_tick(void);
int viewer_filter_timeout(int timeout_ms);

/* ---- a compressed file shown unpacked ---- */
bool viewer_unpack_start(ViewerDialog *v, const char *path);           /* false: it is no compressed file (or it cannot be unpacked): show it as it is */
bool viewer_unpack_on(const ViewerDialog *v);
bool viewer_unpack_key(ViewerDialog *v, const Event *e);               /* Z: packed or unpacked */
void viewer_unpack_stop(const ViewerDialog *v);
void viewer_unpack_draw(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th);
void viewer_unpack_tick(void);

/* ---- lines longer than the window (viewer_sideways.c) ---- */
#define VIEWER_LINE 4096                   /* bytes of a line on the screen */
void viewer_sideways(ViewerDialog *v, bool right);                     /* the text moves by half a window, as far as a line on show goes on */
void viewer_sideways_home(const ViewerDialog *v);
void viewer_sideways_begin(const ViewerDialog *v);                     /* a frame begins: no line goes on yet */
void viewer_sideways_line(const uint8_t *src, size_t len, int cols, char line[VIEWER_LINE]);     /* what the window shows of a line, and a little more */
size_t viewer_letter(const uint8_t *s, size_t len, char out[8], size_t *n, int *w);     /* one letter into out, what cannot be shown replaced; *w: its columns. The bytes read */

/* ---- or going on in the next row (viewer_wrap.c): top_off is then the beginning of a row ---- */
bool viewer_wrap_on(void);
void viewer_wrap_toggle(ViewerDialog *v);
bool viewer_wrap_scroll(ViewerDialog *v, bool down);                   /* one row; false: there is none */
bool viewer_wrap_down(const ViewerDialog *v, uint64_t *off, bool *other);     /* the row after the one at *off; *other: of another line */
bool viewer_wrap_up(const ViewerDialog *v, uint64_t *off, bool *other);
void viewer_wrap_end(ViewerDialog *v);                                 /* the last rows of a text that is not empty; total_lines is known */
void viewer_wrap_width(const ViewerDialog *v, uint64_t last_line);     /* rows are as wide as this line number leaves room for */
uint64_t viewer_wrap_line(const ViewerDialog *v);                      /* where the line of top_off begins */
int64_t viewer_wrap_render(ViewerDialog *v, ScreenBuffer *scr, const Theme *th, int rows);     /* where the text on the screen ends */

/* the words in brackets at the right end of the line with the path (viewer_follow.c) */
void viewer_badge(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, const char *text, bool good);
void viewer_rows_bar(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, int64_t pos, int64_t vis, int64_t total);   /* the scroll bar beside the rows */

#endif
