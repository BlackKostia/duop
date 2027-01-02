/* src/tui/input_parse.c - keyboard decoder front end (freestanding C23; replaces input_parse.s).
 *
 * input_poll_event() turns the next bytes of in_buf into one Event: SIGWINCH resize, control keys, UTF-8 characters
 * (waiting briefly for a split multi-byte sequence), Alt+key, and hands ESC [ / ESC O to input_seq.c. A lone ESC is
 * told from a sequence start by waiting 25 ms. */
#include "duop_sys.h"
#include "duop_tui.h"

typedef struct { uint64_t cp, len; } Utf8Dec;
Utf8Dec utf8_decode(const char *s);

static bool g_after_cr;                                    /* the byte before was a pasted CR: an LF behind it belongs to the same line end */

static int key_event(Event *evt, int32_t key, int32_t mods)
{
    evt->type = EVT_KEY;
    evt->mods = mods;
    evt->key = key;
    return 1;
}

static int resize_event(Event *evt)
{
    g_sigwinch = 0;
    evt->type = EVT_RESIZE;
    return 1;
}

/* decode the UTF-8 character at in_buf[at]: {code point, bytes}; a malformed byte falls back to the raw byte */
[[gnu::always_inline]] static inline Utf8Dec decode_at(uint32_t at)
{
    if (in_len > IN_BUF_SIZE - 1) {                        /* full (something was pasted): no byte is free behind it */
        char few[5] = {0};
        for (uint32_t i = 0; i < 4 && at + i < in_len; i++) few[i] = (char)in_buf[at + i];
        Utf8Dec f = utf8_decode(few);
        return f.len ? f : (Utf8Dec){in_buf[at], 1};
    }
    in_buf[in_len] = 0;                                    /* temporary terminator in the slack byte */
    Utf8Dec d = utf8_decode((const char *)in_buf + at);
    return d.len ? d : (Utf8Dec){in_buf[at], 1};
}

static int plain_key(Event *evt, uint32_t c)
{
    if (c == 0x09) { in_pos++; return key_event(evt, KEY_TAB, 0); }
    if (c == 0x0D || c == 0x0A) { in_pos++; return key_event(evt, KEY_ENTER, 0); }
    if (c == 0x7F || c == 0x08) { in_pos++; return key_event(evt, KEY_BACKSPACE, 0); }
    if (c <= 0x1A) { in_pos++; return key_event(evt, (int32_t)c + 'a' - 1, MOD_CTRL); }
    if (c >= 0xC0 && in_len - in_pos < 4) wait_and_read(10);   /* the rest of a multi-byte character */
    Utf8Dec d = decode_at(in_pos);
    in_pos += (uint32_t)d.len;
    return key_event(evt, (int32_t)d.cp, 0);
}

/* ESC followed by a character: Alt+key (ASCII byte or a UTF-8 letter) */
static int alt_key(Event *evt, uint32_t c2)
{
    Utf8Dec d = {c2, 1};
    if (c2 >= 0xC0) {
        if (in_len - in_pos < 4) wait_and_read(10);
        d = decode_at(in_pos + 1);
    }
    in_pos += (uint32_t)d.len + 1;                         /* the ESC and the character */
    return key_event(evt, (int32_t)d.cp, MOD_ALT);
}

/* ESC ESC [ x, all at once: Alt + that key, as rxvt, PuTTY and the Linux console send it. Not a report of the mouse, nor the mark of a paste */
static bool alt_sequence(Event *evt)
{
    if (in_len - in_pos < 4) return false;
    uint32_t kind = in_buf[in_pos + 2], c = in_buf[in_pos + 3];
    if (kind != '[' && kind != 'O') return false;
    if (kind == '[' && (c == '<' || c == 'M' || (c == '2' && in_len - in_pos > 4 && in_buf[in_pos + 4] == '0' && (in_len - in_pos < 6 || in_buf[in_pos + 5] != '~')))) return false;
    in_pos++;
    if (!(kind == '[' ? input_parse_csi(evt) : input_parse_ss3(evt))) evt->type = EVT_NONE;
    else if (evt->key == KEY_ESC) in_pos--;                /* cut off: the second ESC is still to come */
    else evt->mods |= MOD_ALT;
    return true;
}

int input_poll_event(Event *evt, int timeout_ms)
{
    mem_zero(evt, sizeof *evt);
    if (g_sigwinch) return resize_event(evt);
    if (in_pos >= in_len) {
        int r = wait_and_read_fd(timeout_ms, 1);
        if (r == -1) return g_sigwinch ? resize_event(evt) : 0;
        if (r == -2) return -2;
        if (r <= 0) return 0;
    }
    uint32_t c = in_buf[in_pos];
    bool pair = g_after_cr && c == 0x0A;
    g_after_cr = g_in_paste && c == 0x0D;
    if (pair) {
        in_pos++;
        return input_poll_event(evt, timeout_ms);
    }
    if (c != 0x1B) return plain_key(evt, c);
    if (in_len - in_pos <= 1) {
        wait_and_read(25);                                 /* a lone ESC, or the start of a sequence? */
        if (in_len - in_pos <= 1) { in_pos++; return key_event(evt, KEY_ESC, 0); }
    }
    uint32_t c2 = in_buf[in_pos + 1];
    if (c2 == '[') return input_parse_csi(evt);
    if (c2 == 'O') return input_parse_ss3(evt);
    if (c2 == 0x1B && alt_sequence(evt)) return evt->type == EVT_KEY;
    if (c2 == 0x1B) { in_pos++; return key_event(evt, KEY_ESC, 0); }
    return alt_key(evt, c2);
}
