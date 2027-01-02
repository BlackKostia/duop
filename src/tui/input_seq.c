/* src/tui/input_seq.c - CSI / SS3 key sequences and SGR / X10 mouse reports (freestanding C23; replaces input_seq.s).
 * Every parser starts at ESC (in_buf[in_pos]); an incomplete or oversized sequence degrades to a bare ESC key.
 *
 * Besides the codes of xterm (ESC [ 5 ; 5 ~) it knows those of rxvt (ESC [ 5 ^, ESC [ a, ESC O a), of st and of the Linux console. Where the same
 * code is another key in another terminal, $TERM decides: input_dialect(). */
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"

typedef struct { uint8_t ch; int32_t key; } KeyRow;

static const KeyRow ss3_keys[] = {
    {'P', KEY_F1}, {'Q', KEY_F2}, {'R', KEY_F3}, {'S', KEY_F4}, {'H', KEY_HOME}, {'F', KEY_END},
    {'A', KEY_UP}, {'B', KEY_DOWN}, {'C', KEY_RIGHT}, {'D', KEY_LEFT},
};
static const KeyRow csi_keys[] = {
    {'A', KEY_UP}, {'B', KEY_DOWN}, {'C', KEY_RIGHT}, {'D', KEY_LEFT}, {'H', KEY_HOME}, {'F', KEY_END}, {'Z', KEY_BTAB},
    {'P', KEY_F1}, {'Q', KEY_F2}, {'R', KEY_F3}, {'S', KEY_F4},
};
static const struct { uint8_t num; int32_t key; } csi_tilde[] = {
    {1, KEY_HOME}, {7, KEY_HOME}, {2, KEY_INSERT}, {3, KEY_DELETE}, {4, KEY_END}, {8, KEY_END}, {5, KEY_PGUP}, {6, KEY_PGDN},
    {11, KEY_F1}, {12, KEY_F2}, {13, KEY_F3}, {14, KEY_F4}, {15, KEY_F5}, {17, KEY_F6}, {18, KEY_F7}, {19, KEY_F8},
    {20, KEY_F9}, {21, KEY_F10}, {23, KEY_F11}, {24, KEY_F12},
};

/* rxvt: ESC [ a .. d is an arrow with Shift, ESC O a .. d one with Ctrl */
static const KeyRow rxvt_arrows[] = {{'a', KEY_UP}, {'b', KEY_DOWN}, {'c', KEY_RIGHT}, {'d', KEY_LEFT}};

/* F keys with Shift: the numbers go on after F12, from F3 in rxvt and from F1 on the Linux console */
static const uint8_t shifted_f[] = {25, 26, 28, 29, 31, 32, 33, 34};

/* st, unless a program asks for the keypad mode */
static const struct { char ch; uint8_t num; int32_t key, mods; } st_keys[] = {
    {'P', 0, KEY_DELETE, 0}, {'h', 4, KEY_INSERT, 0}, {'J', 2, KEY_HOME, MOD_SHIFT}, {'K', 0, KEY_END, MOD_SHIFT}, {'J', 0, KEY_END, MOD_CTRL},
    {'K', 2, KEY_DELETE, MOD_SHIFT}, {'M', 0, KEY_DELETE, MOD_CTRL}, {'L', 0, KEY_INSERT, MOD_CTRL},
};

static enum { XTERM, RXVT, ST, CONSOLE } g_dialect;

void input_dialect(char **envp)
{
    const char *term = env_getenv(envp, "TERM");
    if (!term) term = "";
    g_dialect = str_starts_with(term, "rxvt") ? RXVT : !str_cmp(term, "st") || str_starts_with(term, "st-") ? ST : str_starts_with(term, "linux") ? CONSOLE : XTERM;
}

static int32_t row_key(const KeyRow *rows, size_t n, uint32_t ch)
{
    for (size_t i = 0; i < n; i++)
        if (rows[i].ch == ch) return rows[i].key;
    return 0;
}
#define ROW_KEY(rows, ch) row_key(rows, sizeof(rows) / sizeof((rows)[0]), ch)

static bool g_paste_keys;
bool g_in_paste;

void input_paste_keys(bool on)
{
    g_paste_keys = on;
    g_in_paste = false;
}

static int bare_esc(Event *evt)
{
    in_pos++;
    evt->type = EVT_KEY;
    evt->key = KEY_ESC;
    return 1;
}

/* bytes of the sequence at in_pos that are buffered; waits up to 15 ms for `need` of them */
static bool have_bytes(uint32_t need)
{
    if (in_len - in_pos >= need) return true;
    wait_and_read(15);
    return in_len - in_pos >= need;
}

int input_parse_ss3(Event *evt)                 /* ESC O x */
{
    if (!have_bytes(3)) return bare_esc(evt);
    uint32_t c = in_buf[in_pos + 2];
    in_pos += 3;
    evt->type = EVT_KEY;
    if ((evt->key = ROW_KEY(ss3_keys, c))) return 1;
    if ((evt->key = ROW_KEY(rxvt_arrows, c))) evt->mods = MOD_CTRL;
    return evt->key != 0;
}

static int numbered(Event *evt, uint32_t num)
{
    for (size_t i = 0; i < sizeof csi_tilde / sizeof csi_tilde[0]; i++)
        if (csi_tilde[i].num == num) { evt->key = csi_tilde[i].key; return 1; }
    if (g_dialect != RXVT && g_dialect != CONSOLE) return 0;
    for (size_t i = 0; i < sizeof shifted_f; i++)
        if (shifted_f[i] == num) {
            evt->key = (g_dialect == RXVT ? KEY_F3 : KEY_F1) + (int32_t)i;
            evt->mods |= MOD_SHIFT;
            return 1;
        }
    return 0;
}

static int lettered(Event *evt, bool plain, uint32_t num, uint32_t ch)
{
    for (size_t i = 0; g_dialect == ST && i < sizeof st_keys / sizeof st_keys[0]; i++)
        if ((uint32_t)st_keys[i].ch == ch && st_keys[i].num == num && !evt->mods) {
            evt->key = st_keys[i].key;
            evt->mods = st_keys[i].mods;
            return 1;
        }
    if ((evt->key = ROW_KEY(csi_keys, ch))) return 1;
    if (plain && (evt->key = ROW_KEY(rxvt_arrows, ch))) evt->mods = MOD_SHIFT;
    return evt->key != 0;
}

/* ESC [ params final: params = [params, fin) is "n" or "n;modifier" */
static int csi_dispatch(Event *evt, const uint8_t *params, const uint8_t *fin, uint32_t final_ch)
{
    const uint8_t *p = params;
    uint32_t first = 0, mod = 0;
    if (p < fin) {
        first = parse_uint_adv(&p);
        if (p < fin && *p == ';' && ++p < fin) mod = parse_uint_adv(&p);
    }
    int32_t mods = 0;
    if ((int32_t)mod > 1) {                     /* xterm modifier: 1 + bitmask */
        uint32_t m = mod - 1;
        mods = (m & 1 ? MOD_SHIFT : 0) | (m & 2 ? MOD_ALT : 0) | (m & 4 ? MOD_CTRL : 0);
    }
    evt->mods = mods;
    evt->type = EVT_KEY;
    if (final_ch == '~') {
        if (g_paste_keys && (first == 200 || first == 201)) {
            g_in_paste = first == 200;
            evt->key = g_in_paste ? KEY_PASTE : KEY_PASTE_END;
            return 1;
        }
        return numbered(evt, first);
    }
    if (params < fin && p == fin && !mod && (final_ch == '$' || final_ch == '^' || final_ch == '@')) {      /* rxvt: Shift, Ctrl, both */
        evt->mods = (final_ch != '^' ? MOD_SHIFT : 0) | (final_ch != '$' ? MOD_CTRL : 0);
        return numbered(evt, first);
    }
    return lettered(evt, params == fin, first, final_ch);
}

/* SGR 1006 report: button bits 4/8/16 = Shift/Alt/Ctrl, 32 = motion, 64 = wheel; 'm' final = release */
static int sgr_finish(Event *evt, uint32_t btn, int32_t col, int32_t row, uint32_t final_ch)
{
    evt->type = EVT_MOUSE;
    int32_t x = (int32_t)((uint32_t)col - 1), y = (int32_t)((uint32_t)row - 1);   /* 1-based on the wire, clamped at 0 */
    evt->mouse_x = x < 0 ? 0 : x;
    evt->mouse_y = y < 0 ? 0 : y;
    evt->mods = (btn & 4 ? MOD_SHIFT : 0) | (btn & 8 ? MOD_ALT : 0) | (btn & 16 ? MOD_CTRL : 0);
    if (btn & 64) {
        evt->mouse_kind = MACT_WHEEL;
        evt->mouse_btn = btn & 1 ? MOUSE_WHEEL_DOWN : MOUSE_WHEEL_UP;
        return 1;
    }
    evt->mouse_btn = (int32_t)(btn & 3);
    if (btn & 32) evt->mouse_kind = evt->mouse_btn == MOUSE_NONE ? MACT_MOVE : MACT_DRAG;
    else evt->mouse_kind = final_ch == 'm' ? MACT_RELEASE : MACT_PRESS;
    return 1;
}

/* Scans from ESC for `stop(byte)`; returns the buffer index of the stopping byte, or -1 when the sequence is
 * unterminated/oversized (then the caller emits a bare ESC). Waits 15 ms per missing chunk. */
static long find_final(uint32_t skip, bool mouse)
{
    bool digits = true;
    for (uint32_t i = skip;;) {
        uint32_t idx = in_pos + i;
        if (idx < in_len) {
            uint32_t b = in_buf[idx];
            if (mouse ? (b == 'M' || b == 'm') : (b >= 0x40 && b <= 0x7E)) return idx;
            if (b == '$' && !mouse && digits && i > skip) return idx;               /* rxvt ends a key with Shift so */
            digits = digits && b >= '0' && b <= '9';
            if (++i >= 510) return -1;
            continue;
        }
        if (in_len - in_pos >= IN_BUF_SIZE || wait_and_read(15) <= 0) return -1;
    }
}

static int parse_sgr_mouse(Event *evt)          /* ESC [ < b ; x ; y M|m */
{
    long at = find_final(3, true);
    if (at < 0) return bare_esc(evt);
    const uint8_t *p = in_buf + in_pos + 3, *fin = in_buf + at;
    uint32_t ch = in_buf[at];
    in_pos = (uint32_t)at + 1;
    if (p >= fin) return 0;
    uint32_t b = parse_uint_adv(&p);
    if (p >= fin || *p++ != ';') return 0;
    uint32_t col = parse_uint_adv(&p);
    if (p >= fin || *p++ != ';') return 0;
    uint32_t row = parse_uint_adv(&p);
    return sgr_finish(evt, b, (int32_t)col, (int32_t)row, ch);
}

static int parse_x10_mouse(Event *evt)          /* ESC [ M b x y, each +32 */
{
    if (!have_bytes(6)) return bare_esc(evt);
    uint32_t b = (uint32_t)in_buf[in_pos + 3] - 32, x = in_buf[in_pos + 4], y = in_buf[in_pos + 5];
    in_pos += 6;
    evt->type = EVT_MOUSE;
    evt->mouse_x = x > 33 ? (int32_t)x - 33 : 0;
    evt->mouse_y = y > 33 ? (int32_t)y - 33 : 0;
    if (b & 64) {
        evt->mouse_kind = MACT_WHEEL;
        evt->mouse_btn = b & 1 ? MOUSE_WHEEL_DOWN : MOUSE_WHEEL_UP;
        return 1;
    }
    evt->mouse_btn = (int32_t)(b & 3);
    evt->mouse_kind = evt->mouse_btn == MOUSE_NONE ? MACT_RELEASE : MACT_PRESS;
    return 1;
}

int input_parse_csi(Event *evt)                 /* ESC [ ... */
{
    if (!have_bytes(3)) return bare_esc(evt);
    uint32_t c = in_buf[in_pos + 2];
    if (c == '<') return parse_sgr_mouse(evt);
    if (c == 'M' && g_dialect != ST) return parse_x10_mouse(evt);
    if (c == '[' && g_dialect == CONSOLE) {                      /* F1 .. F5 of the console: ESC [ [ A */
        if (!have_bytes(4)) return bare_esc(evt);
        uint32_t f = in_buf[in_pos + 3] - 'A';
        in_pos += 4;
        evt->type = EVT_KEY;
        evt->key = f < 5 ? KEY_F1 + (int32_t)f : 0;
        return f < 5;
    }
    long at = find_final(2, false);
    if (at < 0) return bare_esc(evt);
    const uint8_t *params = in_buf + in_pos + 2, *fin = in_buf + at;
    uint32_t final_ch = in_buf[at];
    in_pos = (uint32_t)at + 1;
    return csi_dispatch(evt, params, fin, final_ch);
}
