/* src/ui/term_pane.c - Embedded bottom PTY terminal pane (Ctrl+`): VT buffer, ANSI escape
 * stripper, PTY spawn / CWD sync / non-blocking poll read, and bordered pane rendering
 * (freestanding C23; replaces src/ui/term_pane.s, kept as tests/harness/term_pane_reference.s). */
#include "duop_app.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct { uint64_t cp, len; } Utf8Dec;
Utf8Dec utf8_decode(const char *s);
int utf8_char_width(uint32_t cp);

#define TERM_COLS 160
#define TERM_ROWS 48
#define TERM_CELLS (TERM_COLS * TERM_ROWS)

int32_t g_term_visible;
int32_t g_term_inited;
int32_t g_term_fd;

static int32_t g_term_pid;
static int32_t g_term_cx;
static int32_t g_term_cy;
static int32_t g_term_esc;
static uint32_t g_term_arg;                                            /* the number of a CSI sequence */
static int32_t g_term_vis_w;
static uint32_t *g_term_buf;                                            /* a code point for each cell, CELL_WIDE_TAIL after a wide one */
static uint8_t g_term_utf8[5], g_term_utf8_n;                          /* the bytes so far of a character that came in parts */
static char g_term_last_cwd[4096];
static bool g_term_used, g_term_line;                                  /* a key was sent; the line of the shell has something typed on it */
static uint32_t g_term_prompt;                                         /* what its prompt ends with */

int term_height(int main_h)
{
    if (!g_term_visible || main_h < 9) return 0;
    int h = main_h / 3;
    return h >= 6 ? h : 6;
}

static void term_blank(uint32_t *cell, int n)
{
    while (n-- > 0) *cell++ = ' ';
}

static void term_scroll_up(void)
{
    if (!g_term_buf) return;
    mem_move(g_term_buf, g_term_buf + TERM_COLS, TERM_COLS * (TERM_ROWS - 1) * sizeof *g_term_buf);
    term_blank(g_term_buf + TERM_COLS * (TERM_ROWS - 1), TERM_COLS);
}

/* the cells [from, to) of the line of the cursor get new text: of a wide character that loses one half the other one goes as well */
static uint32_t *term_cut(int from, int to)
{
    uint32_t *row = g_term_buf + g_term_cy * TERM_COLS;
    if (row[from] == CELL_WIDE_TAIL) row[from - 1] = ' ';
    if (to < TERM_COLS && row[to] == CELL_WIDE_TAIL) row[to] = ' ';
    return row + from;
}

static void term_lf(void)
{
    g_term_cx = 0;
    g_term_cy++;
    if (g_term_cy >= TERM_ROWS) {
        term_scroll_up();
        g_term_cy = TERM_ROWS - 1;
    }
}

/* CSI K: 0 from the cursor on, 1 up to the cursor, 2 the whole line */
static void term_erase(uint32_t what)
{
    if (!g_term_buf || what > 2) return;
    int from = what ? 0 : g_term_cx, to = what == 1 ? g_term_cx + 1 : TERM_COLS;
    if (to > TERM_COLS) to = TERM_COLS;
    if (from < to) term_blank(term_cut(from, to), to - from);
}

/* the next byte of an escape sequence; g_term_esc: 1 after ESC, 2 CSI, 3 a string (a title) up to BEL or ESC \, 4 its ESC, 5 one more byte (the
 * name of a character set) */
static void term_escape(uint8_t b)
{
    switch (g_term_esc) {
    case 1:
        g_term_arg = 0;
        g_term_esc = b == '[' ? 2 : b == ']' || b == 'P' || b == '_' || b == '^' ? 3 : b >= 0x20 && b < 0x30 ? 5 : 0;
        return;
    case 2:
        if (b >= '0' && b <= '9') {
            if (g_term_arg < 1000) g_term_arg = g_term_arg * 10 + b - '0';
        } else if (b < 0x40) {
            g_term_arg = 1000;                                         /* "1;2" and "?1": nothing that is known here */
        } else if (b <= 0x7E) {
            if (b == 'K') term_erase(g_term_arg);
            g_term_esc = 0;
        }
        return;
    case 3: g_term_esc = b == 0x1B ? 4 : b == 7 || b == '\n' ? 0 : 3; return;
    case 4:
        g_term_esc = 0;
        if (b == '\\') return;
        g_term_esc = 1;                                                /* another sequence ends the string as well */
        term_escape(b);
        return;
    default: g_term_esc = 0;
    }
}

/* a character at the cursor; one that takes no room is not shown, as everywhere */
static void term_put_char(uint32_t cp)
{
    int cw = utf8_char_width(cp);
    if (!g_term_buf || !cw) return;
    int w = g_term_vis_w;
    if (w < 10) w = 80;
    if (w > TERM_COLS) w = TERM_COLS;
    if (g_term_cx + cw > w) term_lf();                                 /* a wide one is never cut in two */
    uint32_t *cell = term_cut(g_term_cx, g_term_cx + cw);
    cell[0] = cp;
    if (cw == 2) cell[1] = CELL_WIDE_TAIL;
    g_term_cx += cw;
    if (g_term_cx >= w) { g_term_cx = 0; term_lf(); }
}

/* the character that began does not go on */
static void term_utf8_end(void)
{
    if (g_term_utf8_n) term_put_char(0xFFFD);
    g_term_utf8_n = 0;
}

/* a byte of a character beyond ASCII; what is no UTF-8 shows as U+FFFD */
static void term_put_utf8(uint8_t b)
{
    if ((b & 0xC0) != 0x80) term_utf8_end();
    g_term_utf8[g_term_utf8_n++] = b;
    uint8_t lead = g_term_utf8[0];
    int need = lead < 0xC2 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : lead < 0xF5 ? 4 : 1;
    if (g_term_utf8_n < need) return;
    g_term_utf8[g_term_utf8_n] = 0;
    g_term_utf8_n = 0;
    term_put_char((uint32_t)utf8_decode((const char *)g_term_utf8).cp);
}

static void term_put_byte(uint8_t b)
{
    if (b >= 0x80 && !g_term_esc) { term_put_utf8(b); return; }
    term_utf8_end();
    if (g_term_esc) {
        term_escape(b);
        return;
    }
    if (b == 0x1B) { g_term_esc = 1; return; }
    if (b == '\r') { g_term_cx = 0; return; }
    if (b == '\n') { term_lf(); return; }
    if (b == '\b' || b == 0x7F) {
        if (g_term_cx > 0) g_term_cx--;
        return;
    }
    if (b == '\t') {
        g_term_cx = (g_term_cx + 8) & ~7;
        if (g_term_cx >= TERM_COLS) g_term_cx = TERM_COLS - 1;
        return;
    }
    if (b >= 0x20) term_put_char(b);
}

/* the last character before the cursor that is no space, 0 on an empty line: '$' at the prompt of a shell */
static uint32_t term_prompt(void)
{
    const uint32_t *row = g_term_buf + g_term_cy * TERM_COLS;
    int x = g_term_cx;
    while (x > 0 && row[x - 1] == ' ') x--;
    return x > 0 ? row[x - 1] : 0;
}

/* keys went to the shell: whether its line is empty again */
void term_typed(const char *keys, size_t n)
{
    if (!g_term_used) g_term_prompt = term_prompt();
    g_term_used = true;
    char last = keys[n - 1];
    g_term_line = last != '\r' && last != '\n' && last != 3;             /* 3: Ctrl+C */
}

/* A command typed by Duop is read by whoever has the terminal. So only when that is the shell, at its prompt, with nothing typed yet: a program that
 * runs would take it for input, and after "rm -r old " it would be part of that command. */
static bool term_idle(void)
{
    int32_t front = 0;
    if (os_ioctl(g_term_fd, TIOCGPGRP, &front) < 0 || front != g_term_pid) return false;
    return !g_term_used || (!g_term_line && term_prompt() && term_prompt() == g_term_prompt);
}

/* cd '<path>' and Enter into cmd: its length, or 0 when path is no folder of this computer or cannot be typed (a control character is a key) */
static size_t term_cd_cmd(const char *path, char *cmd, size_t cap)
{
    FileStat st;
    if (os_statat(AT_FDCWD, path, &st, 1) < 0 || (st.mode & S_IFMT) != S_IFDIR) return 0;
    size_t n = str_copy(cmd, "cd '", cap);
    for (const char *p = path; *p; p++) {
        if ((uint8_t)*p < 0x20 || *p == 0x7F || n + 8 > cap) return 0;
        if (*p == '\'') n += str_copy(cmd + n, "'\\''", cap - n);
        else cmd[n++] = *p;
    }
    cmd[n++] = '\'';
    cmd[n++] = '\r';
    return n;
}

static void term_sync_cwd(App *app)
{
    FilePane *fp = (FilePane *)(uintptr_t)app->active_pane;
    if (!fp) return;
    DirModel *m = (DirModel *)(uintptr_t)fp->model;
    if (!m || !m->path[0] || m->virtual_mode == 3) return;
    static char dir[PATH_MAX];
    dm_local_dir(m, dir);
    if (str_cmp(dir, g_term_last_cwd) == 0) return;
    static char cmd[4096];                                             /* the longest line a terminal takes */
    size_t n = term_cd_cmd(dir, cmd, sizeof cmd);
    if (!n) return;
    if (!term_idle()) {                                                /* the next time it is shown, perhaps */
        App_set_status(app, i18n_get()->s[LS_term_busy], MSG_INFO);
        return;
    }
    (void)str_copy(g_term_last_cwd, dir, sizeof g_term_last_cwd);
    (void)os_pty_write(g_term_fd, cmd, n);
}

/* whether the shell has ended; no zombie stays of it */
static bool term_reap(void)
{
    int status;
    if (g_term_pid <= 0 || os_wait4(g_term_pid, &status, WNOHANG, nullptr) != g_term_pid) return false;
    g_term_pid = 0;
    return true;
}

static void term_size(const App *app, int *cols, int *rows)
{
    *rows = term_height((int)app->term_h - 3) - 2;
    if (*rows < 1) *rows = 1;
    *cols = (int)app->term_w - 2;
    if (*cols < 1) *cols = 1;
    if (*cols > TERM_COLS) *cols = TERM_COLS;
}

void term_resized(const App *app)
{
    if (!g_term_inited) return;
    int cols, rows;
    term_size(app, &cols, &rows);
    g_term_vis_w = (int32_t)app->term_w - 2;
    if (g_term_visible && g_term_fd >= 0) os_pty_resize(g_term_fd, cols, rows);
}

/* a shell in the folder of the pane */
void term_start(App *app)
{
    (void)term_reap();
    int cols, rows;
    term_size(app, &cols, &rows);
    FilePane *fp = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)fp->model;
    char dir[PATH_MAX];
    dm_local_dir(m, dir);
    if (os_pty_spawn(&g_term_fd, &g_term_pid, dir, (char **)(uintptr_t)app->envp, cols, rows) == 0) {
        (void)str_copy(g_term_last_cwd, dir, sizeof g_term_last_cwd);
        g_term_used = g_term_line = false;
        g_term_esc = g_term_utf8_n = 0;
        input_set_aux_fd(3, g_term_fd);
    }
    app->need_redraw = 1;
}

void term_toggle(App *app)
{
    g_term_visible ^= 1;
    g_term_away = false;
    if (!g_term_visible) {
        app->need_redraw = 1;
        return;
    }
    g_term_vis_w = (int32_t)app->term_w - 2;
    if (g_term_inited) {
        term_resized(app);                                             /* the window may have changed while it was away */
        if (g_term_fd < 0) term_start(app);
        else term_sync_cwd(app);
        app->need_redraw = 1;
        return;
    }
    g_term_inited = 1;
    g_term_fd = -1;
    g_term_buf = mem_alloc(TERM_CELLS * sizeof *g_term_buf);
    if (!g_term_buf) {
        g_term_visible = 0;
        g_term_inited = 0;
        App_set_status(app, fs_errno_message(-ENOMEM), MSG_ERR);
        app->need_redraw = 1;
        return;
    }
    term_blank(g_term_buf, TERM_CELLS);
    term_start(app);
}

void term_focus(App *app)
{
    if (!g_term_visible) {
        term_toggle(app);
        return;
    }
    g_term_away = false;
    if (g_term_fd >= 0) term_sync_cwd(app);                            /* the pane may be in another folder now */
    app->need_redraw = 1;
}

/* the shell has ended: what it wrote stays on show, and the next one starts below it */
static void term_ended(App *app)
{
    input_set_aux_fd(3, -1);
    os_pty_close(g_term_fd);
    g_term_fd = -1;
    if (g_term_cx) term_lf();
    if (g_term_visible) App_set_status(app, i18n_get()->s[LS_term_ended], MSG_INFO);
    app->need_redraw = 1;
}

void term_poll_read(App *app)
{
    if (!g_term_inited) return;
    bool gone = term_reap();                                           /* a program it left behind can keep the terminal open: its end counts as well */
    if (g_term_fd < 0) return;
    intptr_t n;
    uint8_t buf[1024];
    while ((n = os_pty_read(g_term_fd, buf, sizeof buf)) > 0) {
        for (intptr_t i = 0; i < n; i++) term_put_byte(buf[i]);
        app->need_redraw = 1;
    }
    if (gone || !n || n == -EIO) term_ended(app);
}

static void term_draw_cursor(ScreenBuffer *scr, const Theme *theme, int y0, int start_row,
                             int inner_h, int max_x)
{
    int rel = g_term_cy - start_row;
    if (rel < 0 || rel >= inner_h || !g_term_buf) return;
    const uint32_t *row = g_term_buf + g_term_cy * TERM_COLS;
    int cx = row[g_term_cx] == CELL_WIDE_TAIL ? g_term_cx - 1 : g_term_cx;
    int col = cx + 1;
    if (col >= max_x) return;
    uint32_t cp = row[cx];
    ScreenBuffer_set_cell(scr, col, y0 + rel + 1, cp, theme->surface, theme->text);
}

void term_render(App *app, ScreenBuffer *scr, const Theme *theme)
{
    if (!g_term_visible || (int)app->term_w < 4) return;
    int th = term_height((int)app->term_h - 3);
    if (th <= 0) return;
    int y0 = (int)app->term_h - 2 - th;

    ScreenBuffer_set_pen(scr, theme->text, theme->surface, ATTR_NONE);
    ScreenBuffer_fill_rect(scr, 0, y0, (int)app->term_w, th, ' ');
    ScreenBuffer_set_pen(scr, g_term_away ? theme->border_inactive : theme->border_active, theme->surface, ATTR_NONE);
    ScreenBuffer_draw_box(scr, 0, y0, (int)app->term_w, th, 1);
    (void)ScreenBuffer_draw_text(scr, 2, y0, i18n_get()->s[LS_term_title], 20);
    ScreenBuffer_set_pen(scr, theme->text, theme->surface, ATTR_NONE);

    int inner_h = th - 2;
    int start_row = g_term_cy + 1 - inner_h;
    if (start_row < 0) start_row = 0;
    if (!g_term_buf) return;

    int copy_w = (int)app->term_w - 2;
    if (copy_w > TERM_COLS) copy_w = TERM_COLS;
    for (int i = 0; i < inner_h && start_row + i < TERM_ROWS; i++) {
        const uint32_t *row = g_term_buf + (start_row + i) * TERM_COLS;
        for (int x = 0; x < copy_w; x++) {
            bool cut = x + 1 == copy_w && x + 1 < TERM_COLS && row[x + 1] == CELL_WIDE_TAIL;       /* the window became narrower */
            ScreenBuffer_set_cell_pen(scr, x + 1, y0 + i + 1, cut ? ' ' : row[x]);
        }
    }
    if (!g_term_away) term_draw_cursor(scr, theme, y0, start_row, inner_h, (int)app->term_w - 1);
}
