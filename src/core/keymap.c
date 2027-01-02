/* src/core/keymap.c - every command by its name, and the keys the user gives them (freestanding C23).
 *
 * A bind does not call a command: it turns the pressed key into the key the command has by default, and the usual routing goes on from
 * there (handle_key in src/app/app_keys.c). So one table of names is all there is to keep in step with the keys of Duop, and a bind can
 * reach whatever a key can: panes, tabs, archives. A translated key is not looked up again, so swapping two keys works. */
#include "duop_keymap.h"
#include "duop_string.h"

typedef struct { const char *name; int32_t key, mods; } KmAction;
static const KmAction km_actions[] = {
    {"none", 0, 0},
    {"help", KEY_F1, 0},          {"rename", KEY_F2, 0},        {"view", KEY_F3, 0},          {"edit", KEY_F4, 0},
    {"copy", KEY_F5, 0},          {"move", KEY_F6, 0},          {"mkdir", KEY_F7, 0},         {"delete", KEY_F8, 0},
    {"preview", KEY_F9, 0},       {"quit", KEY_F10, 0},         {"trash", KEY_DELETE, 0},     {"newfile", 'n', MOD_CTRL},
    {"hidden", '.', 0},           {"filter", '/', 0},           {"quick_search", 'f', MOD_ALT},           {"goto", 'g', MOD_CTRL},      {"refresh", 'r', MOD_CTRL},
    {"shell", 'o', MOD_CTRL},     {"terminal", '`', MOD_CTRL},  {"terminal_focus", 'w', MOD_ALT}, {"context_menu", 'm', MOD_ALT},
    {"palette", 'k', MOD_CTRL},   {"search", 'f', MOD_CTRL},
    {"finder", 'p', MOD_ALT},     {"undo", 'z', MOD_CTRL},      {"tab_new", 't', MOD_CTRL},   {"tab_close", 'w', MOD_CTRL},
    {"tab_next", KEY_PGDN, MOD_CTRL}, {"tab_prev", KEY_PGUP, MOD_CTRL},
    {"tab_1", '1', MOD_ALT},      {"tab_2", '2', MOD_ALT},      {"tab_3", '3', MOD_ALT},      {"tab_4", '4', MOD_ALT},
    {"tab_5", '5', MOD_ALT},      {"tab_6", '6', MOD_ALT},      {"tab_7", '7', MOD_ALT},      {"tab_8", '8', MOD_ALT},      {"tab_9", '9', MOD_ALT},
    {"sort", 's', MOD_CTRL},      {"sort_rev", 'r', MOD_ALT},   {"copy_path", 'y', MOD_CTRL},
    {"preview_up", KEY_UP, MOD_ALT}, {"preview_down", KEY_DOWN, MOD_ALT},
    {"bookmarks", 'd', MOD_CTRL}, {"frecency", 'z', 0},         {"theme", 't', MOD_ALT},      {"lang", 'l', MOD_ALT},
    {"tasks", 'j', MOD_ALT},      {"usermenu", 'u', MOD_ALT},   {"packages", 'k', MOD_ALT},   {"chmod", 'a', MOD_ALT},
    {"info", 'i', MOD_ALT},       {"view_mode", 'v', MOD_ALT},  {"symlink", 's', MOD_ALT},    {"hardlink", 'h', MOD_ALT},
    {"disk_usage", 'd', MOD_ALT}, {"bulk_rename", 'b', MOD_ALT}, {"compare_dirs", '=', MOD_ALT}, {"compare_files", KEYMAP_ACT | 20, 0},
    {"sync_dirs", 'y', MOD_ALT},
    {"locks", 'o', MOD_ALT},      {"stack", 'x', MOD_ALT},      {"stack_show", 'z', MOD_ALT}, {"stack_clear", 'X', MOD_ALT | MOD_SHIFT},
    {"pack", KEY_F5, MOD_ALT},    {"unpack", KEY_F9, MOD_ALT},  {"archive_test", KEY_F9, MOD_ALT | MOD_SHIFT},
    {"back", KEY_LEFT, MOD_ALT},  {"forward", KEY_RIGHT, MOD_ALT}, {"other_pane", KEY_TAB, 0}, {"swap_panes", 'u', MOD_CTRL}, {"cancel", KEY_ESC, 0},
    {"up", KEY_UP, 0},            {"down", KEY_DOWN, 0},        {"page_up", KEY_PGUP, 0},     {"page_down", KEY_PGDN, 0},
    {"top", KEY_HOME, 0},         {"bottom", KEY_END, 0},       {"enter", KEY_ENTER, 0},      {"parent", KEY_BACKSPACE, 0},
    {"home", '~', 0},             {"select", KEY_INSERT, 0},    {"select_all", '*', 0},
};

static const struct { const char *name; int32_t key; } km_names[] = {
    {"up", KEY_UP}, {"down", KEY_DOWN}, {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"home", KEY_HOME}, {"end", KEY_END},
    {"pageup", KEY_PGUP}, {"pgup", KEY_PGUP}, {"pagedown", KEY_PGDN}, {"pgdn", KEY_PGDN}, {"insert", KEY_INSERT}, {"ins", KEY_INSERT},
    {"delete", KEY_DELETE}, {"del", KEY_DELETE}, {"backspace", KEY_BACKSPACE}, {"tab", KEY_TAB}, {"enter", KEY_ENTER}, {"esc", KEY_ESC},
    {"space", ' '},
};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

char g_keymap_name[KEYMAP_NAME_MAX];
static struct { CfgKey from, to; bool file; } g_km[KEYMAP_MAX];
static uint32_t g_km_n;

void keymap_reset(void)
{
    g_km_n = 0;
    g_keymap_name[0] = 0;
}

/* one spelling for a key press: Alt+X typed with Shift is x + Alt + Shift, a capital letter alone is just that letter, Ctrl+\ comes as 0x1C */
static CfgKey km_norm(uint32_t key, uint32_t mods)
{
    if (!mods && key >= 0x1C && key <= 0x1F) return (CfgKey){key + 0x40, MOD_CTRL};
    if (key >= KEY_UP) return (CfgKey){key, mods};
    if (mods & (MOD_CTRL | MOD_ALT)) {
        if (key >= 'A' && key <= 'Z') {
            key += 32;
            mods |= MOD_SHIFT;
        }
        if (mods & MOD_CTRL) mods &= ~(uint32_t)MOD_SHIFT;             /* a terminal sends the same byte with and without Shift */
        return (CfgKey){key, mods};
    }
    if ((mods & MOD_SHIFT) && key >= 'a' && key <= 'z') key -= 32;
    return (CfgKey){key, 0};
}

static uint32_t km_prefix(const char **spec)
{
    static const struct { const char *text; size_t len; uint32_t mod; } pre[] = {{"ctrl+", 5, MOD_CTRL}, {"alt+", 4, MOD_ALT}, {"shift+", 6, MOD_SHIFT}};
    for (size_t i = 0; i < COUNT(pre); i++) {
        size_t n = 0;
        while (n < pre[i].len && ((uint8_t)(*spec)[n] | 0x20) == ((uint8_t)pre[i].text[n] | 0x20)) n++;
        if (n < pre[i].len) continue;
        *spec += n;
        return pre[i].mod;
    }
    return 0;
}

static uint32_t km_named(const char *s)
{
    for (size_t i = 0; i < COUNT(km_names); i++)
        if (str_casecmp(s, km_names[i].name) == 0) return (uint32_t)km_names[i].key;
    return parse_key_spec(s).key;                                      /* F1..F12 */
}

CfgKey keymap_key(const char *spec)
{
    const CfgKey none = {0, 0};
    uint32_t mods = 0;
    for (uint32_t m; (m = km_prefix(&spec));) mods |= m;
    uint32_t c = (uint8_t)spec[0];
    if (!c) return none;
    if (spec[1]) {
        uint32_t key = km_named(spec);
        if (!key) return none;
        if (key == KEY_TAB && (mods & MOD_SHIFT)) return (CfgKey){KEY_BTAB, mods & ~(uint32_t)MOD_SHIFT};
        return km_norm(key, mods);
    }
    if (c <= ' ' || c >= 0x7F) return none;
    if ((mods & (MOD_CTRL | MOD_ALT)) && c >= 'A' && c <= 'Z') c += 32;  /* "Alt+X" is how people write Alt+x; the capital is "Alt+Shift+X" */
    if ((mods & MOD_CTRL) && !(mods & MOD_ALT) && (c == 'h' || c == 'i' || c == 'j' || c == 'm')) return none;   /* Backspace, Tab and Enter to a terminal */
    return km_norm(c, mods);
}

static int km_find(CfgKey k)
{
    for (uint32_t i = 0; i < g_km_n; i++)
        if (g_km[i].from.key == k.key && g_km[i].from.mods == k.mods) return (int)i;
    return -1;
}

CfgErr keymap_bind(const char *spec, const char *action)
{
    CfgKey k = keymap_key(spec);
    if (!k.key) return CFG_E_KEY;
    size_t a = 0;
    while (a < COUNT(km_actions) && str_casecmp(action, km_actions[a].name) != 0) a++;
    if (a == COUNT(km_actions)) return CFG_E_ACTION;
    int at = km_find(k);
    if (at >= 0) return g_km[at].file == g_cfg_in_keymap ? CFG_E_TWICE : CFG_OK;   /* the user's own bind over one of the file is the point of it */
    if (g_km_n == KEYMAP_MAX) return CFG_E_FULL;
    g_km[g_km_n].from = k;
    g_km[g_km_n].to = (CfgKey){(uint32_t)km_actions[a].key, (uint32_t)km_actions[a].mods};
    g_km[g_km_n++].file = g_cfg_in_keymap;
    return CFG_OK;
}

CfgErr keymap_line(char *line)
{
    char *p = skip_ws(line);
    if (!*p || *p == '#') return CFG_OK;
    CfgToken kw = next_token(p), key = next_token(kw.next), act = next_token(key.next);
    CfgErr err = CFG_OK;
    const char *word = kw.tok;
    if (str_casecmp(kw.tok, "bind") != 0) err = CFG_E_WORD;
    else if (!key.tok || !act.tok) err = CFG_E_MISSING;
    else {
        err = keymap_bind(key.tok, act.tok);
        word = err == CFG_E_ACTION ? act.tok : key.tok;
    }
    cfg_diag_add(err, word);
    return err;
}

void keymap_parse(char *text)
{
    g_cfg_in_keymap = true;
    g_cfg_line = 0;
    while (*text) {
        char *end = text;
        while (*end && *end != '\n') end++;
        bool more = *end == '\n';
        *end = 0;
        if (end > text && end[-1] == '\r') end[-1] = 0;
        g_cfg_line++;
        (void)keymap_line(text);
        if (!more) break;
        text = end + 1;
    }
    g_cfg_in_keymap = false;
    g_cfg_line = 0;
}

bool keymap_resolve(int key, int mods, CfgKey *to)
{
    if (!g_km_n) return false;
    int at = km_find(km_norm((uint32_t)key, (uint32_t)mods));
    if (at < 0) return false;
    *to = g_km[at].to;
    return true;
}
