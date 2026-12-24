/* src/app/cli_config.c - `duop --check-config`: what Duop does not understand in duoprc and in the keymap it names (freestanding C23). */
#include "duop_cli.h"
#include "duop_keymap.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "i18n_slots.h"

/* "duoprc:12: no such command: foo" */
void cli_config_text(char *out, size_t cap, const CfgDiag *d)
{
    static const uint16_t why[CFG_E_COUNT] = {
        [CFG_E_WORD] = LS_cfg_e_word, [CFG_E_VALUE] = LS_cfg_e_value, [CFG_E_KEY] = LS_cfg_e_key, [CFG_E_ACTION] = LS_cfg_e_action,
        [CFG_E_FULL] = LS_cfg_e_full, [CFG_E_TWICE] = LS_cfg_e_twice, [CFG_E_MISSING] = LS_cfg_e_missing, [CFG_E_KEYMAP] = LS_cfg_e_keymap,
    };
    char num[32];
    (void)str_copy(out, d->in_keymap ? g_keymap_name : "duoprc", cap);
    if (d->in_keymap) (void)str_cat(out, ".keymap", cap);
    if (d->line > 0) {
        num[u64_to_dec((uint64_t)(uint32_t)d->line, num)] = 0;
        (void)str_cat(out, ":", cap);
        (void)str_cat(out, num, cap);
    }
    (void)str_cat(out, ": ", cap);
    (void)str_cat(out, i18n_get()->s[why[d->err]], cap);
    if (!d->word[0]) return;
    (void)str_cat(out, ": ", cap);
    (void)str_cat(out, d->word, cap);
}

int cli_config_check(char **envp)
{
    config_load(envp);
    keymap_load(envp);
    char text[256];
    const CfgDiag *d;
    for (int i = 0; (d = cfg_diag_get(i)); i++) {
        cli_config_text(text, sizeof text - 1, d);
        (void)str_cat(text, "\n", sizeof text);
        (void)sys_write_all(STDOUT_FD, text, str_len(text));
    }
    const char *last = g_cfg_warn ? i18n_get()->s[LS_cfg_truncated] : cfg_diag_count() > CFG_DIAG_MAX ? "..." : cfg_diag_count() ? nullptr : i18n_get()->s[LS_cfg_ok];
    if (last) {
        (void)sys_write_all(STDOUT_FD, last, str_len(last));
        (void)sys_write_all(STDOUT_FD, "\n", 1);
    }
    return cfg_diag_count() || g_cfg_warn;
}
