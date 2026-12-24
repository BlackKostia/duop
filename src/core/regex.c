/* src/core/regex.c - runs the program of regex_parse.c over the bytes of a line (freestanding C23).
 *
 * A state is the set of instructions that wait for the next byte; what follows it is worked out once and kept in a table, so a byte costs one
 * look-up. Conditions on a place (^ $ \b) are decided when the next byte is known: a state remembers only whether the byte before was a letter
 * of a word and whether the line has just begun. A full table is emptied. */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_regex_int.h"

#define STATES 256
#define END 256                    /* the "byte" behind the last one */
#define NEW (-1)
#define FOUND (-2)
#define WORDS (RE_CODE / 64)
enum { AT_START = 1, AFTER_WORD = 2 };

typedef struct State { uint64_t wait[WORDS]; uint32_t before; } State;

struct Regex {
    ReProg prog;
    int n;                                                             /* states so far; 0 is the start of a line */
    State st[STATES];
    int16_t next[STATES][END + 1];
};

static bool word_byte(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (c >= 0x80 && c < END); }

static int state_of(Regex *r, const State *s)
{
    for (int i = 0; i < r->n; i++)
        if (r->st[i].before == s->before && !__builtin_memcmp(r->st[i].wait, s->wait, sizeof s->wait)) return i;
    if (r->n == STATES) return NEW;
    r->st[r->n] = *s;
    for (int c = 0; c <= END; c++) r->next[r->n][c] = NEW;
    return r->n++;
}

static void begin(Regex *r)
{
    State first = {.before = AT_START};
    r->n = 0;
    (void)state_of(r, &first);
}

/* the place between a byte (or the start) and c fits the instruction */
static bool place_fits(int op, uint32_t before, int c)
{
    bool edge = ((before & AFTER_WORD) != 0) != word_byte(c);
    return op == RE_BOL ? (before & AT_START) != 0 : op == RE_EOL ? c == END : op == RE_WORDB ? edge : !edge;
}

typedef struct Walk { uint64_t seen[WORDS]; int16_t todo[RE_CODE + 1]; int n; } Walk;

static void go(Walk *w, int pc)
{
    uint64_t bit = 1ull << (pc & 63);
    if (w->seen[pc >> 6] & bit) return;
    w->seen[pc >> 6] |= bit;
    w->todo[w->n++] = (int16_t)pc;
}

/* the state after c in state from, or FOUND; NEW: the table is full */
static int step(Regex *r, const State *from, int c)
{
    Walk w = {.n = 0};
    State to = {.before = word_byte(c) ? AFTER_WORD : 0};
    for (int i = 0; i < WORDS; i++)
        for (uint64_t m = from->wait[i]; m; m &= m - 1) go(&w, i * 64 + __builtin_ctzll(m));
    go(&w, 0);                                                         /* a match may start at every byte */
    while (w.n) {
        int pc = w.todo[--w.n];
        const ReIns *in = &r->prog.code[pc];
        bool takes = false;
        switch (in->op) {
        case RE_MATCH: return FOUND;
        case RE_RANGE: takes = c >= in->x && c <= in->y; break;
        case RE_SET: takes = c < END && ((r->prog.sets[in->x][c >> 5] >> (c & 31)) & 1u); break;
        case RE_SPLIT: go(&w, pc + in->x); go(&w, pc + in->y); break;
        case RE_JMP: go(&w, pc + in->x); break;
        default: if (place_fits(in->op, from->before, c)) go(&w, pc + 1); break;
        }
        if (takes) to.wait[(pc + 1) >> 6] |= 1ull << ((pc + 1) & 63);
    }
    return state_of(r, &to);
}

[[gnu::noinline]] static int learn(Regex *r, int at, int c)
{
    int to = step(r, &r->st[at], c);
    if (to == NEW) {
        State from = r->st[at];
        begin(r);
        return step(r, &from, c);                                      /* there is room for this one now */
    }
    r->next[at][c] = (int16_t)to;
    return to;
}

bool regex_search(Regex *r, const uint8_t *s, size_t n)
{
    int at = 0;
    for (size_t i = 0; i < n; i++) {
        int to = r->next[at][s[i]];
        if (to < 0) {
            if (to == NEW) to = learn(r, at, s[i]);
            if (to == FOUND) return true;
        }
        at = to;
    }
    int to = r->next[at][END];
    return (to == NEW ? learn(r, at, END) : to) == FOUND;
}

int regex_new(const char *pattern, uint32_t flags, Regex **out)
{
    *out = nullptr;
    Regex *r = mem_alloc(sizeof *r);
    if (!r) return -ENOMEM;
    int e = regex_parse(pattern, flags, &r->prog);
    if (e) {
        mem_free(r);
        return e;
    }
    begin(r);
    *out = r;
    return 0;
}

void regex_free(Regex *r) { mem_free(r); }
