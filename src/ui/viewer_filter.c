/* src/ui/viewer_filter.c - the F3 viewer shows only the lines that match an expression, or that are warnings or errors (freestanding C23).
 *
 * The text is read through once and the place of every line found is kept, a slice of SLICE_MS at a time between the keys, so the program answers whatever
 * the size of the file is, and what is found is shown at once. What is added to a followed file, or unpacked, is read on from where the reading stopped. A line without
 * a level that begins with a blank (a stack trace) has the level of the line before it. Leaving the filter shows the whole text around the first line that was
 * on the screen. One viewer is open at a time, hence one state. */
#include "duop_classes.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_regex.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_viewer.h"
#include "i18n_slots.h"

#define SLICE_MS 15
#define SHOW_MS 100                                                    /* the count on the screen goes on this often */
#define LOOK_EVERY (256u << 10)                                        /* bytes between two looks at the clock */
#define LINE_LOOK (64u << 10)                                          /* a longer line is judged by its beginning */
#ifndef FOUND_MAX
#define FOUND_MAX (8u << 20)                                           /* lines kept, 16 bytes each */
#endif
#define TEXT_MAX 200

typedef struct Found { uint64_t off, line; } Found;

static struct {
    const ViewerDialog *v;
    Regex *re;
    bool not, plain, editing;                                          /* '!' before it; it is no expression, so it is plain text */
    int level;                                                         /* 0 all, LOG_WARN, LOG_ERROR: this bad or worse */
    char text[TEXT_MAX + 1];
    size_t len;

    Found *found;
    size_t n, cap, top;
    uint64_t in;                                                       /* the first row begins this far inside its line: viewer_wrap.c */
    bool full, done;
    bool stick, waits, moved;                                          /* at the end; the place `from` is not reached yet; scrolled since the filter began */
    uint64_t from;

    uint64_t off, line;                                                /* read so far */
    int last;                                                          /* the level of the last line */
    bool tail, tail_found;                                             /* the last line has no newline yet: it is read again when there is more */
    int tail_last;
    int64_t shown;
} g;

static bool active(void) { return g.re || g.level; }

bool viewer_filter_on(const ViewerDialog *v) { return g.v == v && active() && !v->hex_mode && !v->img_mode; }

static void redraw(const ViewerDialog *v) { ((App *)(uintptr_t)v->base.app)->need_redraw = 1; }

/* from the start; begins: there was no filter before */
static void again(const ViewerDialog *v, bool begins)
{
    if (begins) g.from = viewer_wrap_line(v);
    else if (g.moved && g.n) g.from = g.found[g.top].off;
    g.moved = false;
    g.waits = !g.stick;
    g.n = g.top = 0;
    g.in = 0;
    g.off = g.line = 0;
    g.last = 0;
    g.tail = g.full = g.done = false;
    redraw(v);
}

/* capitals in what was typed: then the case matters. \D and the like are none */
static bool has_capital(const char *s)
{
    for (; *s; s++) {
        if (*s == '\\' && s[1]) { s++; continue; }
        uint8_t c = (uint8_t)s[0], d = (uint8_t)s[1];
        if ((c >= 'A' && c <= 'Z') || (c == 0xD0 && d < 0xB0) || (c == 0xD2 && d == 0x90)) return true;
    }
    return false;
}

static void compile(const ViewerDialog *v)
{
    bool was = active();
    regex_free(g.re);
    g.re = nullptr;
    g.text[g.len] = 0;
    g.not = g.text[0] == '!';
    const char *p = g.text + g.not;
    uint32_t flags = has_capital(p) ? 0 : REGEX_NOCASE;
    g.plain = false;
    if (*p && regex_new(p, flags, &g.re) == -EINVAL) {
        g.plain = true;
        (void)regex_new(p, flags | REGEX_LITERAL, &g.re);              /* no memory: no filter, the whole text is there */
    }
    again(v, !was);
}

static bool chosen(const uint8_t *s, size_t n)
{
    if (n && s[n - 1] == '\r') n--;
    if (n > LINE_LOOK) n = LINE_LOOK;
    if (g.level) {
        size_t at, len;
        int l = log_level((const char *)s, n, &at, &len);
        if (!l && n && (s[0] == ' ' || s[0] == '\t')) l = g.last;
        g.last = l;
        if (!l || l > g.level) return false;
    }
    return !g.re || regex_search(g.re, s, n) != g.not;
}

static bool add(void)
{
    if (g.n == g.cap) {
        size_t cap = g.cap ? g.cap * 2 : 1024;
        Found *f = cap > FOUND_MAX ? nullptr : mem_realloc(g.found, cap * sizeof *f);
        if (!f) return false;
        g.found = f;
        g.cap = cap;
    }
    g.found[g.n++] = (Found){g.off, g.line};
    return true;
}

static void read_on(const ViewerDialog *v)
{
    const uint8_t *data = (const uint8_t *)(uintptr_t)v->data;
    int64_t begun = sys_clock_ms();
    size_t since = 0;
    while (g.off < v->data_len) {
        uint64_t rem = v->data_len - g.off;
        size_t n = os_mem_find_byte(data + g.off, (size_t)rem, '\n');
        int before = g.last;
        bool ok = chosen(data + g.off, n);
        if (ok && !add()) { g.full = true; break; }
        if (n >= rem) {
            g.tail = true;
            g.tail_found = ok;
            g.tail_last = before;
            break;
        }
        g.off += (uint64_t)n + 1;
        g.line++;
        since += n + 1;
        if (since < LOOK_EVERY) continue;
        since = 0;
        if (sys_clock_ms() - begun >= SLICE_MS) return;
    }
    g.done = true;
}

/* one row up or down, when a line may take more than one */
static bool row_on(const ViewerDialog *v, bool down)
{
    const uint8_t *data = (const uint8_t *)(uintptr_t)v->data;
    bool other = false;
    uint64_t begin = g.top < g.n ? g.found[g.top].off : 0, off = begin + g.in;
    if (down) {
        if (g.top >= g.n) return false;
        if (viewer_wrap_down(v, &off, &other) && !other) {
            g.in = off - begin;
            return true;
        }
        if (g.top + 1 >= g.n) return false;
        g.top++;
        g.in = 0;
        return true;
    }
    if (!g.in) {
        if (!g.top) return false;
        begin = g.found[--g.top].off;
        if (begin >= v->data_len) return true;
        off = begin + os_mem_find_byte(data + begin, (size_t)(v->data_len - begin), '\n');
        if (off == begin) return true;                                 /* an empty line */
    }
    (void)viewer_wrap_up(v, &off, &other);
    g.in = off > begin ? off - begin : 0;
    return true;
}

/* the last rows, or the line `most` if it comes before them */
static void go_last(const ViewerDialog *v, size_t most)
{
    g.in = 0;
    g.top = g.n > v->vis_rows ? g.n - v->vis_rows : 0;
    if (viewer_wrap_on() && g.n) {
        viewer_wrap_width(v, g.found[g.n - 1].line + 1);
        g.top = g.n;
        for (uint32_t i = 0; i < v->vis_rows && row_on(v, false); i++) {}
    }
    if (most > g.top) return;
    g.top = most;
    g.in = 0;
}

static void place(const ViewerDialog *v)
{
    if (g.stick) {
        go_last(v, g.n);
    } else if (g.waits && (g.done || g.off > g.from)) {
        size_t lo = 0, hi = g.n;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (g.found[mid].off < g.from) lo = mid + 1; else hi = mid;
        }
        if (lo < g.n || g.done) {
            go_last(v, lo);
            g.waits = false;
        }
    }
}

void viewer_filter_tick(void)
{
    if (!g.v || g.done || !viewer_filter_on(g.v)) return;
    size_t was = g.n;
    read_on(g.v);
    place(g.v);
    int64_t now = sys_clock_ms();
    if (!g.done && now - g.shown < SHOW_MS && was >= g.top + g.v->vis_rows) return;
    if (!g.done && was == g.n && now - g.shown < SHOW_MS) return;
    g.shown = now;
    redraw(g.v);
}

int viewer_filter_timeout(int timeout_ms) { return g.v && !g.done && viewer_filter_on(g.v) ? 0 : timeout_ms; }

void viewer_filter_data(const ViewerDialog *v, bool more)
{
    if (g.v != v || !active()) return;
    if (!more) {
        again(v, true);
        return;
    }
    if (g.tail) {
        if (g.tail_found) g.n--;
        g.last = g.tail_last;
        g.tail = false;
    }
    g.done = g.full;
}

void viewer_filter_scroll(ViewerDialog *v, int64_t delta)
{
    if (viewer_wrap_on()) {
        while (delta > 0 && row_on(v, true)) delta--;
        for (int64_t i = delta; i < 0 && row_on(v, false); i++) {}
    } else {
        int64_t to = (int64_t)g.top + delta, max = (int64_t)(g.n ? g.n - 1 : 0);
        g.top = (size_t)(to < 0 ? 0 : to > max ? max : to);
    }
    g.waits = false;
    g.moved = true;
    if (delta < 0) g.stick = false;
    redraw(v);
}

void viewer_filter_home(ViewerDialog *v)
{
    g.top = 0;
    g.in = 0;
    viewer_filter_scroll(v, -1);
}

void viewer_filter_end(ViewerDialog *v)
{
    g.stick = g.moved = true;
    g.waits = false;
    go_last(v, g.n);
    redraw(v);
}

uint64_t viewer_filter_inside(const ViewerDialog *v) { return g.v == v ? g.in : 0; }

void viewer_filter_wrapped(const ViewerDialog *v)
{
    if (g.v != v) return;
    g.in = 0;
    if (g.stick) go_last(v, g.n);
}

bool viewer_filter_row(const ViewerDialog *v, int row, uint64_t *off, uint64_t *line)
{
    size_t i = g.top + (size_t)row;
    if (i >= g.n || g.found[i].off >= v->data_len) return false;
    *off = g.found[i].off;
    *line = g.found[i].line;
    return true;
}

void viewer_filter_leave(ViewerDialog *v)
{
    if (g.v != v || !active() || !g.n || g.waits) return;
    v->top_off = g.found[g.top].off + g.in;
    v->top_line = g.found[g.top].line;
}

void viewer_filter_stop(const ViewerDialog *v)
{
    if (g.v != v) return;
    regex_free(g.re);
    mem_free(g.found);
    mem_zero(&g, sizeof g);
}

/* the whole text again when nothing is asked for any more */
static void changed(ViewerDialog *v)
{
    if (!g.level && (!g.len || (g.len == 1 && g.text[0] == '!'))) viewer_filter_leave(v);
    compile(v);
    if (!active()) g.stick = false;
}

static bool edit(ViewerDialog *v, const Event *e)
{
    uint32_t key = (uint32_t)e->key;
    if (key == KEY_ENTER || (key == KEY_BACKSPACE && !g.len)) {
        g.editing = false;
        redraw(v);
        return true;
    }
    if (key == KEY_ESC || ((e->mods & MOD_CTRL) && (e->lat | 0x20) == 'u')) {
        g.editing = key != KEY_ESC;
        g.len = 0;
    } else if (key == KEY_BACKSPACE) {
        do g.len--; while (g.len && ((uint8_t)g.text[g.len] & 0xC0) == 0x80);
    } else {
        if (key >= KEY_UP) return false;                               /* arrows and pages move in what is found */
        if (key < 0x20 || (e->mods & (MOD_CTRL | MOD_ALT))) return true;
        char u[8];
        int n = utf8_encode(key, u);
        if (g.len + (size_t)n > TEXT_MAX) return true;
        mem_copy(g.text + g.len, u, (size_t)n);
        g.len += (size_t)n;
    }
    changed(v);
    return true;
}

bool viewer_filter_key(ViewerDialog *v, const Event *e)
{
    if (v->hex_mode || v->img_mode) return false;
    if (g.v == v && g.editing) return edit(v, e);
    if (e->mods & (MOD_CTRL | MOD_ALT)) return false;
    bool mine = g.v == v;
    switch (e->lat) {
    case '/': case '&':
        g.v = v;
        g.editing = true;
        redraw(v);
        return true;
    case 'l': case 'L':
        g.v = v;
        if (g.level == LOG_ERROR && !g.re) viewer_filter_leave(v);
        mine = active();
        g.level = !g.level ? LOG_WARN : g.level == LOG_WARN ? LOG_ERROR : 0;
        again(v, !mine);
        if (!active()) g.stick = false;
        return true;
    case KEY_ESC:
        if (!mine || !active()) return false;
        viewer_filter_leave(v);
        g.level = 0;
        g.len = 0;
        compile(v);
        g.stick = false;
        return true;
    default:
        return false;
    }
}

typedef struct Line { ScreenBuffer *scr; uint32_t bg; int x, y, left; } Line;

static void put(Line *l, const char *s, uint32_t fg, int attr)
{
    if (l->left <= 0) return;
    ScreenBuffer_set_pen(l->scr, fg, l->bg, attr);
    int w = ScreenBuffer_draw_text(l->scr, l->x, l->y, s, l->left);
    l->x += w;
    l->left -= w;
}

/* "1234", "1234 56%" while the text is being read, "1234+" when there is no room for more */
static void put_count(Line *l, const ViewerDialog *v, const Theme *th)
{
    char t[48];
    size_t n = u64_to_dec(g.n, t);
    if (g.full) t[n++] = '+';
    if (!g.done && v->data_len) {
        t[n++] = ' ';
        n += u64_to_dec(g.off / (v->data_len / 100 + 1), t + n);
        t[n++] = '%';
    }
    t[n] = 0;
    bool none = g.done && !g.n;
    put(l, none ? i18n_get()->s[LS_vw_filter_none] : t, none ? th->warn_fg : th->text, ATTR_NONE);
}

bool viewer_filter_draw(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th, int room)
{
    bool on = viewer_filter_on(v);
    if (on) viewer_rows_bar(v, scr, th, (int64_t)g.top, (int64_t)v->vis_rows, (int64_t)g.n);
    if (g.v != v || !(on || g.editing)) return false;
    const LangStrings *ls = i18n_get();
    Line l = {scr, th->dialog_bg, v->base.base.x + 2, v->base.base.y + v->base.base.h - 2, room};
    if (g.editing || g.len) {
        put(&l, ls->s[LS_vw_filter], th->muted, ATTR_NONE);
        put(&l, ": ", th->muted, ATTR_NONE);
        size_t from = 0;                                               /* of a long one the end is shown */
        while (g.text[from] && utf8_display_width(g.text + from) > room / 2)
            do from++; while (((uint8_t)g.text[from] & 0xC0) == 0x80);
        put(&l, g.text + from, th->accent, ATTR_BOLD);
        if (g.editing) put(&l, "_", th->accent, ATTR_BOLD);
        put(&l, "  ", th->text, ATTR_NONE);
        if (g.plain) {
            put(&l, ls->s[LS_vw_filter_plain], th->muted, ATTR_NONE);
            put(&l, "  ", th->text, ATTR_NONE);
        }
    }
    if (g.level) {
        put(&l, ls->s[g.level == LOG_WARN ? LS_vw_level_warn : LS_vw_level_err], g.level == LOG_WARN ? th->warn_fg : th->err_fg, ATTR_BOLD);
        put(&l, "  ", th->text, ATTR_NONE);
    }
    if (on) put_count(&l, v, th);
    return true;
}
