/* src/ui/fuzzy_dialog.c - Command Palette (Ctrl+K) & Fuzzy Finder (Ctrl+P)
 * (freestanding C23; replaces src/ui/fuzzy_dialog.s, kept as tests/harness/fuzzy_dialog_reference.s). */
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_line.h"
#include "duop_pkg.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct { uint64_t cp, len; } Utf8Dec;
Utf8Dec utf8_decode(const char *s);
int utf8_char_width(uint32_t cp);

enum {
    FUZ_MAX_ITEMS = 131072,                                            /* the memory for them is taken as it is used */
    FUZ_POOL_CAP  = 16 << 20,
    FUZ_MAX_SCORE = 2048,                                              /* more than 126 letters can get */
    FUZ_VIS_ROWS  = 14,
    FUZ_DLG_W     = 74,
    FUZ_DLG_H     = 21,
    FUZ_FIRST_MS  = 30,                                                /* a small tree is read before the window is drawn */
    FUZ_STEP_MS   = 8,                                                 /* between two looks at the keyboard */
    FUZ_SHOW_MS   = 60,                                                /* how often new names join the list */
};

typedef struct FuzMatch {
    uint32_t item_idx;
    int32_t  score;
    uint64_t mask;
} FuzMatch;

static const struct { uint16_t act; uint16_t slot; } fuz_palette_cmds[] = {
    {ACT_THEME, LS_pal_theme},     {ACT_LANG, LS_pal_lang},       {ACT_PREVIEW, LS_pal_preview},
    {ACT_HIDDEN, LS_pal_hidden},   {ACT_HELP, LS_pal_help},       {ACT_RENAME, LS_pal_rename},
    {ACT_VIEW, LS_pal_view},       {ACT_EDIT, LS_pal_edit},       {ACT_COPY, LS_pal_copy},
    {ACT_MOVE, LS_pal_move},       {ACT_MKDIR, LS_pal_mkdir},     {ACT_DELETE, LS_pal_delete},
    {ACT_NEWFILE, LS_pal_newfile}, {ACT_FILTER, LS_pal_filter},   {ACT_GOTO, LS_pal_goto},
    {ACT_REFRESH, LS_pal_refresh}, {ACT_USERMENU, LS_pal_usermenu}, {ACT_SHELL, LS_pal_shell},
    {ACT_DIFF_FILES, LS_pal_diff}, {ACT_LOCKS, LS_pal_locks}, {ACT_SYNC, LS_pal_sync}, {ACT_SWAP, LS_pal_swap}, {ACT_QSEARCH, LS_pal_qsearch}, {ACT_QUIT, LS_pal_quit},
};
#define FUZ_PALETTE_CNT (sizeof fuz_palette_cmds / sizeof fuz_palette_cmds[0])

static void FuzzyDialog_dtor(Object *self);
static void FuzzyDialog_render(Widget *self, void *screen, void *theme);
static int FuzzyDialog_handle_key(Widget *self, void *event);

DIALOG_VTBL(FuzzyDialog_vtbl, "FuzzyDialog", Dialog_vtbl, sizeof(FuzzyDialog),
            .base.base.dtor = FuzzyDialog_dtor,
            .base.render = FuzzyDialog_render,
            .base.on_key = FuzzyDialog_handle_key);

/* the best first, equal ones in the order of the list: a counting sort through the second half of the array */
static void fuz_sort(FuzMatch *m, uint32_t n)
{
    static uint32_t at[FUZ_MAX_SCORE + 1];
    FuzMatch *by = m + FUZ_MAX_ITEMS;
    mem_zero(at, sizeof at);
    for (uint32_t i = 0; i < n; i++) {
        int32_t rank = FUZ_MAX_SCORE - (m[i].score < FUZ_MAX_SCORE ? m[i].score : FUZ_MAX_SCORE);
        if (rank < FUZ_MAX_SCORE) at[rank + 1]++;
    }
    for (int i = 1; i <= FUZ_MAX_SCORE; i++) at[i] += at[i - 1];
    for (uint32_t i = 0; i < n; i++) {
        int32_t rank = FUZ_MAX_SCORE - (m[i].score < FUZ_MAX_SCORE ? m[i].score : FUZ_MAX_SCORE);
        by[at[rank]++] = m[i];
    }
    mem_copy(m, by, n * sizeof *m);
}

/* the items from first on that fit the query join the matches */
static void fuz_match_from(FuzzyDialog *d, uint32_t first)
{
    const FuzzyItem *items = (const FuzzyItem *)(uintptr_t)d->items_ptr;
    FuzMatch *matches = (FuzMatch *)(uintptr_t)d->matches_ptr;
    uint32_t had = d->match_cnt;
    for (uint32_t i = first; i < d->total_cnt; i++) {
        uint64_t mask = 0;
        int sc = fuzzy_score((const char *)d->query_buf, items[i].path, &mask);
        if (sc < 0) continue;
        if (d->match_cnt >= FUZ_MAX_ITEMS) break;
        matches[d->match_cnt++] = (FuzMatch){i, sc, mask};
    }

    if (d->query_buf[0] && d->match_cnt > had) fuz_sort(matches, d->match_cnt);
}

static void fuz_refilter(FuzzyDialog *d)
{
    d->match_cnt = 0;
    d->cursor = 0;
    d->scroll = 0;
    fuz_match_from(d, 0);
}

static FuzzyWalk *fuz_walk(const FuzzyDialog *d) { return (FuzzyWalk *)(uintptr_t)d->walk_ptr; }
static bool fuz_reading(const FuzzyDialog *d) { return d->walk_ptr && fuz_walk(d)->busy; }

/* What the walk has found since the last time joins the list. The first row is always the best name; a cursor that was moved stays on its
 * name and its line, however many better ones come before it. */
static void fuz_take_new(FuzzyDialog *d)
{
    const FuzMatch *m = (const FuzMatch *)(uintptr_t)d->matches_ptr;
    uint32_t first = d->total_cnt, line = d->cursor - d->scroll;
    uint32_t own = d->cursor ? m[d->cursor].item_idx : 0;
    d->total_cnt = (uint32_t)fuz_walk(d)->count;
    d->shown_ms = (uint64_t)sys_clock_ms();
    fuz_match_from(d, first);
    if (!d->cursor) return;
    while (m[d->cursor].item_idx != own) d->cursor++;                  /* new names only push it down */
    d->scroll = d->cursor - line;
}

static FuzzyDialog *fuz_open(const App *app)
{
    Dialog *dlg = (Dialog *)(uintptr_t)app->active_dialog;
    return dlg && dlg->op_tag == OP_FUZZY && DUOP_IS_INSTANCE(dlg, FuzzyDialog_vtbl) ? (FuzzyDialog *)dlg : nullptr;
}

int fuzzy_dialog_timeout(const App *app, int ms)
{
    const FuzzyDialog *d = fuz_open(app);
    return d && fuz_reading(d) ? 0 : ms;
}

void fuzzy_dialog_tick(App *app)
{
    FuzzyDialog *d = fuz_open(app);
    if (!d || !fuz_reading(d)) return;
    bool more = fuzzy_walk_step(fuz_walk(d), FUZ_STEP_MS);
    if (more && (uint64_t)sys_clock_ms() - d->shown_ms < FUZ_SHOW_MS) return;
    fuz_take_new(d);
    app->need_redraw = 1;
}

static void fuz_populate_palette(FuzzyDialog *d, App *app)
{
    const LangStrings *ls = i18n_get();
    FuzzyItem *items = (FuzzyItem *)(uintptr_t)d->items_ptr;
    for (uint32_t i = 0; i < FUZ_PALETTE_CNT; i++) {
        items[i].path = ls->s[fuz_palette_cmds[i].slot];
        items[i].is_dir = 0;
        items[i].pad = (int32_t)fuz_palette_cmds[i].act;
    }
    d->total_cnt = FUZ_PALETTE_CNT;

    (void)pkg_menu_refresh((char **)(uintptr_t)app->envp);
    int pc = pkg_menu_count();
    for (int i = 0; i < pc && d->total_cnt < FUZ_MAX_ITEMS; i++) {
        PkgAction *act = pkg_menu_get(i);
        if (!act) break;
        items[d->total_cnt].path = act->menu;
        items[d->total_cnt].is_dir = 0;
        items[d->total_cnt].pad = (int32_t)(0x1000 + i);
        d->total_cnt++;
    }
}

FuzzyDialog *FuzzyDialog_new(App *app, int mode, const char *base_path)
{
    FuzzyDialog *d = DUOP_NEW(FuzzyDialog, FuzzyDialog_vtbl);
    if (!d) return nullptr;

    d->mode = (uint32_t)mode;
    const LangStrings *ls = i18n_get();
    const char *title = mode ? ls->s[LS_dlg_title_fuzzy] : ls->s[LS_dlg_title_palette];
    Dialog_init(&d->base, app, title, mode ? OP_FUZZY : OP_PALETTE);
    d->base.base.w = FUZ_DLG_W;
    d->base.base.h = FUZ_DLG_H;
    Dialog_layout(&d->base.base, 0, 0, (int)app->term_w, (int)app->term_h);

    void *items = mem_alloc(FUZ_MAX_ITEMS * sizeof(FuzzyItem));
    void *matches = mem_alloc(2 * FUZ_MAX_ITEMS * sizeof(FuzMatch));
    d->items_ptr = (uintptr_t)items;
    d->matches_ptr = (uintptr_t)matches;
    if (!items || !matches) {
        DUOP_DELETE(d);
        return nullptr;
    }

    if (mode == 0) {
        fuz_populate_palette(d, app);
    } else {
        (void)str_copy((char *)d->base_path, base_path, sizeof d->base_path);
        void *pool = mem_alloc(FUZ_POOL_CAP);
        d->pool_ptr = (uintptr_t)pool;
        FuzzyWalk *w = pool ? fuzzy_walk_new((const char *)d->base_path, pool, FUZ_POOL_CAP, items, FUZ_MAX_ITEMS) : nullptr;
        d->walk_ptr = (uintptr_t)w;
        if (!w) {
            DUOP_DELETE(d);
            return nullptr;
        }
        (void)fuzzy_walk_step(w, FUZ_FIRST_MS);
        fuz_take_new(d);
        return d;
    }

    fuz_refilter(d);
    return d;
}

static void FuzzyDialog_dtor(Object *self)
{
    FuzzyDialog *d = (FuzzyDialog *)self;
    fuzzy_walk_free(fuz_walk(d));
    if (d->items_ptr) mem_free((void *)(uintptr_t)d->items_ptr);
    if (d->pool_ptr) mem_free((void *)(uintptr_t)d->pool_ptr);
    if (d->matches_ptr) mem_free((void *)(uintptr_t)d->matches_ptr);
    Dialog_dtor(&d->base.base);
}

/* the part of the window that is used */
static int fuz_width(const FuzzyDialog *d)
{
    int w = d->base.base.w;
    return w < FUZ_DLG_W ? w : FUZ_DLG_W;
}

static int fuz_rows(const FuzzyDialog *d)
{
    int n = d->base.base.h - (FUZ_DLG_H - FUZ_VIS_ROWS);
    return n > FUZ_VIS_ROWS ? FUZ_VIS_ROWS : n < 1 ? 1 : n;
}

static void fuz_draw_row(const FuzzyDialog *d, ScreenBuffer *scr, const Theme *th, int row)
{
    uint32_t idx = d->scroll + (uint32_t)row;
    const FuzMatch *m = &((const FuzMatch *)(uintptr_t)d->matches_ptr)[idx];
    const FuzzyItem *it = &((const FuzzyItem *)(uintptr_t)d->items_ptr)[m->item_idx];
    int selected = (idx == d->cursor);
    int y = d->base.base.y + 4 + row;

    uint32_t bg = selected ? th->cursor_active_bg : th->dialog_bg;
    ScreenBuffer_set_pen(scr, th->text, bg, ATTR_NONE);
    ScreenBuffer_fill_rect(scr, d->base.base.x + 2, y, fuz_width(d) - 4, 1, ' ');

    const char *p = it->path;
    uint64_t mask = m->mask;
    int x = d->base.base.x + 3;
    int xmax = x + fuz_width(d) - 6;
    for (int ch_idx = 0; x < xmax && *p != '\0'; ch_idx++) {
        Utf8Dec dec = utf8_decode(p);
        char one[8] = {};
        size_t len = dec.len ? dec.len : 1;
        mem_copy(one, p, len);
        p += len;
        uint32_t fg = th->text, cbg = th->dialog_bg, attr = ATTR_NONE;
        if (selected) {
            fg = th->accent_fg;
            cbg = th->cursor_active_bg;
        }
        if (ch_idx < 64 && (mask & (1ULL << ch_idx))) {
            fg = th->accent;
            attr = ATTR_BOLD;
        }
        ScreenBuffer_set_pen(scr, fg, cbg, attr);
        if (x + utf8_char_width((uint32_t)dec.cp) > xmax) break;       /* a wide character has no room: nothing narrow takes its place */
        x += ScreenBuffer_draw_text(scr, x, y, one, xmax - x);
    }
}

/* the keys; while the folders are read how many names there are, and that not all fitted */
static void fuz_draw_foot(const FuzzyDialog *d, ScreenBuffer *scr, const Theme *th, int y)
{
    const LangStrings *ls = i18n_get();
    char buf[192], num[32];
    const char *s = ls->s[d->mode && fuz_walk(d)->cut ? LS_fuz_cut : LS_fuz_hint];
    if (fuz_reading(d)) {
        (void)str_copy(buf, ls->s[LS_fuz_reading], sizeof buf);
        num[u64_to_dec(d->total_cnt, num)] = '\0';
        (void)str_cat(buf, num, sizeof buf);
        s = buf;
    }
    ScreenBuffer_set_pen(scr, th->muted, th->dialog_bg, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, d->base.base.x + 2, y, s, fuz_width(d) - 4);
}

static void FuzzyDialog_render(Widget *self, void *screen, void *theme)
{
    FuzzyDialog *d = (FuzzyDialog *)self;
    ScreenBuffer *scr = screen;
    const App *app = (const App *)(uintptr_t)d->base.app;
    const Theme *th = theme ? (const Theme *)theme : theme_get((int)app->theme_idx);

    Dialog_draw_frame(&d->base, scr, th, nullptr, nullptr);

    int x = d->base.base.x, y = d->base.base.y, w = fuz_width(d), rows = fuz_rows(d);
    if ((int)d->cursor >= (int)d->scroll + rows) d->scroll = d->cursor - (uint32_t)rows + 1;      /* the window has become lower */
    ScreenBuffer_set_pen(scr, th->text, th->surface_alt, ATTR_NONE);
    ScreenBuffer_fill_rect(scr, x + 2, y + 2, w - 4, 1, ' ');
    ScreenBuffer_set_pen(scr, th->accent, th->surface_alt, ATTR_BOLD);
    (void)ScreenBuffer_draw_text(scr, x + 3, y + 2, "> ", 2);
    ScreenBuffer_set_pen(scr, th->text, th->surface_alt, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, x + 5, y + 2, line_end((const char *)d->query_buf, w - 8), w - 8);

    for (int row = 0; row < rows; row++) {
        if (d->scroll + (uint32_t)row >= d->match_cnt) break;
        fuz_draw_row(d, scr, th, row);
    }

    fuz_draw_foot(d, scr, th, y + rows + (FUZ_DLG_H - FUZ_VIS_ROWS) - 2);
}

static int FuzzyDialog_handle_key(Widget *self, void *event)
{
    FuzzyDialog *d = (FuzzyDialog *)self;
    uint32_t key = ((const Event *)event)->key;

    if (key == KEY_ESC) { Dialog_on_cancel(&d->base); return 1; }
    if (key == KEY_ENTER && fuz_reading(d) && !d->match_cnt) return 1;  /* the name may still come */
    if (key == KEY_ENTER) { Dialog_on_confirm(&d->base); return 1; }

    if (key == KEY_UP) {
        if ((int)d->cursor > 0) {
            int c = (int)d->cursor - 1;
            d->cursor = (uint32_t)c;
            if (c < (int)d->scroll) d->scroll = (uint32_t)c;
        }
    } else if (key == KEY_DOWN) {
        int c = (int)d->cursor + 1;
        if (c < (int)d->match_cnt) {
            d->cursor = (uint32_t)c;
            if (c >= (int)d->scroll + fuz_rows(d))
                d->scroll = (uint32_t)(c - (fuz_rows(d) - 1));
        }
    } else if (key == KEY_BACKSPACE || line_is_text(key, ((const Event *)event)->mods)) {
        if (line_key(d->query_buf, &d->query_len, 126, key)) fuz_refilter(d);
    } else {
        return Dialog_on_key(self, event);
    }

    ((App *)(uintptr_t)d->base.app)->need_redraw = 1;
    return 1;
}

uintptr_t FuzzyDialog_get_selected(FuzzyDialog *self)
{
    if ((int)self->match_cnt <= 0 || self->cursor >= self->match_cnt) return 0;
    const FuzMatch *m = &((const FuzMatch *)(uintptr_t)self->matches_ptr)[self->cursor];
    const FuzzyItem *it = &((const FuzzyItem *)(uintptr_t)self->items_ptr)[m->item_idx];
    if (self->mode == 0) return (uintptr_t)(uint32_t)it->pad;
    return (uintptr_t)it->path;
}
