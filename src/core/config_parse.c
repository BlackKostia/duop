/* src/core/config_parse.c - one duoprc line -> g_config (freestanding C23; replaces config_parse.s).
 *   theme = 0|1|2|tokyo|catppuccin|emerald     lang = <pack id>      show_hidden = 1|0|on|off|true|false
 *   sort = name|size|mtime|ext                 color <field> #RRGGBB
 *   bind <key> <action>                        open <.ext> <command>   menu "<label>" <command>
 *   arc_open_max_mb = <MiB>   arc_mem_limit_mb = <MiB>   arc_bomb_ratio = <n>      the archive limits (0 or absent: the default)
 *   verify_copy = on|off|1|0|true|false|yes|no                                       every copied file is read back and compared (off)
 *   wrap_lines = on|off|1|0|true|false|yes|no                                        F3 begins with long lines wrapped (off)
 *   keep_jobs = on|off                                            jobs go on when the terminal closes or SSH breaks off (on)
 *   mouse = on|off                                                 off: Duop leaves the mouse to the terminal (on)
 *   parallel_jobs = 1..4                                           how many jobs run at the same time, on different disks or hosts (3)
 *   editor = internal|external                                       what F4 opens ($EDITOR when it is set)
 *   keymap = NAME                                                    more binds from NAME.keymap (src/tui/keymap_load.c)
 * What is not understood is skipped and noted for the user (config_diag.c). A bind of one of the first 19 commands is kept here, every
 * bind also in keymap.c, which knows all the commands. */
#include "duop_config.h"
#include "duop_keymap.h"
#include "duop_string.h"

static const char *const color_fields[CFG_COLOR_FIELDS] = {
    "bg", "surface", "surface_alt", "header_bg", "header_fg", "accent", "accent_fg", "border_active", "border_inactive",
    "text", "muted", "dir_fg", "exec_fg", "link_fg", "hidden_fg", "selected_fg", "selected_bg", "cursor_active_bg",
    "cursor_inactive_bg", "badge_bg", "badge_hover_bg", "badge_fg", "dialog_bg", "dialog_border", "ok_fg", "warn_fg",
    "err_fg", "scroll_track", "scroll_thumb",
};

static const char *const action_names[] = {
    "quit", "help", "rename", "view", "edit", "copy", "move", "mkdir", "delete", "preview",
    "hidden", "theme", "lang", "filter", "goto", "newfile", "shell", "refresh", "usermenu",
};
#define ACTION_COUNT ((int)(sizeof action_names / sizeof action_names[0]))

static bool is(const char *a, const char *b) { return str_casecmp(a, b) == 0; }

static int find(const char *const *table, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (is(name, table[i])) return i;
    return -1;
}

static bool set_theme(Config *c, const char *v)
{
    if (v[0] >= '0' && v[0] <= '2' && !v[1]) c->theme = v[0] - '0';
    else if (is(v, "tokyo")) c->theme = 0;
    else if (is(v, "catppuccin")) c->theme = 1;
    else if (is(v, "emerald")) c->theme = 2;
    else return false;
    return true;
}

static bool set_hidden(Config *c, const char *v)
{
    if (v[0] == '1' || is(v, "on") || is(v, "true")) c->hidden = 1;
    else if (v[0] == '0' || is(v, "off") || is(v, "false")) c->hidden = 0;
    else return false;
    return true;
}

int32_t g_cfg_verify_copy;                     /* verify_copy: 1 = every copied file is read back and compared with its source */
int32_t g_cfg_wrap_lines;                      /* wrap_lines: 1 = the F3 viewer begins with long lines wrapped */

static bool set_switch(int32_t *to, const char *v)
{
    if (v[0] == '1' || is(v, "on") || is(v, "true") || is(v, "yes")) *to = 1;
    else if (v[0] == '0' || is(v, "off") || is(v, "false") || is(v, "no")) *to = 0;
    else return false;
    return true;
}

int32_t g_cfg_parallel_jobs = 3;
int32_t g_cfg_keep_jobs = 1;
int32_t g_cfg_mouse = 1;

static bool set_parallel(const char *v)
{
    if (v[0] < '1' || v[0] > '4' || v[1]) return false;
    g_cfg_parallel_jobs = v[0] - '0';
    return true;
}

int32_t g_cfg_editor;

static bool set_editor(const char *v)
{
    if (is(v, "internal")) g_cfg_editor = CFG_EDITOR_INTERNAL;
    else if (is(v, "external")) g_cfg_editor = CFG_EDITOR_EXTERNAL;
    else return false;
    return true;
}

static bool set_sort(Config *c, const char *v)
{
    if (is(v, "name")) c->sort = SORT_NAME;
    else if (is(v, "size")) c->sort = SORT_SIZE;
    else if (is(v, "mtime")) c->sort = SORT_MTIME;
    else if (is(v, "ext")) c->sort = SORT_EXT;
    else return false;
    return true;
}

/* a plain decimal number of at most nine digits; anything else leaves the field as it was */
static bool set_uint(uint32_t *field, const char *v)
{
    uint32_t n = 0;
    int digits = 0;
    for (; *v >= '0' && *v <= '9'; v++, digits++) n = n * 10 + (uint32_t)(*v - '0');
    if (!digits || digits > 9 || *v) return false;
    *field = n;
    return true;
}

static bool set_keymap(const char *v)
{
    if (str_len(v) >= KEYMAP_NAME_MAX) return false;
    (void)str_copy(g_keymap_name, v, KEYMAP_NAME_MAX);
    return true;
}

/* the word an entry is reported with, when it is reported */
typedef struct { CfgErr err; const char *word; } CfgResult;
#define MISSING ((CfgResult){CFG_E_MISSING, nullptr})
#define DONE ((CfgResult){CFG_OK, nullptr})

static CfgResult add_color(Config *c, char *rest)
{
    CfgToken field = next_token(rest);
    if (!field.tok) return MISSING;
    CfgToken hex = next_token(field.next);
    if (!hex.tok) return MISSING;
    int32_t rgb = parse_hex_rgb(hex.tok);
    if (rgb < 0) return (CfgResult){CFG_E_VALUE, hex.tok};
    int i = find(color_fields, CFG_COLOR_FIELDS, field.tok);
    if (i < 0) return (CfgResult){CFG_E_VALUE, field.tok};
    c->colors[i] = (uint32_t)rgb;
    c->color_mask |= 1u << i;
    return DONE;
}

static CfgResult add_bind(Config *c, char *rest)
{
    CfgToken key = next_token(rest);
    if (!key.tok) return MISSING;
    CfgToken act = next_token(key.next);
    if (!act.tok) return MISSING;
    CfgErr err = keymap_bind(key.tok, act.tok);
    CfgKey k = parse_key_spec(key.tok);
    int a = find(action_names, ACTION_COUNT, act.tok);
    if (k.key && a >= 0 && c->bind_cnt < CFG_MAX_BINDS) {
        c->binds[c->bind_cnt].key = (int32_t)k.key;
        c->binds[c->bind_cnt].mods = (int32_t)k.mods;
        c->binds[c->bind_cnt].action = a + 1;              /* ACT_* are 1..19 */
        c->bind_cnt++;
    }
    return (CfgResult){err, err == CFG_E_ACTION ? act.tok : key.tok};
}

static CfgResult add_open(Config *c, char *rest)
{
    CfgToken ext = next_token(rest);
    if (!ext.tok) return MISSING;
    const char *e = ext.tok + (ext.tok[0] == '.');
    if (!*e) return MISSING;
    char *cmd = skip_ws(ext.next);
    if (!*cmd) return MISSING;
    if (c->open_cnt >= CFG_MAX_OPENS) return (CfgResult){CFG_E_FULL, ext.tok};
    str_copy(c->opens[c->open_cnt].ext, e, sizeof c->opens[0].ext);
    str_copy(c->opens[c->open_cnt].cmd, cmd, sizeof c->opens[0].cmd);
    c->open_cnt++;
    return DONE;
}

static CfgResult add_menu(Config *c, char *rest)
{
    CfgToken label = next_token(rest);
    if (!label.tok) return MISSING;
    char *cmd = skip_ws(label.next);
    if (!*cmd) return MISSING;
    if (c->menu_cnt >= CFG_MAX_MENUS) return (CfgResult){CFG_E_FULL, label.tok};
    str_copy(c->menus[c->menu_cnt].label, label.tok, sizeof c->menus[0].label);
    str_copy(c->menus[c->menu_cnt].cmd, cmd, sizeof c->menus[0].cmd);
    c->menu_cnt++;
    return DONE;
}

/* `keyword = value`: false for a value the keyword does not take */
static bool set_value(Config *c, const char *kw, const char *v, bool *known)
{
    *known = true;
    if (is(kw, "theme")) return set_theme(c, v);
    if (is(kw, "lang")) { str_copy(c->lang_id, v, I18N_ID_LEN); return true; }
    if (is(kw, "show_hidden")) return set_hidden(c, v);
    if (is(kw, "sort")) return set_sort(c, v);
    if (is(kw, "arc_open_max_mb")) return set_uint(&c->arc_open_max_mb, v);
    if (is(kw, "arc_mem_limit_mb")) return set_uint(&c->arc_mem_limit_mb, v);
    if (is(kw, "arc_bomb_ratio")) return set_uint(&c->arc_bomb_ratio, v);
    if (is(kw, "verify_copy")) return set_switch(&g_cfg_verify_copy, v);
    if (is(kw, "wrap_lines")) return set_switch(&g_cfg_wrap_lines, v);
    if (is(kw, "parallel_jobs")) return set_parallel(v);
    if (is(kw, "keep_jobs")) return set_switch(&g_cfg_keep_jobs, v);
    if (is(kw, "mouse")) return set_switch(&g_cfg_mouse, v);
    if (is(kw, "editor")) return set_editor(v);
    if (is(kw, "keymap")) return set_keymap(v);
    *known = false;
    return true;
}

static CfgResult parse_entry(char *p)
{
    CfgToken kw = next_token(p);
    if (!kw.tok) return DONE;
    char *rest = skip_ws(kw.next);
    if (*rest == '=') rest = skip_ws(rest + 1);
    Config *c = &g_config;
    if (is(kw.tok, "color")) return add_color(c, rest);
    if (is(kw.tok, "bind")) return add_bind(c, rest);
    if (is(kw.tok, "open")) return add_open(c, rest);
    if (is(kw.tok, "menu")) return add_menu(c, rest);
    CfgToken v = next_token(rest);
    if (!v.tok) return (CfgResult){CFG_E_MISSING, kw.tok};
    bool known;
    if (!set_value(c, kw.tok, v.tok, &known)) return (CfgResult){CFG_E_VALUE, v.tok};
    return known ? DONE : (CfgResult){CFG_E_WORD, kw.tok};
}

void parse_config_line(char *line)
{
    char *p = skip_ws(line);
    if (!*p || *p == '#' || *p == ';') return;
    CfgResult r = parse_entry(p);
    cfg_diag_add(r.err, r.word);
}
