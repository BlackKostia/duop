/* src/ui/viewer_unpack.c - F3 on a compressed file shows its text (freestanding C23).
 *
 * A process of its own unpacks it (src/fs/arc_flow.c); what is there is shown at once and grows. A damaged file is shown up to the damage, with the reason beside
 * its name. Z shows the bytes of the file itself and back. The unpacked text cannot be edited: saving would write it over the packed file. */
#include "duop_arcflow.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_viewer.h"
#include "i18n_slots.h"

#define UNPACK_AUX 4                                                   /* input_set_aux_fd slot, shared with viewer_follow.c: a file shown unpacked is not followed */
enum { ENOSPC_ = 28 };                                                 /* not in the kernel-constant header */
#define FIRST_MS 80                                                    /* a small file is there before the window is */

static struct {
    const ViewerDialog *v;
    ArcFlow f;
    bool raw;                                                          /* the packed bytes are shown */
    int err;                                                           /* it could not even begin */
    const char *note;                                                  /* until the next key */
} g;

bool viewer_unpack_on(const ViewerDialog *v) { return g.v == v && !g.err; }

/* maps what is to be shown; false: the old text stays */
static bool show(ViewerDialog *v)
{
    uint64_t len = g.f.len;
    if (g.raw) {
        FileStat st;
        len = os_fstat(g.f.src, &st) < 0 || st.size < 0 ? 0 : (uint64_t)st.size;
    }
    void *p = len ? os_mmap_file_ro(g.raw ? g.f.src : g.f.fd, (size_t)len) : nullptr;
    if (len && !p) return false;
    if (v->map_len) os_munmap((void *)(uintptr_t)v->data, (size_t)v->map_len);
    v->data = (uint64_t)(uintptr_t)p;
    v->data_len = v->map_len = len;
    v->total_lines = ~0ull;
    return true;
}

static void look_at_start(ViewerDialog *v)
{
    size_t n = v->data_len < 512 ? (size_t)v->data_len : 512;
    v->hex_mode = n && os_mem_find_byte((const void *)(uintptr_t)v->data, n, 0) < n;
}

bool viewer_unpack_start(ViewerDialog *v, const char *path)
{
    int r = arc_flow_start(&g.f, path);
    g.v = nullptr;
    if (!r) return false;
    g.v = v;
    g.err = r < 0 ? r : 0;
    g.note = nullptr;
    g.raw = false;
    if (r < 0) return false;
    int64_t until = sys_clock_ms() + FIRST_MS;
    for (int64_t left = FIRST_MS; g.f.pipe >= 0 && left > 0; left = until - sys_clock_ms()) {
        (void)os_poll_in(g.f.pipe, (int)left);
        (void)arc_flow_poll(&g.f);
    }
    g.raw = g.f.rc < 0 && !g.f.len;                                    /* nothing came out of it */
    input_set_aux_fd(UNPACK_AUX, g.f.pipe);
    (void)show(v);
    return true;
}

void viewer_unpack_stop(const ViewerDialog *v)
{
    if (g.v != v) return;
    if (!g.err) {
        input_set_aux_fd(UNPACK_AUX, -1);
        arc_flow_stop(&g.f);
    }
    g.v = nullptr;
}

void viewer_unpack_tick(void)
{
    if (!g.v || g.err || g.f.pipe < 0 || !arc_flow_poll(&g.f)) return;
    uintptr_t addr = (uintptr_t)g.v;
    ViewerDialog *v = (ViewerDialog *)addr;
    if (g.f.pipe < 0) input_set_aux_fd(UNPACK_AUX, -1);
    bool first = !v->data_len;
    if (!g.raw && g.f.len != v->data_len && show(v)) {
        if (first) look_at_start(v);
        viewer_filter_data(v, true);
    }
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
}

bool viewer_unpack_key(ViewerDialog *v, const Event *e)
{
    if (!viewer_unpack_on(v) || v->img_mode) return false;
    if (g.note) ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
    g.note = nullptr;
    if (e->mods & (MOD_CTRL | MOD_ALT)) return false;
    int k = e->lat | 0x20;
    if (k == 'f' && !v->hex_mode) g.note = i18n_get()->s[LS_vw_follow_no];
    else if (k == 'e' && v->hex_mode && !g.raw) g.note = i18n_get()->s[LS_vw_unpack_ro];
    else if (k != 'z' || v->hex_edit_ctx) return false;                /* once edited, the bytes stay */
    if (k == 'z') {
        g.raw = !g.raw;
        if (!show(v)) g.raw = !g.raw;
        v->top_off = v->top_line = v->hex_row = 0;
        look_at_start(v);
        viewer_filter_data(v, false);
    }
    ((App *)(uintptr_t)v->base.app)->need_redraw = 1;
    return true;
}

/* why the text is not all of it */
static const char *reason(int err)
{
    const LangStrings *ls = i18n_get();
    if (g.err) return fs_errno_message(err);
    return ls->s[err == -EFBIG || err == -ENOSPC_ ? LS_vw_cut : LS_vw_damaged];
}

void viewer_unpack_draw(const ViewerDialog *v, ScreenBuffer *scr, const Theme *th)
{
    if (g.v != v) return;
    const LangStrings *ls = i18n_get();
    int err = g.err ? g.err : g.f.pipe < 0 ? g.f.rc : 0;
    const char *s = g.note ? g.note : err ? reason(err) : ls->s[g.raw ? LS_vw_packed : g.f.pipe >= 0 ? LS_vw_unpacking : LS_vw_unpacked];
    viewer_badge(v, scr, th, s, !g.note && !err);
}
