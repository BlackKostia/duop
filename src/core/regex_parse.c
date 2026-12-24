/* src/core/regex_parse.c - a pattern becomes a program of byte ranges and jumps (freestanding C23; duop_regex.h says what is understood). */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_regex_int.h"

#define REPEAT_MAX 100

typedef struct Parser { const char *s; ReProg *p; bool nocase; int depth; } Parser;

bool re_emit(ReProg *p, int op, int x, int y)
{
    if (p->n >= RE_CODE) return false;
    p->code[p->n++] = (ReIns){(int16_t)op, (int16_t)x, (int16_t)y};
    return true;
}

static bool insert(ReProg *p, int at, int op, int x, int y)
{
    if (!re_emit(p, op, x, y)) return false;
    mem_move(&p->code[at + 1], &p->code[at], (size_t)(p->n - 1 - at) * sizeof p->code[0]);
    p->code[at] = (ReIns){(int16_t)op, (int16_t)x, (int16_t)y};
    return true;
}

bool re_alt(ReProg *p, int a, int b)
{
    return insert(p, b, RE_JMP, p->n - b + 1, 0) && insert(p, a, RE_SPLIT, 1, b - a + 2);
}

/* one code point; a byte that starts none stands for itself */
static uint32_t next_cp(const char **s)
{
    const uint8_t *u = (const uint8_t *)*s;
    int more = u[0] >= 0xF0 ? 3 : u[0] >= 0xE0 ? 2 : u[0] >= 0xC2 ? 1 : 0;
    uint32_t cp = more ? u[0] & (0x3Fu >> more) : u[0];
    for (int i = 1; i <= more; i++) {
        if ((u[i] & 0xC0) != 0x80) { more = 0; cp = u[0]; break; }
        cp = cp << 6 | (u[i] & 0x3Fu);
    }
    *s += more + 1;
    return cp;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)(c | 0x20);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* the character behind a backslash that stands for one character, -1: none such */
static int32_t escaped(Parser *q)
{
    char c = *q->s;
    if (c == 't') { q->s++; return '\t'; }
    if (c == 'x') {
        int a = hex_digit(q->s[1]), b = a < 0 ? -1 : hex_digit(q->s[2]);
        if (b < 0) return -1;
        q->s += 3;
        return a * 16 + b;
    }
    if (!c || (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z')) return -1;
    return (int32_t)next_cp(&q->s);
}

/* \d \w \s and [:names:]; false: no such one */
static bool add_kind(CharClass *c, const char *name, size_t n)
{
    static const struct { const char *name, *ranges; } kinds[] = {
        {"d", "09"}, {"w", "09AZaz__"}, {"s", "  \t\r"}, {"digit", "09"}, {"alpha", "AZaz"}, {"alnum", "09AZaz"}, {"space", "  \t\r"},
        {"upper", "AZ"}, {"lower", "az"}, {"xdigit", "09AFaf"}, {"punct", "!/:@[`{~"},
    };
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
        if (str_len(kinds[i].name) != n || !str_starts_with(name, kinds[i].name)) continue;
        for (const char *r = kinds[i].ranges; *r; r += 2) (void)re_class_add(c, (uint8_t)r[0], (uint8_t)r[1], false);
        return true;
    }
    return false;
}

/* \d and the like at s (behind the backslash) added to c; \D is all the others */
static bool add_escape(Parser *q, CharClass *c)
{
    char k = (char)(*q->s | 0x20);
    CharClass one = {0};
    if ((k != 'd' && k != 'w' && k != 's') || !add_kind(&one, &k, 1)) return false;
    if (k == 'w') (void)re_class_add(&one, 0xC0, 0x52F, false);        /* the letters of Latin, Greek and Cyrillic */
    if (*q->s++ != k && !re_class_negate(&one)) return false;
    for (size_t i = 0; i < RE_LOW / 32; i++) c->low[i] |= one.low[i];
    for (int i = 0; i < one.n; i++)
        if (!re_class_add(c, one.high[i][0], one.high[i][1], false)) return false;
    return true;
}

static bool one_char(Parser *q, uint32_t *cp)
{
    if (!*q->s) return false;
    if (*q->s != '\\') { *cp = next_cp(&q->s); return true; }
    q->s++;
    int32_t e = escaped(q);
    *cp = (uint32_t)e;
    return e >= 0;
}

static bool class_item(Parser *q, CharClass *c)
{
    if (q->s[0] == '[' && q->s[1] == ':') {
        const char *name = q->s + 2, *e = name;
        while (*e >= 'a' && *e <= 'z') e++;
        if (e[0] != ':' || e[1] != ']') return false;
        q->s = e + 2;
        return add_kind(c, name, (size_t)(e - name));
    }
    if (q->s[0] == '\\' && q->s[1]) {
        const char *was = q->s++;
        if (add_escape(q, c)) return true;
        q->s = was;
    }
    uint32_t lo, hi;
    if (!one_char(q, &lo)) return false;
    hi = lo;
    if (q->s[0] == '-' && q->s[1] && q->s[1] != ']') {
        q->s++;
        if (!one_char(q, &hi) || hi < lo) return false;
    }
    return re_class_add(c, lo, hi, q->nocase);
}

/* [...], s behind the bracket */
static bool brackets(Parser *q)
{
    CharClass c = {0};
    bool not = *q->s == '^';
    if (not) q->s++;
    bool first = true;                                                 /* a ']' right at the start is a character */
    for (; first || *q->s != ']'; first = false)
        if (!class_item(q, &c)) return false;
    q->s++;
    return (!not || re_class_negate(&c)) && re_class_emit(q->p, &c);
}

bool re_more(ReProg *p) { return re_emit(p, RE_SPLIT, 1, 3) && re_emit(p, RE_RANGE, 0x80, 0xBF) && re_emit(p, RE_JMP, -2, 0); }

/* any character: a byte that is no continuation and those that follow it, whatever the encoding is */
static bool any(ReProg *p)
{
    int at = p->n;
    return re_emit(p, RE_RANGE, 0, 0x7F) && re_emit(p, RE_RANGE, 0xC0, 0xFF) && re_alt(p, at, at + 1) && re_more(p);
}

static bool literal(Parser *q, uint32_t cp)
{
    CharClass c = {0};
    return re_class_add(&c, cp, cp, q->nocase) && re_class_emit(q->p, &c);
}

static bool alternatives(Parser *q);

static bool group(Parser *q)
{
    if (q->s[0] == '?') {
        if (q->s[1] != ':') return false;
        q->s += 2;
    }
    if (++q->depth > RE_DEPTH || !alternatives(q) || *q->s != ')') return false;
    q->depth--;
    q->s++;
    return true;
}

static bool atom(Parser *q)
{
    char ch = *q->s;
    switch (ch) {
    case '(': q->s++; return group(q);
    case '[': q->s++; return brackets(q);
    case '.': q->s++; return any(q->p);
    case '^': q->s++; return re_emit(q->p, RE_BOL, 0, 0);
    case '$': q->s++; return re_emit(q->p, RE_EOL, 0, 0);
    case '*': case '+': case '?': return false;                        /* nothing to repeat */
    case '\\': break;
    default: return literal(q, next_cp(&q->s));
    }
    q->s++;
    if (*q->s == 'b' || *q->s == 'B') return re_emit(q->p, *q->s++ == 'b' ? RE_WORDB : RE_INWORD, 0, 0);
    CharClass c = {0};
    if (add_escape(q, &c)) return re_class_emit(q->p, &c);
    int32_t e = escaped(q);
    return e >= 0 && literal(q, (uint32_t)e);
}

static int count_number(const char **s)
{
    int n = -1;
    for (; **s >= '0' && **s <= '9'; (*s)++) n = n > REPEAT_MAX ? n : (n < 0 ? 0 : n) * 10 + (**s - '0');
    return n;
}

/* {m} {m,} {m,n}: false when it is none of them, then it is plain text */
static bool counts(const char **s, int *lo, int *hi)
{
    const char *t = *s + 1;
    *lo = *hi = count_number(&t);
    if (*lo < 0) return false;
    if (*t == ',') {
        t++;
        *hi = count_number(&t);
        if (*hi < 0) *hi = -1;
    }
    if (*t != '}') return false;
    *s = t + 1;
    return true;
}

/* the code from `at` on, lo to hi times (hi -1: any number) */
static bool repeat(ReProg *p, int at, int lo, int hi)
{
    ReIns one[RE_CODE / 4];
    int n = p->n - at;
    if (lo > REPEAT_MAX || hi > REPEAT_MAX || (hi >= 0 && hi < lo)) return false;
    if (hi < 0 && lo <= 1) {
        if (lo) return re_emit(p, RE_SPLIT, -n, 1);
        return insert(p, at, RE_SPLIT, 1, n + 2) && re_emit(p, RE_JMP, -n - 1, 0);
    }
    if (lo == 0 && hi == 1) return insert(p, at, RE_SPLIT, 1, n + 1);
    if (n > RE_CODE / 4) return false;
    __builtin_memcpy(one, &p->code[at], (size_t)n * sizeof one[0]);
    p->n = at;
    for (int i = 0; i < (hi < 0 ? lo + 1 : hi); i++) {
        if (i >= lo && !re_emit(p, RE_SPLIT, 1, hi < 0 ? n + 2 : (hi - i) * (n + 1))) return false;   /* enough of them: the rest may be left out */
        for (int k = 0; k < n; k++)
            if (!re_emit(p, one[k].op, one[k].x, one[k].y)) return false;
    }
    return hi >= 0 || re_emit(p, RE_JMP, -n - 1, 0);
}

static bool sequence(Parser *q)
{
    while (*q->s && *q->s != '|' && *q->s != ')') {
        int at = q->p->n, lo, hi;
        if (!atom(q)) return false;
        for (;;) {
            char c = *q->s;
            if (c == '*' || c == '+' || c == '?') {
                q->s++;
                lo = c == '+';
                hi = c == '?' ? 1 : -1;
            } else if (c != '{' || !counts(&q->s, &lo, &hi)) {
                break;
            }
            if (*q->s == '?') q->s++;                                  /* the shortest match is as good as the longest */
            if (!repeat(q->p, at, lo, hi)) return false;
        }
    }
    return true;
}

static bool alternatives(Parser *q)
{
    int start = q->p->n;
    if (!sequence(q)) return false;
    while (*q->s == '|') {
        int at = q->p->n;
        q->s++;
        if (!sequence(q) || !re_alt(q->p, start, at)) return false;
    }
    return true;
}

int regex_parse(const char *pattern, uint32_t flags, ReProg *out)
{
    Parser q = {pattern, out, (flags & REGEX_NOCASE) != 0, 0};
    out->n = out->nsets = 0;
    if (flags & REGEX_LITERAL) {
        while (*q.s)
            if (!literal(&q, next_cp(&q.s))) return -EINVAL;
    } else {
        if (str_starts_with(q.s, "(?i)")) {
            q.nocase = true;
            q.s += 4;
        }
        if (!alternatives(&q) || *q.s) return -EINVAL;
    }
    return re_emit(out, RE_MATCH, 0, 0) ? 0 : -EINVAL;
}
