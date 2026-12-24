/* include/duop_keymap.h - every command by name and the keys that run it: src/core/keymap.c (binds of duoprc and of *.keymap files),
 * src/tui/keymap_load.c (the file of `keymap = NAME`), src/core/config_diag.c (what is wrong in those files). Freestanding C23. */
#pragma once
#include "duop_config.h"

#define KEYMAP_MAX 256
#define KEYMAP_NAME_MAX 32
#define KEYMAP_FILE_MAX 65536
#define KEYMAP_ACT 0x200000                    /* a target key of KEYMAP_ACT | ACT_*: a command that has no key of its own */

typedef enum CfgErr {
    CFG_OK, CFG_E_WORD, CFG_E_VALUE, CFG_E_KEY, CFG_E_ACTION, CFG_E_FULL, CFG_E_TWICE, CFG_E_MISSING, CFG_E_KEYMAP, CFG_E_COUNT
} CfgErr;

#define CFG_DIAG_MAX 32
#define CFG_DIAG_WORD 48
typedef struct CfgDiag { int32_t line, err; bool in_keymap; char word[CFG_DIAG_WORD]; } CfgDiag;   /* line 0: not about one line */

extern int32_t g_cfg_line;                     /* the line being parsed, from 1 */
extern bool g_cfg_in_keymap;                   /* it belongs to the keymap file, not to duoprc */
void cfg_diag_reset(void);
void cfg_diag_add(CfgErr err, const char *word);
int cfg_diag_count(void);                      /* all of them, also those past CFG_DIAG_MAX */
const CfgDiag *cfg_diag_get(int i);            /* NULL past the kept ones */

extern char g_keymap_name[KEYMAP_NAME_MAX];    /* keymap = NAME; "" or "default": only the keys of Duop */
void keymap_reset(void);
CfgKey keymap_key(const char *spec);           /* "Shift+F6", "Ctrl+\\", "Alt+Left", "PageUp", "?": key 0 when it is none, or one that terminals cannot send */
CfgErr keymap_bind(const char *spec, const char *action);        /* the first bind of a key wins; duoprc is read before the keymap file */
CfgErr keymap_line(char *line);                /* one line of a keymap file, cut in place; reports to cfg_diag_add itself */
void keymap_parse(char *text);                 /* a whole keymap file, cut in place */
bool keymap_resolve(int key, int mods, CfgKey *to);              /* the key whose command runs instead; key 0: none (the `none` action) */

void keymap_load(char **envp);                 /* reads the file g_keymap_name asks for: a *.keymap of the user, else a built-in one */
typedef struct KeymapBuiltin { const char *name, *text; } KeymapBuiltin;
extern const KeymapBuiltin keymap_builtin[];   /* build/keymaps.c from keymaps/ (tools/gen_keymaps.py); ends with a NULL name */
