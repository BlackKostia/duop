/* src/ui/log_level.c - how bad a line of a log is, whatever its format (freestanding C23).
 *
 * A level is a word that stands where a level stands: in capitals, before a colon, in brackets, after `level=` or as the value of a JSON key. The same
 * word in a sentence ("no error found") says nothing. The first such word decides. Besides: <3> of the kernel and systemd, the 50 of
 * bunyan and pino, E1224 of glog, E/ of logcat, the 5xx of a web server, and SomethingError: of a programming language. */
#include "duop_string.h"
#include "duop_viewer.h"

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool upper(char c) { return c >= 'A' && c <= 'Z'; }
static bool letter(char c) { return upper(c) || (c >= 'a' && c <= 'z'); }

static int word_level(const char *w, size_t n)
{
    static const struct { char word[10]; uint8_t level; } known[] = {
        {"error", LOG_ERROR}, {"err", LOG_ERROR}, {"fatal", LOG_ERROR}, {"critical", LOG_ERROR}, {"crit", LOG_ERROR}, {"alert", LOG_ERROR}, {"emerg", LOG_ERROR},
        {"emergency", LOG_ERROR}, {"panic", LOG_ERROR}, {"severe", LOG_ERROR}, {"failed", LOG_ERROR}, {"warning", LOG_WARN}, {"warn", LOG_WARN}, {"wrn", LOG_WARN},
        {"info", LOG_INFO}, {"inf", LOG_INFO}, {"notice", LOG_INFO}, {"debug", LOG_DEBUG}, {"dbg", LOG_DEBUG}, {"trace", LOG_DEBUG}, {"verbose", LOG_DEBUG},
    };
    if (n < 3 || n > 9) return LOG_NONE;
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        size_t k = 0;
        while (k < n && (w[k] | 0x20) == known[i].word[k]) k++;
        if (k == n && (n == sizeof known[i].word || !known[i].word[n])) return known[i].level;
    }
    return LOG_NONE;
}

/* the word s[a .. b) stands where a level stands */
static bool in_place(const char *s, size_t n, size_t a, size_t b)
{
    char before = a ? s[a - 1] : ' ', after = b < n ? s[b] : ' ';
    if (digit(before) || before == '_' || before == '-' || before == '.' || before == '/' || digit(after) || after == '_' || after == '-' || after == '/' || after == '.') return false;
    bool caps = true;
    for (size_t i = a; i < b; i++) caps &= upper(s[i]);
    if (before == '"') {                                               /* "level":"error", and not the key "error": */
        size_t k = a - 1;
        while (k && s[k - 1] == ' ') k--;
        return after == '"' && k && (s[k - 1] == ':' || s[k - 1] == '=');
    }
    if (after == '=' || after == '(') return false;
    return caps || before == '=' || (after == ':' && !(b + 1 < n && s[b + 1] == ':')) || ((before == '[' || before == ':') && after == ']') || (before == '<' && after == '>') ||
           (before == '(' && after == ')');
}

/* ValueError:, java.io.IOException: */
static bool is_exception(const char *s, size_t n, size_t a, size_t b)
{
    size_t w = b - a;
    if (w <= 5 || !upper(s[a]) || (b < n && s[b] != ':')) return false;
    return !__builtin_memcmp(s + b - 5, "Error", 5) || (w > 9 && !__builtin_memcmp(s + b - 9, "Exception", 9));
}

static int at_start(const char *s, size_t n)
{
    if (n > 2 && s[0] == '<' && digit(s[1])) {
        int v = 0;
        size_t i = 1;
        for (; i < n && i < 4 && digit(s[i]); i++) v = v * 10 + (s[i] - '0');
        static const uint8_t of[8] = {LOG_ERROR, LOG_ERROR, LOG_ERROR, LOG_ERROR, LOG_WARN, LOG_INFO, LOG_INFO, LOG_DEBUG};
        if (i < n && s[i] == '>') return of[v & 7];
    }
    bool glog = n > 5 && digit(s[1]) && digit(s[2]) && digit(s[3]) && digit(s[4]) && s[5] == ' ';
    if (!glog && !(n > 2 && s[1] == '/' && letter(s[2]))) return LOG_NONE;
    return s[0] == 'E' || s[0] == 'F' ? LOG_ERROR : s[0] == 'W' ? LOG_WARN : s[0] == 'I' ? LOG_INFO : s[0] == 'D' || s[0] == 'V' ? LOG_DEBUG : LOG_NONE;
}

/* behind a '"' at s[i]: `HTTP/1.1" 503 ` of a web server, `"level":50` */
static int by_number(const char *s, size_t n, size_t i)
{
    if (i >= 8 && i + 5 <= n && !__builtin_memcmp(s + i - 8, "HTTP/", 5) && s[i + 1] == ' ' && digit(s[i + 2]) && digit(s[i + 3]) && digit(s[i + 4]))
        return s[i + 2] == '5' ? LOG_ERROR : s[i + 2] == '4' ? LOG_WARN : LOG_NONE;
    if (i >= 6 && i + 3 < n && !__builtin_memcmp(s + i - 6, "\"level", 6) && s[i + 1] == ':' && digit(s[i + 2]) && digit(s[i + 3]))
        return s[i + 2] >= '5' ? LOG_ERROR : s[i + 2] == '4' ? LOG_WARN : s[i + 2] == '3' ? LOG_INFO : LOG_DEBUG;
    return LOG_NONE;
}

int log_level(const char *s, size_t n, size_t *at, size_t *len)
{
    *at = *len = 0;
    if (n > LOG_LOOK) n = LOG_LOOK;
    int l = at_start(s, n);
    for (size_t i = 0; !l && i < n;) {
        if (!letter(s[i])) {
            if (s[i] == '"') l = by_number(s, n, i);
            i++;
            continue;
        }
        size_t a = i;
        while (i < n && letter(s[i])) i++;
        l = word_level(s + a, i - a);
        if (l && !in_place(s, n, a, i)) l = LOG_NONE;
        if (!l && (is_exception(s, n, a, i) || (!a && n >= 15 && !__builtin_memcmp(s, "Traceback (most", 15)))) l = LOG_ERROR;
        if (l) {
            *at = a;
            *len = i - a;
        }
    }
    return l;
}
