/* src/ui/viewer_wrap.c - W: lines of the F3 text view that are longer than the window go on in the next row (freestanding C23).
 *
 * The place of the view (top_off) may then lie inside a line: it is where a row begins. A row ends after the last blank that fits, or at the edge when
 * there is none. Only what is on the screen is read, so a file that is one endless line is as quick as any other: going up in a line longer than
 * LOOK_BACK the rows are counted from there and may break elsewhere than on the way down; no text is left out. The choice stays for the next file. */
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "duop_viewer.h"

#define LOOK_BACK (64u << 10)                                          /* a line is looked through this far back */
#define COLOURED (32u << 10)                                           /* the colours of a row know this much of its line */
#define ROW_MAX (16u << 10)                                            /* bytes of a row, were they all without width */
#define AHEAD 64                                                       /* and this much after the row */

static struct {
    bool set, on;                                                      /* W was pressed: on; else duoprc says */
    int cols;
} g;

static struct {                                                        /* the line that is being drawn, as it is shown */
    const uint8_t *src;                                                /* where text begins; null: nothing yet */
    size_t raw, n, mark_raw, mark_n;                                   /* read and written so far; a row begins at the mark */
    char text[COLOURED + 16];
} d;

bool viewer_wrap_on(void) { return g.set ? g.on : g_cfg_wrap_lines != 0; }

void viewer_wrap_width(const ViewerDialog *v, uint64_t last_line)
{
    char num[32];
    int nw = (int)u64_to_dec(last_line, num);
    g.cols = v->base.base.w - 6 - (nw < 5 ? 5 : nw);
    if (g.cols < 1) g.cols = 1;
}

/* the bytes of the row that begins at s, at least one; it ends before a newline */
static size_t row_len(const uint8_t *s, size_t len)
{
    int col = 0;
    size_t i = 0, brk = 0;
    bool word = false;
    while (i < len && s[i] != '\n' && i < ROW_MAX) {
        char one[8];
        size_t n;
        int w;
        size_t k = viewer_letter(s + i, len - i, one, &n, &w);
        bool blank = s[i] == ' ' || s[i] == '\t';
        if (col && col + w > g.cols) {
            if (!blank) return brk ? brk : i;
            i += k;                                                    /* the blank between two words is not seen at the edge */
            while (i < len && s[i] == '\r') i++;
            return i;
        }
        i += k;
        col += w;
        word = word || !blank;
        if (blank && word) brk = i;                                    /* not in the indent: a long word stays beside it */
    }
    return i;
}

/* where the next row begins; *ends: it is another line */
static uint64_t next_row(const ViewerDialog *v, uint64_t off, bool *ends)
{
    const uint8_t *data = (const uint8_t *)(uintptr_t)v->data;
    off += row_len(data + off, (size_t)(v->data_len - off));
    *ends = off < v->data_len && data[off] == '\n';
    return off + *ends;
}

/* the line of off begins here, or the look back ends; off itself when it is a beginning */
static uint64_t line_begin(const ViewerDialog *v, uint64_t off, uint64_t look)
{
    const uint8_t *data = (const uint8_t *)(uintptr_t)v->data;
    uint64_t p = off, stop = off > look ? off - look : 0;
    while (p > stop && data[p - 1] != '\n') p--;
    if (p && p == stop)
        for (int i = 0; i < 3 && (data[p] & 0xC0) == 0x80; i++) p++;               /* not inside a letter */
    return p;
}

bool viewer_wrap_down(const ViewerDialog *v, uint64_t *off, bool *other)
{
    if (!v->data || *off >= v->data_len) return false;
    uint64_t to = next_row(v, *off, other);
    if (to >= v->data_len) return false;
    *off = to;
    return true;
}

bool viewer_wrap_up(const ViewerDialog *v, uint64_t *off, bool *other)
{
    if (!v->data || !*off) return false;
    const uint8_t *data = (const uint8_t *)(uintptr_t)v->data;
    *other = data[*off - 1] == '\n';
    uint64_t at = line_begin(v, *off - *other, LOOK_BACK);
    for (;;) {
        bool ends;
        uint64_t to = next_row(v, at, &ends);
        if (to >= *off) break;
        at = to;
    }
    *off = at;
    return true;
}

bool viewer_wrap_scroll(ViewerDialog *v, bool down)
{
    bool other;
    uint64_t off = v->top_off;
    if (!(down ? viewer_wrap_down(v, &off, &other) : viewer_wrap_up(v, &off, &other))) return false;
    v->top_off = off;
    if (other && down) v->top_line++;
    if (other && !down && v->top_line) v->top_line--;
    return true;
}

void viewer_wrap_end(ViewerDialog *v)
{
    bool closed = ((const uint8_t *)(uintptr_t)v->data)[v->data_len - 1] == '\n';
    viewer_wrap_width(v, v->total_lines);
    v->top_off = v->data_len;
    v->top_line = v->total_lines - !closed;
    for (uint32_t i = 0; i < v->vis_rows && viewer_wrap_scroll(v, false); i++) {}
}

uint64_t viewer_wrap_line(const ViewerDialog *v) { return v->data && v->top_off < v->data_len ? line_begin(v, v->top_off, v->top_off) : v->top_off; }

void viewer_wrap_toggle(ViewerDialog *v)
{
    g.on = !viewer_wrap_on();
    g.set = true;
    viewer_sideways_home(v);
    v->top_off = viewer_wrap_line(v);
    viewer_filter_wrapped(v);
    if (viewer_follow_live(v)) viewer_end(v);
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
}

/* the line from src on is written out until raw bytes of it are read: how much that is. false: there is no room */
static bool write_out(size_t len, size_t raw, size_t *n)
{
    while (d.raw < raw && d.raw < len) {
        if (d.n + 8 > sizeof d.text) return false;
        size_t k;
        int w;
        d.raw += viewer_letter(d.src + d.raw, len - d.raw, d.text + d.n, &k, &w);
        d.n += k;
    }
    *n = d.n;
    return true;
}

/* one row: the bytes at s, of the line that begins at line; what is before them is known from the row above, or read now */
static void draw_row(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, int x, int y, const uint8_t *line, const uint8_t *s, size_t len)
{
    const uint8_t *data = (const uint8_t *)(uintptr_t)v->data;
    size_t rest = (size_t)(data + v->data_len - s), from = 0, to = 0;
    size_t more = os_mem_find_byte(s, rest < len + AHEAD ? rest : len + AHEAD, '\n');
    bool known = d.src && s > d.src && d.mark_raw == (size_t)(s - d.src);
    if (known) {
        d.raw = d.mark_raw;
        d.n = from = d.mark_n;
    } else {
        d.src = line;
        d.raw = d.n = 0;
        known = write_out((size_t)(s - line), (size_t)(s - line), &from);
    }
    if (!known || !write_out((size_t)(s - d.src) + len, (size_t)(s - d.src) + len, &to)) {
        d.src = s;                                                     /* far inside an endless line: as if it began here */
        d.raw = d.n = from = 0;
        (void)write_out(len, len, &to);
    }
    d.mark_raw = (size_t)(s - d.src) + len;
    d.mark_n = to;
    size_t all = to;
    (void)write_out((size_t)(s - d.src) + more, (size_t)(s - d.src) + more, &all);
    d.text[d.n] = 0;
    syntax_draw_part(scr, x, y, d.text, from, to - from, g.cols, (const char *)v->path, th, th->dialog_bg);
}

int64_t viewer_wrap_render(ViewerDialog *v, ScreenBuffer *scr, const Theme *th, int rows)
{
    uintptr_t self = (uintptr_t)v;
    const Widget *w = (const Widget *)self;
    bool chosen = viewer_filter_on(v);
    uint64_t off = v->top_off, no = v->top_line, last = no + (uint64_t)rows, at;
    int was = g.cols, next = 0;
    if (v->total_lines < last) last = v->total_lines;
    for (int row = rows; chosen && row-- > 0;)
        if (viewer_filter_row(v, row, &at, &last)) { last++; break; }
    viewer_wrap_width(v, last);
    if (was != g.cols && !chosen && viewer_follow_live(v)) {           /* the window has another width: the end stays on the screen */
        viewer_end(v);
        off = v->top_off;
        no = v->top_line;
    }
    if (chosen) {
        if (!viewer_filter_row(v, next++, &off, &no)) return (int64_t)off;
        off += viewer_filter_inside(v);
    }
    const uint8_t *data = (const uint8_t *)(uintptr_t)v->data;
    const int numw = w->w - 5 - g.cols;
    uint64_t line = line_begin(v, off < v->data_len ? off : v->data_len, COLOURED);
    bool begins = !off || off > v->data_len || data[off - 1] == '\n';
    d.src = nullptr;
    for (int row = 0; row < rows && off < v->data_len; row++) {
        bool ends;
        char num[32];
        uint64_t to = next_row(v, off, &ends);
        num[0] = 0;
        if (begins) (void)u64_to_dec(no + 1u, num);
        ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
        ScreenBuffer_draw_text_pad(scr, w->x + 2, w->y + 2 + row, num, numw);
        draw_row(v, scr, th, w->x + 3 + numw, w->y + 2 + row, data + line, data + off, (size_t)(to - off) - ends);
        off = to;
        begins = ends;
        if (!ends) continue;
        no++;
        if (chosen && !viewer_filter_row(v, next++, &off, &no)) break;
        line = off;
        d.src = nullptr;
    }
    return (int64_t)off;
}
