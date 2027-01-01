/* src/ui/viewer_sideways.c - lines of the F3 text view that are longer than the window: Left and Right (freestanding C23).
 *
 * The place counts in columns of the screen, so wide and combining letters are never cut in two. Only as much of a line is read as is needed to draw it. */
#include "duop_classes.h"
#include "duop_string.h"
#include "duop_viewer.h"

#define BEYOND 64                                                      /* columns behind the edge that the colours of the syntax may need */

static struct {
    const ViewerDialog *v;
    uint64_t left;
    int step;                                                          /* half of the window */
    bool more;                                                         /* a line on the screen goes on behind the right edge */
} g;

void viewer_sideways(ViewerDialog *v, bool right)
{
    if (v->hex_mode || g.v != v || (right ? !g.more : !g.left)) return;
    uint64_t step = g.step > 0 ? (uint64_t)g.step : 1;
    g.left = right ? g.left + step : g.left > step ? g.left - step : 0;
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
}

void viewer_sideways_home(const ViewerDialog *v)
{
    if (g.v == v) g.left = 0;
}

void viewer_sideways_begin(const ViewerDialog *v)
{
    if (g.v != v) g.left = 0;
    g.v = v;
    g.more = false;
}

/* one letter of s into out, what cannot be shown replaced; *w: its columns. The bytes read */
static size_t letter(const uint8_t *s, size_t len, char out[8], size_t *n, int *w)
{
    uint8_t c = s[0];
    *n = *w = 0;
    if (c == '\r') return 1;
    if (c == '\t') {
        out[0] = out[1] = ' ';
        *n = 2;
        *w = 2;
        return 1;
    }
    size_t all = c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    out[(*n)++] = c ? (char)c : '.';
    while (*n < all && *n < len && (s[*n] & 0xC0) == 0x80) {
        out[*n] = (char)s[*n];
        (*n)++;
    }
    out[*n] = 0;
    *w = c < 0x80 ? 1 : utf8_display_width(out);
    return *n;
}

void viewer_sideways_line(const uint8_t *src, size_t len, int cols, char line[VIEWER_LINE])
{
    uint64_t col = 0, end = g.left + (uint64_t)(cols > 0 ? cols : 0);
    size_t at = 0;
    g.step = cols / 2;
    for (size_t i = 0; i < len && at < VIEWER_LINE - 16 && col < end + BEYOND;) {
        char one[8];
        size_t n;
        int w;
        i += letter(src + i, len - i, one, &n, &w);
        if (col >= g.left) {
            mem_copy(line + at, one, n);
            at += n;
        } else if (col + (uint64_t)w > g.left) {                       /* half of it is on the screen */
            line[at++] = ' ';
        }
        col += (uint64_t)w;
        if (col > end) g.more = true;
    }
    line[at] = 0;
}
