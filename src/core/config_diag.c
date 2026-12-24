/* src/core/config_diag.c - what is wrong in duoprc and the keymap file: the line, the reason and the word (freestanding C23).
 * The parsers skip what they do not understand; this is how the user learns of it (src/app/cli_config.c). */
#include "duop_keymap.h"
#include "duop_string.h"

int32_t g_cfg_line;
bool g_cfg_in_keymap;
static CfgDiag g_diag[CFG_DIAG_MAX];
static int g_diag_n;

void cfg_diag_reset(void)
{
    g_diag_n = 0;
    g_cfg_line = 0;
    g_cfg_in_keymap = false;
}

void cfg_diag_add(CfgErr err, const char *word)
{
    if (err == CFG_OK) return;
    if (g_diag_n < CFG_DIAG_MAX) {
        CfgDiag *d = &g_diag[g_diag_n];
        d->line = g_cfg_line;
        d->err = (int32_t)err;
        d->in_keymap = g_cfg_in_keymap;
        size_t n = 0;                                                  /* it goes to a terminal: no control bytes, whole UTF-8 characters */
        for (; word && word[n] && n < CFG_DIAG_WORD - 1; n++) d->word[n] = (uint8_t)word[n] < 0x20 || word[n] == 0x7F ? '?' : word[n];
        if (word && word[n])
            while (n && ((uint8_t)word[n] & 0xC0) == 0x80) n--;
        d->word[n] = 0;
    }
    g_diag_n++;
}

int cfg_diag_count(void) { return g_diag_n; }

const CfgDiag *cfg_diag_get(int i) { return i >= 0 && i < g_diag_n && i < CFG_DIAG_MAX ? &g_diag[i] : nullptr; }
