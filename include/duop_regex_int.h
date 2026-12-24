/* duop_regex_int.h - inside src/core/regex*.c: the program that regex_parse.c writes and regex.c runs. Jumps are relative, so a piece of code can be moved and copied. */
#ifndef DUOP_REGEX_INT_H
#define DUOP_REGEX_INT_H
#include "duop_regex.h"

#define RE_CODE 1024               /* instructions */
#define RE_SETS 64
#define RE_DEPTH 16                /* parentheses in parentheses */

enum { RE_RANGE, RE_SET, RE_SPLIT, RE_JMP, RE_BOL, RE_EOL, RE_WORDB, RE_INWORD, RE_MATCH };

typedef struct ReIns { int16_t op, x, y; } ReIns;      /* RANGE bytes x..y; SET number x; SPLIT to +x and +y; JMP to +x */

typedef struct ReProg {
    ReIns code[RE_CODE];
    uint32_t sets[RE_SETS][8];     /* a bit for each byte */
    int n, nsets;
} ReProg;

int regex_parse(const char *pattern, uint32_t flags, ReProg *out);     /* 0 or -EINVAL */
#define RE_LOW 0x600u
#define RE_HIGH 24

typedef struct CharClass {
    uint32_t low[RE_LOW / 32];
    uint32_t high[RE_HIGH][2];
    int n;
} CharClass;

/* false: too big a set or program */
bool re_class_add(CharClass *c, uint32_t lo, uint32_t hi, bool nocase);
bool re_class_negate(CharClass *c);
bool re_class_emit(ReProg *p, const CharClass *c);
bool re_emit(ReProg *p, int op, int x, int y);
bool re_alt(ReProg *p, int a, int b);          /* what is at a .. b and what is at b .. the end become alternatives */
bool re_more(ReProg *p);                       /* any number of continuation bytes */
#endif
