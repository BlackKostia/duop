/* src/fs/isolate_view.c - what the preview pane, the picture viewer and the Properties dialog learn from other people's files, decoded in a
 * process without rights (freestanding C23; include/duop_isolate.h).
 *
 * The answers are bounded and checked here: a taken-over child can only return a wrong picture or a wrong text. */
#include "duop_arcvfs.h"
#include "duop_isolate.h"
#include "duop_oop.h"
#include "duop_string.h"
#include "duop_sys.h"

typedef struct PicJob { const uint8_t *d; size_t n; int fmt; } PicJob;
typedef struct PicHead { int32_t rc, w, h; } PicHead;

static void say(int out, const void *p, size_t n) { (void)sys_write_all(out, p, n); }   /* nobody reads any more: nothing to do about it */

static void picture_child(void *ctx, int out)
{
    const PicJob *j = ctx;
    Image img = {0};
    PicHead h = {img_decode(j->d, j->n, j->fmt, &img), 0, 0};
    if (h.rc == 0) {
        h.w = img.w;
        h.h = img.h;
    }
    say(out, &h, sizeof h);
    if (h.rc == 0) say(out, img.px, (size_t)img.w * (size_t)img.h * 4);
}

int img_decode_isolated(const uint8_t *d, size_t n, int fmt, Image *out)
{
    out->px = nullptr;
    out->fmt = fmt;
    PicJob j = {d, n, fmt};
    Isolated p;
    if (isolated_start(&p, nullptr, picture_child, &j) < 0) return IMG_E_NOMEM;
    PicHead h;
    int rc = IMG_E_CORRUPT;                                              /* the child died */
    if (isolated_read(&p, &h, sizeof h)) {
        rc = h.rc < 0 && h.rc >= IMG_E_NOMEM ? h.rc : h.rc ? IMG_E_CORRUPT : img_alloc(out, h.w, h.h);
        if (rc == 0 && !isolated_read(&p, out->px, (size_t)h.w * (size_t)h.h * 4)) rc = IMG_E_CORRUPT;
    }
    isolated_end(&p);
    if (rc != 0) img_free(out);
    return rc;
}

typedef struct TextJob { const char *path; int max_len; } TextJob;

static void preview_child(void *ctx, int out)
{
    const TextJob *j = ctx;
    char *text = mem_alloc((size_t)j->max_len);
    int32_t n = text ? arc_preview_try(j->path, text, j->max_len) : -1;
    say(out, &n, sizeof n);
    if (n > 0) say(out, text, (size_t)n);
}

int arc_preview_isolated(const char *path, char *out, int max_len)
{
    if (max_len <= 0) return -1;
    TextJob j = {path, max_len};
    Isolated p;
    if (isolated_start(&p, path, preview_child, &j) < 0) return -1;
    int32_t n;
    if (!isolated_read(&p, &n, sizeof n) || n < 0 || n > max_len || (n && !isolated_read(&p, out, (size_t)n))) n = -1;
    isolated_end(&p);
    return n;
}

static void summary_child(void *ctx, int out)
{
    ArcSummary s = {0};
    if (arc_summary_try(ctx, &s)) say(out, &s, sizeof s);
}

/* what the child wrote is drawn as text: an end, and no control bytes */
static void clean(char *s, size_t cap)
{
    s[cap - 1] = 0;
    for (; *s; s++)
        if ((uint8_t)*s < 0x20 || *s == 0x7F) *s = '?';
}

int arc_summary_isolated(const char *path, ArcSummary *s)
{
    Isolated p;
    uintptr_t ctx = (uintptr_t)path;
    if (isolated_start(&p, path, summary_child, (void *)ctx) < 0) return 0;
    ArcSummary got;
    bool ok = isolated_read(&p, &got, sizeof got);
    isolated_end(&p);
    if (!ok) return 0;
    clean(got.info, sizeof got.info);
    clean(got.facts, sizeof got.facts);
    clean(got.comment, sizeof got.comment);
    mem_copy(s, &got, sizeof got);
    return 1;
}

static void detect_child(void *ctx, int out)
{
    int32_t type = arc_detect_file(ctx);
    say(out, &type, sizeof type);
}

int arc_detect_isolated(const char *path)
{
    Isolated p;
    uintptr_t ctx = (uintptr_t)path;
    if (isolated_start(&p, path, detect_child, (void *)ctx) < 0) return 0;
    int32_t type;
    if (!isolated_read(&p, &type, sizeof type)) type = 0;
    isolated_end(&p);
    return type;
}
