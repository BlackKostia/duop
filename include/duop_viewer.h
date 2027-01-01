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

/* the words in brackets at the right end of the line with the path (viewer_follow.c) */
void viewer_badge(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, const char *text, bool good);
void viewer_rows_bar(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, int64_t pos, int64_t vis, int64_t total);   /* the scroll bar beside the rows */

#endif
