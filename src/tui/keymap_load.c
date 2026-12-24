/* src/tui/keymap_load.c - the file `keymap = NAME` of duoprc asks for (freestanding C23): NAME.keymap on the data path ($DUOP_KEYMAPS,
 * ~/.config/duop/keymaps, keymaps/ beside the binary, share/duop/keymaps), else the one of that name built into the binary - a single
 * copied file has its profiles with it. The first file found wins. */
#include "duop_keymap.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"

static bool g_kl_done;

static void kl_load_file(const char *path, const char *name)
{
    size_t n = str_len(g_keymap_name);
    if (g_kl_done || !str_starts_with(name, g_keymap_name) || str_cmp(name + n, ".keymap") != 0) return;
    char *buf = mem_alloc(KEYMAP_FILE_MAX);
    if (!buf) return;
    if (data_read_file(path, buf, KEYMAP_FILE_MAX) >= 0) {
        keymap_parse(buf);
        g_kl_done = true;
    }
    mem_free(buf);
}

static const DataSpec km_spec = {"DUOP_KEYMAPS=", "keymaps", ".keymap", kl_load_file};

static void kl_load_builtin(void)
{
    for (const KeymapBuiltin *b = keymap_builtin; b->name; b++) {
        if (str_cmp(b->name, g_keymap_name) != 0) continue;
        size_t n = str_len(b->text) + 1;
        char *buf = mem_alloc(n);
        if (!buf) return;
        mem_copy(buf, b->text, n);
        keymap_parse(buf);
        mem_free(buf);
        g_kl_done = true;
    }
}

void keymap_load(char **envp)
{
    g_kl_done = false;
    if (!g_keymap_name[0] || !str_cmp(g_keymap_name, "default")) return;
    data_dirs_scan(envp, &km_spec);
    if (!g_kl_done) kl_load_builtin();
    if (!g_kl_done) cfg_diag_add(CFG_E_KEYMAP, g_keymap_name);
}
