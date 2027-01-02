/* include/duop_line.h - one line of text that is typed at its end: the filters and templates of the dialogs. Any letter of Unicode goes in, and
 * Backspace takes a whole letter. */
#pragma once
#include "duop_keys.h"
#include "duop_string.h"
#include "duop_tui.h"

/* key is a letter: no control character, no named key (they are numbers from 0x100000 on), no shortcut */
static inline bool line_is_text(uint32_t key, int mods)
{
    return key >= 0x20 && key < 0x100000 && (key < 0x7F || key >= 0xA0) && !(mods & (MOD_CTRL | MOD_ALT));
}

/* a letter or KEY_BACKSPACE into buf, which holds *len bytes and takes at most max and a NUL: whether the text changed */
static inline bool line_key(uint8_t *buf, uint32_t *len, uint32_t max, uint32_t key)
{
    uint32_t n = *len;
    if (key == KEY_BACKSPACE) {
        if (!n) return false;
        do n--; while (n && (buf[n] & 0xC0) == 0x80);
    } else {
        char letter[4];
        uint32_t k = (uint32_t)utf8_encode(key, letter);
        if (n + k > max) return false;
        for (uint32_t i = 0; i < k; i++) buf[n++] = (uint8_t)letter[i];
    }
    buf[n] = 0;
    *len = n;
    return true;
}

/* the end of a typed text that fits in w columns: that is where the next letter goes */
static inline const char *line_end(const char *s, int w)
{
    while (*s && utf8_display_width(s) > w)
        do s++; while ((*s & 0xC0) == 0x80);
    return s;
}
