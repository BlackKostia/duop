/* src/ui/hex_edit.c - In-place Hex editor inside ViewerDialog (E begins, 0-9a-f nibbles,
 * Ctrl+Z undo ring, Ctrl+S atomic save via fs_write_file; asks before it drops edits or replaces what another program wrote; freestanding C23; replaces
 * src/ui/hex_edit.s, kept as tests/harness/hex_edit_reference.s). */
#include "duop_app.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_keys.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "duop_viewer.h"
#include "i18n_slots.h"

#define HEX_UNDO_MAX 64

typedef struct HexUndo {
    uint64_t off;
    uint8_t old_byte;
    uint8_t pad[7];
} HexUndo;

typedef struct HexEditCtx {
    int32_t active;
    int32_t nibble;
    int32_t dirty;
    uint32_t undo_cnt;
    uint64_t cursor;
    HexUndo undo_ring[HEX_UNDO_MAX];
    FileStat disk;                                                     /* the file as it was when its bytes were taken over */
    bool known;                                                        /* there was one to look at */
    bool closing;                                                      /* a save closes the viewer */
    uint8_t ask;
} HexEditCtx;
enum { ASK_NOTHING, ASK_CLOSE, ASK_STALE };
_Static_assert(offsetof(HexEditCtx, disk) == 1048 && offsetof(HexEditCtx, cursor) == 16 &&
               offsetof(HexEditCtx, undo_ring) == 24 && sizeof(HexUndo) == 16,
               "HexEditCtx layout differs from the assembler");

static struct { const ViewerDialog *v; const char *text; } g_note;     /* what is said beside the name, until the next key */

static void hex_note(const ViewerDialog *vd, const char *text)
{
    g_note.v = vd;
    g_note.text = text;
    ((App *)(uintptr_t)vd->base.app)->need_redraw = 1;
}

static uint64_t hex_rows(const ViewerDialog *vd) { return (int32_t)vd->vis_rows > 0 ? vd->vis_rows : 1; }

/* the rows on the screen are those around the cursor */
static void hex_show(ViewerDialog *vd, const HexEditCtx *ctx)
{
    uint64_t row = ctx->cursor >> 4, rows = hex_rows(vd);
    if (row < vd->hex_row) vd->hex_row = row;
    else if (row >= vd->hex_row + rows) vd->hex_row = row - rows + 1;
}

/* the view was scrolled: the cursor comes along, a digit never goes where nobody looks */
void hex_edit_scrolled(const ViewerDialog *vd)
{
    HexEditCtx *ctx = (HexEditCtx *)(uintptr_t)vd->hex_edit_ctx;
    if (!ctx || !ctx->active || !vd->data_len) return;
    uint64_t row = ctx->cursor >> 4, col = ctx->cursor & 15u, last = vd->hex_row + hex_rows(vd) - 1;
    uint64_t to = row < vd->hex_row ? vd->hex_row : row > last ? last : row;
    if (to == row) return;
    ctx->cursor = (to << 4) + col;
    if (ctx->cursor >= vd->data_len) ctx->cursor = vd->data_len - 1;
    ctx->nibble = 0;
}

void hex_edit_free(ViewerDialog *vd)
{
    void *ctx = (void *)(uintptr_t)vd->hex_edit_ctx;
    if (!ctx) return;
    mem_free(ctx);
    vd->hex_edit_ctx = 0;
}

static HexEditCtx *hex_edit_ensure_writable(ViewerDialog *vd)
{
    HexEditCtx *ctx = (HexEditCtx *)(uintptr_t)vd->hex_edit_ctx;
    if (!ctx) {
        ctx = mem_alloc(sizeof *ctx);
        if (!ctx) return nullptr;
        mem_zero(ctx, sizeof *ctx);
        vd->hex_edit_ctx = (uint64_t)(uintptr_t)ctx;
        ctx->known = os_statat(AT_FDCWD, (const char *)vd->path, &ctx->disk, 1) >= 0;
    }
    if (vd->map_len != 0 && vd->data_len != 0) {
        void *buf = mem_alloc(vd->data_len);
        if (!buf) return nullptr;
        mem_copy(buf, (const void *)(uintptr_t)vd->data, vd->data_len);
        (void)os_munmap((void *)(uintptr_t)vd->data, vd->map_len);
        vd->data = (uint64_t)(uintptr_t)buf;
        vd->map_len = 0;
    }
    return ctx;
}

static int hex_parse_nibble(uint32_t ch)
{
    if (ch >= '0' && ch <= '9') return (int)(ch - '0');
    if (ch >= 'a' && ch <= 'f') return (int)(ch - 'a' + 10);
    if (ch >= 'A' && ch <= 'F') return (int)(ch - 'A' + 10);
    return -1;
}

/* another program wrote to the file, or not all of it is here */
static bool hex_stale(const ViewerDialog *vd, const HexEditCtx *ctx)
{
    FileStat now;
    if (!ctx->known || os_statat(AT_FDCWD, (const char *)vd->path, &now, 1) < 0) return false;
    return now.size != ctx->disk.size || now.mtime != ctx->disk.mtime || now.mtime_nsec != ctx->disk.mtime_nsec || (uint64_t)now.size != vd->data_len;
}

/* true when the bytes are in the file */
static bool hex_save(ViewerDialog *vd, HexEditCtx *ctx, bool replace)
{
    ctx->ask = !replace && hex_stale(vd, ctx) ? ASK_STALE : ASK_NOTHING;
    if (ctx->ask) return false;
    if (fs_write_file((const char *)vd->path, (const void *)(uintptr_t)vd->data, vd->data_len) == 0) {
        ctx->dirty = 0;
        ctx->known = os_statat(AT_FDCWD, (const char *)vd->path, &ctx->disk, 1) >= 0;
        return true;
    }
    hex_note(vd, fs_errno_message(-EIO));                              /* the status line lies behind the viewer */
    return false;
}

bool hex_edit_keeps(ViewerDialog *vd)
{
    HexEditCtx *ctx = (HexEditCtx *)(uintptr_t)vd->hex_edit_ctx;
    if (!ctx || !ctx->dirty) return false;
    ctx->ask = ASK_CLOSE;
    ((App *)(uintptr_t)vd->base.app)->need_redraw = 1;
    return true;
}

bool hex_edit_answer(ViewerDialog *vd, const Event *ev)
{
    HexEditCtx *ctx = (HexEditCtx *)(uintptr_t)vd->hex_edit_ctx;
    if (!ctx || !ctx->ask) return false;
    bool stale = ctx->ask == ASK_STALE, close = false;
    int key = ev->lat;
    if (key == KEY_ENTER) {
        ctx->closing = ctx->closing || !stale;
        close = hex_save(vd, ctx, stale) && ctx->closing;
        if (!ctx->ask) ctx->closing = false;
    } else if (!stale && (key == 'n' || key == 'N')) {
        close = true;
    } else if (key == KEY_ESC) {
        ctx->ask = ASK_NOTHING;
        ctx->closing = false;
    }
    ((App *)(uintptr_t)vd->base.app)->need_redraw = 1;
    uintptr_t addr = (uintptr_t)vd;
    if (close) Dialog_on_cancel((Dialog *)addr);                            /* vd is gone */
    return true;
}

/* the byte under the cursor, as digits (the second one alone when the first is typed) and as a character */
static void hex_draw_cursor(const ViewerDialog *vd, const HexEditCtx *ctx, const Widget *w, ScreenBuffer *scr, const Theme *th)
{
    uint64_t row = ctx->cursor >> 4;
    if (!vd->hex_mode || ctx->cursor >= vd->data_len || row < vd->hex_row || row - vd->hex_row >= hex_rows(vd)) return;
    char text[24];
    int col = (int)(ctx->cursor & 15u), y = w->y + 2 + (int)(row - vd->hex_row);
    int x = w->x + 2 + (int)u64_to_hex(row << 4, text, 8) + 2;
    uint8_t b = ((const uint8_t *)(uintptr_t)vd->data)[ctx->cursor];
    (void)u64_to_hex(b, text, 2);
    text[2] = 0;
    ScreenBuffer_set_pen(scr, th->accent_fg, th->accent, ATTR_BOLD);
    if (x + col * 3 + 2 <= w->x + w->w - 2) (void)ScreenBuffer_draw_text(scr, x + col * 3 + ctx->nibble, y, text + ctx->nibble, 2);
    if (x + 50 + col <= w->x + w->w - 2) ScreenBuffer_set_cell_pen(scr, x + 49 + col, y, b >= 0x20 && b <= 0x7E ? b : '.');
}

void hex_edit_draw(const ViewerDialog *vd, ScreenBuffer *scr, const Theme *th)
{
    const HexEditCtx *ctx = (const HexEditCtx *)(uintptr_t)vd->hex_edit_ctx;
    uintptr_t addr = (uintptr_t)vd;
    const Widget *w = (const Widget *)addr;
    if (g_note.v == vd && g_note.text) viewer_badge(vd, scr, th, g_note.text, false);
    if (ctx && ctx->active) hex_draw_cursor(vd, ctx, w, scr, th);
    if (!ctx || !ctx->ask) return;
    ScreenBuffer_set_pen(scr, th->warn_fg, th->dialog_bg, ATTR_BOLD);
    ScreenBuffer_draw_hline(scr, w->x + 1, w->y + 1, w->w - 2, ' ');
    (void)ScreenBuffer_draw_text(scr, w->x + 2, w->y + 1, i18n_get()->s[ctx->ask == ASK_STALE ? LS_ed_stale : LS_ed_close], w->w - 4);
}

static int hex_edit_ctrl(ViewerDialog *vd, HexEditCtx *ctx, uint32_t key)
{
    if (key == 'z') {
        if (ctx->undo_cnt != 0) {
            ctx->undo_cnt--;
            const HexUndo *u = &ctx->undo_ring[ctx->undo_cnt & 63u];
            ((uint8_t *)(uintptr_t)vd->data)[u->off] = u->old_byte;
            ctx->cursor = u->off;
            ctx->nibble = 0;
        }
        return 1;
    }
    if (key == 's') {
        (void)hex_save(vd, ctx, false);
        return 1;
    }
    return 0;
}

static void hex_edit_write_nibble(ViewerDialog *vd, HexEditCtx *ctx, int nib)
{
    uint64_t pos = ctx->cursor;
    if (pos >= vd->data_len) return;
    uint8_t *data = (uint8_t *)(uintptr_t)vd->data;
    uint8_t cur = data[pos];
    if (ctx->nibble == 0) {
        HexUndo *u = &ctx->undo_ring[ctx->undo_cnt & 63u];
        u->off = pos;
        u->old_byte = cur;
        ctx->undo_cnt++;
        data[pos] = (uint8_t)((cur & 0x0Fu) | ((uint32_t)nib << 4));
        ctx->nibble = 1;
        ctx->dirty = 1;
        return;
    }
    data[pos] = (uint8_t)((cur & 0xF0u) | (uint32_t)nib);
    ctx->nibble = 0;
    ctx->dirty = 1;
    if (pos + 1 < vd->data_len) ctx->cursor = pos + 1;
}

static bool hex_edit_move(const ViewerDialog *vd, HexEditCtx *ctx, uint32_t key)
{
    uint64_t at = ctx->cursor, len = vd->data_len, page = (hex_rows(vd) > 1 ? hex_rows(vd) - 1 : 1) << 4;
    switch (key) {
    case KEY_LEFT: at -= at > 0; break;
    case KEY_RIGHT: at += at + 1 < len; break;
    case KEY_UP: at -= at >= 16 ? 16 : 0; break;
    case KEY_DOWN: at += at + 16 < len ? 16 : 0; break;
    case KEY_PGUP: at = at >= page ? at - page : at & 15u; break;
    case KEY_PGDN: at = at + page < len ? at + page : len - (len > 0); break;
    case KEY_HOME: at = 0; break;
    case KEY_END: at = len - (len > 0); break;
    default: return false;
    }
    if (at != ctx->cursor) ctx->nibble = 0;
    ctx->cursor = at;
    return true;
}

int hex_edit_on_key(ViewerDialog *vd, Event *ev)
{
    if (g_note.text) hex_note(vd, nullptr);
    if (vd->hex_mode == 0) return 0;
    uint32_t key = ev->key, mods = ev->mods;
    HexEditCtx *ctx = (HexEditCtx *)(uintptr_t)vd->hex_edit_ctx;
    if (!(mods & (MOD_CTRL | MOD_ALT)) && (key == 'e' || key == 'E') && !(ctx && ctx->active)) {     /* then it is a digit */
        if (App_view_copy((App *)(uintptr_t)vd->base.app, vd)) {
            hex_note(vd, i18n_get()->s[LS_vw_copy_ro]);
            return 1;
        }
        ctx = hex_edit_ensure_writable(vd);
        if (!ctx) return 0;
        ctx->active = 1;
        ctx->cursor = vd->hex_row << 4;
        ctx->nibble = 0;
        ((App *)(uintptr_t)vd->base.app)->need_redraw = 1;
        return 1;
    }
    if (!ctx || !ctx->active) return 0;
    if (mods & MOD_CTRL) {
        if (!hex_edit_ctrl(vd, ctx, key)) return 0;
    } else if (!hex_edit_move(vd, ctx, key)) {
        int nib = hex_parse_nibble(key);
        if (nib < 0) return 0;
        hex_edit_write_nibble(vd, ctx, nib);
    }
    hex_show(vd, ctx);
    App *app = (App *)(uintptr_t)vd->base.app;
    if (app) app->need_redraw = 1;
    return 1;
}
