/* src/tui/i18n_keys.c - pack key -> LangStrings slot (freestanding C23; replaces i18n_keys.s).
 *
 * The names of the slots, in slot order, are the NUL-separated `i18n_key_blob` that tools/gen_i18n.py writes into
 * build/i18n_en.c from include/types.inc (array fields numbered from 1: f_labels.1 ... help_lines.22), so a key is
 * its slot number times the slot size and the table cannot drift from the English text next to it. */
#include "duop_string.h"
#include "duop_tui.h"

/* byte offset of the LangStrings slot named `key`, or -1. Packs list their keys mostly in slot order, so the search starts after the last hit and
 * wraps around: every start of Duop reads a pack, and looking from the first slot each time was most of that work. */
int i18n_key_offset(const char *key)
{
    static const char *g_next;                                         /* name of slot g_slot; NULL: the first */
    static size_t g_slot;
    const char *name = g_next;
    size_t slot = g_slot;
    for (size_t n = 0; n < LANG_SLOTS; n++) {
        if (!name || slot == LANG_SLOTS) {
            name = i18n_key_blob;
            slot = 0;
        }
        const char *after = name + str_len(name) + 1;
        if (!str_cmp(name, key)) {
            g_next = after;
            g_slot = slot + 1;
            return (int)(slot * sizeof(char *));
        }
        name = after;
        slot++;
    }
    return -1;
}
