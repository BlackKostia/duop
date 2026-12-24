/* duop_regex.h - regular expressions over the bytes of one line of UTF-8 text (src/core/regex*.c).
 *
 * Knows . [a-z] [^...] [[:digit:]] \d \w \s \D \W \S \b \B ^ $ | ( ) (?: ) * + ? {m,n} \xHH and, first in the pattern, (?i). A match costs one table look-up
 * per byte whatever the pattern is (a lazily built automaton, no backtracking); back references and look-around do not exist. */
#ifndef DUOP_REGEX_H
#define DUOP_REGEX_H
#include "duop_abi.h"

#define REGEX_NOCASE 1u            /* letters of any case: Latin, Greek, Cyrillic */
#define REGEX_LITERAL 2u           /* the pattern is plain text */

typedef struct Regex Regex;

DUOP_NODISCARD int regex_new(const char *pattern, uint32_t flags, Regex **out);   /* 0, -EINVAL (not an expression, or too big a one) or -ENOMEM */
void regex_free(Regex *r);                                                         /* NULL is fine */
bool regex_search(Regex *r, const uint8_t *s, size_t n);                           /* somewhere in s[0 .. n), a line without its newline */
#endif
