/* src/ui/elf_inspect.c - ELF64 header & section inspector for PreviewPane
 * (freestanding C23; replaces elf_inspect.s, kept as tests/harness/elf_inspect_reference.s). The section list comes from
 * the preview head when it holds the tables, else from bounded reads of the file (src/fs/preview_elf.c). */
#include "duop_classes.h"
#include "duop_preview.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"

#define ELF_MAGIC_LE 0x464c457fu

typedef struct ElfSecView {            /* the section headers and the name bytes the list may read */
    const uint8_t *shdrs;
    uint32_t n;
    const uint8_t *str;
    uint64_t str_len;
} ElfSecView;

/* the table inside the preview head: true when it and its whole name table lie in buf */
static bool elf_view_from_buf(const uint8_t *buf, uint64_t buf_len, ElfSecView *v)
{
    uint64_t e_shoff = load_le64(buf + 40);
    uint32_t e_shnum = load_le16(buf + 60);
    uint32_t e_shstrndx = load_le16(buf + 62);
    if (e_shoff == 0 || e_shnum == 0 || e_shstrndx >= e_shnum) return false;
    if (e_shoff >= buf_len || (uint64_t)e_shnum * 64 > buf_len - e_shoff) return false;

    const uint8_t *shstr = buf + e_shoff + (uint64_t)e_shstrndx * 64;
    uint64_t str_off = load_le64(shstr + 24);
    uint64_t str_sz = load_le64(shstr + 32);
    if (str_off >= buf_len || str_sz > buf_len - str_off) return false;
    *v = (ElfSecView){.shdrs = buf + e_shoff, .n = e_shnum, .str = buf + str_off, .str_len = buf_len - str_off};
    return true;
}

/* the tables past the head (a linked binary keeps them at its end), or a file cut short: read from the file itself */
static bool elf_view_from_file(const PreviewPane *pv, PvElfSections *sec, ElfSecView *v)
{
    if (pv_elf_sections((const char *)pv->target_path, sec) < 0) return false;
    v->shdrs = sec->mem;
    v->n = sec->n;
    v->str = sec->str;
    v->str_len = sec->str_len;
    return true;
}

static void elf_draw_sections(const PreviewPane *pv, ScreenBuffer *scr, const Theme *theme,
                              const ElfSecView *v, int y)
{
    ScreenBuffer_set_pen(scr, theme->muted, theme->surface, ATTR_NONE);
    (void)ScreenBuffer_draw_text(scr, pv->base.x + 2, y, "Sections:", pv->base.w - 4);
    y++;

    char sec[256];
    for (uint32_t i = 0; i < v->n; i++) {
        if (y - pv->base.y >= pv->base.h) break;
        uint32_t sh_name = load_le32(v->shdrs + (uint64_t)i * 64);
        if (sh_name >= v->str_len) continue;
        const uint8_t *name = v->str + sh_name;
        if (name[0] == 0) continue;
        uint64_t max_n = v->str_len - sh_name;
        if (max_n > 255) max_n = 255;
        uint64_t n = 0;
        while (n < max_n && name[n] != 0) {
            sec[n] = (char)name[n];
            n++;
        }
        sec[n] = '\0';
        (void)ScreenBuffer_draw_text(scr, pv->base.x + 3, y, sec, pv->base.w - 5);
        y++;
    }
}

static void elf_render_body(const PreviewPane *pv, ScreenBuffer *scr, const Theme *theme,
                            const uint8_t *buf, uint64_t buf_len, PvElfSections *sec)
{
    char line[256];
    char num[32];
    int x = pv->base.x + 2;
    int y = pv->base.y + 3;
    int max_w = pv->base.w - 4;

    ScreenBuffer_set_pen(scr, theme->accent, theme->surface, ATTR_BOLD);
    uint16_t e_machine = load_le16(buf + 18);
    const char *m_str = e_machine == 62 ? "ELF64 x86-64" : (e_machine == 183 ? "ELF64 AArch64" : "ELF64");
    (void)str_copy(line, m_str, sizeof line);
    uint16_t e_type = load_le16(buf + 16);
    if (e_type == 1) (void)str_cat(line, " ET_REL", sizeof line);
    else if (e_type == 2) (void)str_cat(line, " ET_EXEC", sizeof line);
    else if (e_type == 3) (void)str_cat(line, " ET_DYN", sizeof line);
    (void)ScreenBuffer_draw_text(scr, x, y++, line, max_w);

    ScreenBuffer_set_pen(scr, theme->text, theme->surface, ATTR_NONE);
    (void)str_copy(line, "Entry: 0x", sizeof line);
    (void)u64_to_hex(load_le64(buf + 24), num, 16);
    (void)str_cat(line, num, sizeof line);
    (void)ScreenBuffer_draw_text(scr, x, y++, line, max_w);

    (void)str_copy(line, "Phdrs: ", sizeof line);
    (void)u64_to_dec(load_le16(buf + 56), num);
    (void)str_cat(line, num, sizeof line);
    (void)str_cat(line, "  Shdrs: ", sizeof line);
    (void)u64_to_dec(load_le16(buf + 60), num);
    (void)str_cat(line, num, sizeof line);
    (void)ScreenBuffer_draw_text(scr, x, y++, line, max_w);

    ElfSecView v;
    if (elf_view_from_buf(buf, buf_len, &v) || elf_view_from_file(pv, sec, &v))
        elf_draw_sections(pv, scr, theme, &v, y);
}

/* sec owns what the file reader allocated, so a fault caught here never leaks it */
static int elf_try_render(const PreviewPane *pv, ScreenBuffer *scr, const Theme *theme,
                          const uint8_t *buf, uint64_t buf_len, PvElfSections *sec)
{
    DUOP_TRY_BEGIN(tf, sig) {
        elf_render_body(pv, scr, theme, buf, buf_len, sec);
        DUOP_TRY_END(tf);
    }
    return sig == 0 ? 1 : 0;
}

int elf_preview_try_render(PreviewPane *pv, ScreenBuffer *scr, const Theme *theme)
{
    const uint8_t *buf = (const uint8_t *)(uintptr_t)pv->buf;
    uint64_t buf_len = pv->buf_len;
    if (!buf || buf_len < 64) return 0;
    if (load_le32(buf) != ELF_MAGIC_LE || buf[4] != 2) return 0;

    PvElfSections sec = {};
    int ok = elf_try_render(pv, scr, theme, buf, buf_len, &sec);
    if (sec.mem) mem_free(sec.mem);
    return ok;
}
