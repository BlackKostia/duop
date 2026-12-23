/* src/ui/locks_dialog.c - who holds a file (freestanding C23; include/duop_locks.h).
 *
 * The processes appear while the scan (proc_locks_job.c) finds them. T asks before it sends SIGTERM to the chosen one, only Enter agrees; then
 * the list is made anew. What was not seen (rights, time) is said, so that an empty list is not taken for "nobody". */
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_locks.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define LOCKS_AUX 4                                                    /* input_set_aux_fd slot, shared with viewer_follow.c: one window at a time */
#define AGAIN_MS 400                                                   /* a process gets this long to end before the list is made anew */

enum { TOP = 4, BELOW = 4, PID_W = 9, NAME_W = 18 };

typedef struct LocksDialog {
    Dialog base;
    HoldJob job;
    ProcHold who;                                                      /* the one the question is about */
    int32_t cursor, scroll;
    bool asking, mount;
    int64_t again;                                                     /* when to scan again, 0 never */
    char path[PATH_MAX], note[160];
} LocksDialog;

static LocksDialog *g_open;

static void LocksDialog_dtor(Object *self);
static void LocksDialog_layout(Widget *self, int x, int y, int w, int h);
static void LocksDialog_render(Widget *self, void *screen, void *theme);
static int LocksDialog_on_key(Widget *self, void *event);
static int LocksDialog_on_mouse(Widget *self, void *event);

DIALOG_VTBL(LocksDialog_vtbl, "LocksDialog", Dialog_vtbl, sizeof(LocksDialog),
            .base.base.dtor = LocksDialog_dtor, .base.layout = LocksDialog_layout, .base.render = LocksDialog_render,
            .base.on_key = LocksDialog_on_key, .base.on_mouse = LocksDialog_on_mouse,
            .on_confirm = Dialog_on_cancel, .on_cancel = Dialog_on_cancel);

static int start(LocksDialog *v)
{
    v->again = 0;
    int r = hold_job_start(&v->job, v->path);
    input_set_aux_fd(LOCKS_AUX, r ? -1 : v->job.fd);
    return r;
}

/* a folder on another device than the one above it: the mount itself keeps it busy, whoever uses it */
static bool is_mount(const char *path)
{
    char *up = mem_alloc(PATH_MAX);
    FileStat a, b;
    if (!up) return false;
    path_dirname(path, up, PATH_MAX);
    bool r = os_statat(AT_FDCWD, path, &a, 0) >= 0 && os_statat(AT_FDCWD, up, &b, 1) >= 0 && (a.mode & S_IFMT) == S_IFDIR && a.dev != b.dev;
    mem_free(up);
    return r;
}

Dialog *LocksDialog_new(App *app, const char *path, int *err)
{
    FileStat st;
    *err = os_statat(AT_FDCWD, path, &st, 1);
    if (*err < 0) return nullptr;
    LocksDialog *v = DUOP_NEW(LocksDialog, LocksDialog_vtbl);
    *err = -ENOMEM;
    if (!v) return nullptr;
    Dialog_init(&v->base, app, i18n_get()->s[LS_lk_title], OP_INFO);
    (void)str_copy(v->path, path, PATH_MAX);
    v->mount = is_mount(path);
    *err = start(v);
    if (*err < 0) {
        DUOP_DELETE(v);
        return nullptr;
    }
    g_open = v;
    LocksDialog_layout(&v->base.base, 0, 0, (int)app->term_w, (int)app->term_h);
    return &v->base;
}

static void LocksDialog_dtor(Object *self)
{
    LocksDialog *v = (LocksDialog *)(void *)self;
    hold_job_stop(&v->job);
    if (g_open != v) return;
    input_set_aux_fd(LOCKS_AUX, -1);
    g_open = nullptr;
}

static int rows_seen(const LocksDialog *v)
{
    int n = v->base.base.h - TOP - BELOW;
    return n > 1 ? n : 1;
}

static void move_to(LocksDialog *v, int row)
{
    int n = (int)v->job.n, seen = rows_seen(v);
    if (row >= n) row = n - 1;
    if (row < 0) row = 0;
    v->cursor = row;
    if (v->scroll > row) v->scroll = row;
    if (v->scroll <= row - seen) v->scroll = row - seen + 1;
}

static void redraw(const LocksDialog *v) { ((App *)(uintptr_t)v->base.app)->need_redraw = 1; }

void locks_tick(void)
{
    LocksDialog *v = g_open;
    if (!v) return;
    if (v->again && !v->asking && os_clock_ms() >= v->again) {
        int r = start(v);
        if (r) (void)str_copy(v->note, fs_errno_message(r), sizeof v->note);
        redraw(v);
    }
    if (!hold_job_poll(&v->job)) return;
    if (v->job.state != HOLD_RUNNING) {
        input_set_aux_fd(LOCKS_AUX, -1);
        move_to(v, v->cursor);
    }
    redraw(v);
}

int locks_timeout(int timeout_ms)
{
    if (!g_open) return timeout_ms;
    int64_t at = g_open->job.state == HOLD_RUNNING ? g_open->job.deadline : g_open->asking ? 0 : g_open->again;
    if (!at) return timeout_ms;
    int64_t left = at - os_clock_ms();
    if (left < 0) left = 0;
    return timeout_ms >= 0 && timeout_ms < left ? timeout_ms : (int)left;
}

static void LocksDialog_layout(Widget *self, int x, int y, int w, int h)
{
    int dw = w - 4 > 76 ? 76 : w - 4 < 40 ? w : w - 4, dh = h - 4 > 20 ? 20 : h - 4 < 10 ? h : h - 4;
    Widget_layout(self, x + ((w - dw) >> 1), y + ((h - dh) >> 1), dw, dh);
    LocksDialog *v = (LocksDialog *)(void *)self;
    move_to(v, v->cursor);
    dlg_layout_right_buttons(&v->base, i18n_get()->s[LS_dlg_btn_close], nullptr);
}

/* text, then a number when n >= 0, at the end of msg */
static void add(char *msg, size_t cap, const char *text, int64_t n)
{
    char num[24];
    if (msg[0] && msg[str_len(msg) - 1] != ' ') (void)str_cat(msg, "; ", cap);
    (void)str_cat(msg, text, cap);
    if (n < 0) return;
    (void)u64_to_dec((uint64_t)n, num);
    (void)str_cat(msg, num, cap);
}

static void how_text(uint32_t how, char *out, size_t cap)
{
    static const struct { uint32_t bit, slot; } k[] = {
        {HOLD_EXE, LS_lk_exe}, {HOLD_READ, LS_lk_read}, {HOLD_WRITE, LS_lk_write}, {HOLD_LOCK, LS_lk_lock},
        {HOLD_MAP, LS_lk_map}, {HOLD_CWD, LS_lk_cwd}, {HOLD_ROOT, LS_lk_root},
    };
    out[0] = 0;
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (!(how & k[i].bit)) continue;
        if (out[0]) (void)str_cat(out, ", ", cap);
        (void)str_cat(out, i18n_get()->s[k[i].slot], cap);
    }
}

static void draw_row(const LocksDialog *v, ScreenBuffer *scr, const Theme *th, int i, int y)
{
    const ProcHold *p = &v->job.v[i];
    const Widget *w = &v->base.base;
    char text[256], num[24];
    bool here = i == v->cursor;
    ScreenBuffer_set_pen(scr, here ? th->accent_fg : th->text, here ? th->accent : th->dialog_bg, here ? ATTR_BOLD : ATTR_NONE);
    ScreenBuffer_draw_hline(scr, w->x + 1, y, w->w - 2, ' ');
    size_t nl = u64_to_dec((uint64_t)p->pid, num);
    (void)ScreenBuffer_draw_text(scr, w->x + PID_W - (int)nl, y, num, PID_W);
    (void)ScreenBuffer_draw_text(scr, w->x + PID_W + 2, y, p->name, NAME_W - 2);
    how_text(p->how, text, sizeof text);
    (void)ScreenBuffer_draw_text(scr, w->x + PID_W + 2 + NAME_W, y, text, w->w - PID_W - NAME_W - 4);
}

/* the line under the list: the question, or what the list is worth */
static void draw_state(const LocksDialog *v, ScreenBuffer *scr, const Theme *th)
{
    const LangStrings *ls = i18n_get();
    const Widget *w = &v->base.base;
    const HoldJob *j = &v->job;
    char msg[512] = "";
    uint32_t fg = th->text;
    if (v->asking) {
        fg = th->warn_fg;
        (void)str_copy(msg, ls->s[LS_lk_ask], sizeof msg);
        (void)str_cat(msg, v->who.name, sizeof msg);
        (void)str_cat(msg, " (", sizeof msg);
        (void)u64_to_dec((uint64_t)v->who.pid, msg + str_len(msg));
        (void)str_cat(msg, ")? ", sizeof msg);
        (void)str_cat(msg, ls->s[LS_lk_ask_keys], sizeof msg);
    } else {
        if (v->note[0]) add(msg, sizeof msg, v->note, -1);
        if (j->state == HOLD_RUNNING) add(msg, sizeof msg, ls->s[LS_lk_scan], -1);
        else if (j->hidden < 0) add(msg, sizeof msg, fs_errno_message(j->hidden), -1);
        else if (j->n) add(msg, sizeof msg, ls->s[LS_lk_found], (int64_t)j->n);
        else add(msg, sizeof msg, ls->s[LS_lk_none], -1);
        if (j->state == HOLD_CUT && j->hidden >= 0) add(msg, sizeof msg, ls->s[LS_lk_partial], -1);
    }
    ScreenBuffer_set_pen(scr, fg, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, w->x + 2, w->y + w->h - 4, msg, w->w - 4);
    msg[0] = 0;
    if (v->mount) add(msg, sizeof msg, ls->s[LS_lk_mount], -1);
    if (j->hidden > 0) add(msg, sizeof msg, ls->s[LS_lk_hidden], j->hidden);
    ScreenBuffer_set_pen(scr, th->warn_fg, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, w->x + 2, w->y + w->h - 3, msg, w->w - 4);
}

static void LocksDialog_render(Widget *self, void *screen, void *theme)
{
    const LocksDialog *v = (const LocksDialog *)(void *)self;
    ScreenBuffer *scr = screen;
    const Theme *th = theme;
    const LangStrings *ls = i18n_get();
    Dialog_draw_frame((Dialog *)self, scr, th, ls->s[LS_dlg_btn_close], nullptr);
    ScreenBuffer_set_pen(scr, th->dir_fg, th->dialog_bg, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, self->x + 2, self->y + 1, v->path, self->w - 4);
    ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, self->x + PID_W - 3, self->y + 3, "PID", 3);
    (void)ScreenBuffer_draw_text(scr, self->x + PID_W + 2, self->y + 3, ls->s[LS_lk_prog], NAME_W - 2);
    (void)ScreenBuffer_draw_text(scr, self->x + PID_W + 2 + NAME_W, self->y + 3, ls->s[LS_lk_how], self->w - PID_W - NAME_W - 4);
    const HitZone *bz = (const HitZone *)(const void *)v->base.btns;
    (void)ScreenBuffer_draw_text(scr, self->x + 2, self->y + self->h - 2, ls->s[LS_lk_hint], (int16_t)bz[0].x1 - self->x - 3);
    for (int i = 0; i < rows_seen(v) && v->scroll + i < (int)v->job.n; i++) draw_row(v, scr, th, v->scroll + i, self->y + TOP + i);
    draw_state(v, scr, th);
}

static void end_process(LocksDialog *v)
{
    int r = proc_hold_term(&v->who);
    const char *s = !r ? i18n_get()->s[LS_lk_sent] : r == -ESRCH ? i18n_get()->s[LS_lk_gone] : fs_errno_message(r == -EPERM ? -EACCES : r);
    (void)str_copy(v->note, s, sizeof v->note);
    v->asking = false;
    if (!r || r == -ESRCH) v->again = os_clock_ms() + AGAIN_MS;
}

static int LocksDialog_on_key(Widget *self, void *event)
{
    LocksDialog *v = (LocksDialog *)(void *)self;
    int key = ((const Event *)event)->lat;
    redraw(v);
    if (v->asking) {                                                   /* Enter agrees, any other key does not */
        if (key == KEY_ENTER) end_process(v);
        v->asking = false;
        return 1;
    }
    switch (key) {
    case KEY_UP: move_to(v, v->cursor - 1); break;
    case KEY_DOWN: move_to(v, v->cursor + 1); break;
    case KEY_PGUP: move_to(v, v->cursor - rows_seen(v)); break;
    case KEY_PGDN: move_to(v, v->cursor + rows_seen(v)); break;
    case KEY_HOME: move_to(v, 0); break;
    case KEY_END: move_to(v, (int)v->job.n - 1); break;
    case 't': case 'T':
        if (!v->job.n) break;
        v->who = v->job.v[v->cursor];
        v->asking = true;
        break;
    case 'r': case 'R':
        v->note[0] = 0;
        v->again = os_clock_ms();
        break;
    case KEY_ESC: case KEY_F10: case 'q': case 'Q': Dialog_on_cancel(&v->base); break;
    default: break;
    }
    return 1;
}

static int LocksDialog_on_mouse(Widget *self, void *event)
{
    LocksDialog *v = (LocksDialog *)(void *)self;
    const Event *e = (const Event *)event;
    int row = e->mouse_y - self->y - TOP;
    if (v->asking && e->mouse_kind == MACT_PRESS) v->asking = false;
    if (e->mouse_kind == MACT_WHEEL) move_to(v, v->cursor + (e->mouse_btn == MOUSE_WHEEL_UP ? -1 : 1));
    else if (e->mouse_kind == MACT_PRESS && row >= 0 && row < rows_seen(v) && v->scroll + row < (int)v->job.n) move_to(v, v->scroll + row);
    else return Dialog_on_mouse(self, event);
    redraw(v);
    return 1;
}
