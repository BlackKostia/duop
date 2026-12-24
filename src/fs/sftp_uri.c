/* src/fs/sftp_uri.c - addresses of sftp:// and names as a listing holds them (freestanding C23; include/duop_sftp.h). */
#include "duop_oop.h"
#include "duop_sftp.h"
#include "duop_string.h"

static bool alnum(char c) { return (uint8_t)(c - '0') <= 9 || (uint8_t)((c | 32) - 'a') < 26 || c == '_'; }

static int hex(char c)
{
    if ((uint8_t)(c - '0') <= 9) return c - '0';
    uint8_t l = (uint8_t)((c | 32) - 'a');
    return l < 6 ? l + 10 : -1;
}

/* letters, digits and _ first, then also the characters of `more` */
static bool word_ok(const char *s, const char *more)
{
    if (!alnum(*s)) return false;
    while (*++s)
        if (!alnum(*s) && !str_chr(more, *s)) return false;
    return true;
}

static bool ip6_ok(const char *s)
{
    bool colon = false;
    for (; *s; s++) {
        if (hex(*s) < 0 && *s != ':' && *s != '.') return false;
        colon |= *s == ':';
    }
    return colon;
}

bool sftp_host_ok(const char *host) { return word_ok(host, "-."); }

/* the bytes [s, e) as a string: false when they do not fit */
static bool cut(char *out, size_t cap, const char *s, const char *e)
{
    size_t n = (size_t)(e - s);
    if (n >= cap) return false;
    mem_copy(out, s, n);
    out[n] = 0;
    return true;
}

/* [user@]host[:port] in [s, e) */
static bool authority(const char *s, const char *e, SftpUri *out)
{
    const char *at = s;
    while (at < e && *at != '@') at++;
    if (at < e) {
        if (!cut(out->user, sizeof out->user, s, at) || !word_ok(out->user, "-.+")) return false;
        s = at + 1;
    }
    const char *h = s;
    bool six = *s == '[';
    while (h < e && *h != (six ? ']' : ':')) h++;
    if (six) {
        if (h == e || !cut(out->host, sizeof out->host, s + 1, h++) || !ip6_ok(out->host)) return false;
    } else if (!cut(out->host, sizeof out->host, s, h) || !sftp_host_ok(out->host)) {
        return false;
    }
    if (h == e) return true;
    if (*h != ':' || e - h < 2 || e - h > 6 || !cut(out->port, sizeof out->port, h + 1, e)) return false;
    for (const char *p = out->port; *p; p++)
        if ((uint8_t)(*p - '0') > 9) return false;
    return true;
}

bool sftp_uri_parse(const char *uri, SftpUri *out)
{
    out->user[0] = out->host[0] = out->port[0] = 0;
    if (!str_starts_with(uri, "sftp://")) return false;
    const char *s = uri + 7, *e = s;
    while (*e && *e != '/') e++;
    if (e == s ? *e != 0 : !authority(s, e, out)) return false;
    bool home = e[0] == '/' && e[1] == '~' && (!e[2] || e[2] == '/');
    size_t n = 0;
    if (home) {                                                        /* a relative path starts in the home folder */
        for (e += 2; *e == '/'; e++) {}
        if (!*e) out->path[n++] = '.';
    } else if (!*e) {
        out->path[n++] = '/';
    }
    for (; *e; e++) {
        if (n + 1 >= PATH_MAX) return false;
        int hi = *e == '%' ? hex(e[1]) : -1, lo = hi >= 0 ? hex(e[2]) : -1;
        char c = lo >= 0 ? (char)(hi << 4 | lo) : *e;
        if (!c) return false;
        if (lo >= 0) e += 2;
        out->path[n++] = c;
    }
    while (n > 1 && out->path[n - 1] == '/') n--;
    out->path[n] = 0;
    return true;
}

size_t sftp_name_encode(const uint8_t *name, size_t n, char *out, size_t cap)
{
    static const char digits[] = "0123456789ABCDEF";
    size_t w = 0;
    if (!n || (name[0] == '.' && (n == 1 || (n == 2 && name[1] == '.')))) return 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = name[i];
        /* a % only where it would be read as one of ours; a name ~ would be read as the home folder */
        bool odd = c < 32 || c == 127 || (c == '~' && n == 1) || (c == '%' && n - i > 2 && hex((char)name[i + 1]) >= 0 && hex((char)name[i + 2]) >= 0);
        if (!c || c == '/' || w + (odd ? 3 : 1) >= cap) return 0;
        out[w++] = odd ? '%' : (char)c;
        if (!odd) continue;
        out[w++] = digits[c >> 4];
        out[w++] = digits[c & 15];
    }
    out[w] = 0;
    return w;
}
