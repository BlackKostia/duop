/* src/ui/syntax.c - highlighting of one line of text by the kind of its file (freestanding C23).
 *
 * A language is a row of g_langs: how its comments start, what quotes it has and its words between blanks; the file's name or extension
 * picks the row (g_names). A line is coloured on its own, so a comment or string that began on an earlier line is not known. Text is
 * drawn in whole UTF-8 characters, never byte by byte. */
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "duop_viewer.h"

enum {
    F_KEYS = 1,                    /* `name:` / `name =` at the start of a line is a key, also "name": */
    F_PROSE = 2,                   /* an apostrophe after a letter is no quote */
    F_CHAR = 4,                    /* '...' is one character: 'a in Rust and C++14's 1'000 are not strings */
    F_NOCASE = 8,                  /* words in any case */
    F_TICK = 16,                   /* `...` is a string too */
    F_SECTION = 32,                /* [section] */
    F_DIRECTIVE = 64,              /* #include, #[derive]: the word after a leading '#' */
    F_AT = 128,                    /* @decorator, @media */
};

typedef struct Lang { const char *line[2], *open, *close; uint32_t flags; const char *words; } Lang;

#define C_WORDS " auto break case char const constexpr continue default do double else enum extern float for goto if inline int long nullptr register return " \
    "short signed sizeof static struct switch typedef typeof union unsigned void volatile while bool true false NULL "
#define CXX_WORDS C_WORDS "catch class co_await co_return concept delete explicit export final friend mutable namespace new noexcept operator override private protected " \
    "public requires template this throw try typename using virtual "
#define JS_WORDS " abstract any as async await boolean break case catch class const continue debugger declare default delete do else enum export extends false finally for " \
    "from function if implements import in instanceof interface keyof let namespace new null number of private protected public readonly return " \
    "static string super switch this throw true try type typeof undefined unknown var void while yield "
#define JVM_WORDS " abstract as assert boolean break byte case catch char class companion const continue data default do double else enum extends false final finally float for " \
    "fun if implements import in instanceof int interface internal is long native new null object override package private protected public record " \
    "return sealed short static super suspend switch synchronized this throw throws true try val var void volatile when while yield "
#define SH_WORDS " if then else elif fi for in do done while until case esac function return local export readonly declare set unset shift exit break continue source trap eval exec " \
    "echo printf read test cd true false "
#define SQL_WORDS " add all alter and as asc begin between by cascade case check column commit constraint create cross database default delete desc distinct drop else end exists " \
    "foreign from full function grant group having if in index inner insert into is join key left like limit not null offset on or order outer primary " \
    "references returning right rollback select set table then transaction trigger union unique update using values view when where with " \
    "integer bigint text varchar boolean timestamp numeric true false "

enum { L_NONE, L_PY, L_SH, L_ASM, L_MAKE, L_C, L_CXX, L_JSON, L_MD, L_GO, L_RUST, L_JS, L_JVM, L_YAML, L_TOML, L_INI, L_SQL, L_MARKUP, L_CSS, L_DOCKER, L_LUA, L_DIFF, L_LOG };

static const Lang g_langs[] = {
    [L_PY] = {{"#"}, 0, 0, F_AT, " and as assert async await break case class continue def del elif else except False finally for from global if import in is lambda match None "
        "nonlocal not or pass raise return self True try while with yield "},
    [L_SH] = {{"#"}, 0, 0, F_TICK, SH_WORDS},
    [L_ASM] = {{"//", "#"}, "/*", "*/", 0, " mov movzx movsx lea push pop call ret jmp je jne jz jnz ja jae jb jbe jg jge jl jle cmp test add sub mul imul div idiv inc dec and or xor "
        "not neg shl shr sar syscall nop ldr ldp str stp adr adrp bl b br blr cbz cbnz tbz tbnz svc rep movsb "},
    [L_MAKE] = {{"#"}, 0, 0, F_KEYS, " include define endef ifeq ifneq ifdef ifndef else endif export override wildcard patsubst foreach shell "
        "if elseif function set add_executable add_library target_link_libraries project find_package endfunction "},
    [L_C] = {{"//"}, "/*", "*/", F_CHAR | F_DIRECTIVE, C_WORDS},
    [L_CXX] = {{"//"}, "/*", "*/", F_CHAR | F_DIRECTIVE, CXX_WORDS},
    [L_JSON] = {{"//"}, "/*", "*/", F_KEYS, " true false null "},
    [L_MD] = {{0}, 0, 0, F_PROSE | F_TICK, " "},
    [L_GO] = {{"//"}, "/*", "*/", F_CHAR | F_TICK, " any bool break byte case chan const continue default defer else error fallthrough false float64 for func go goto if import int "
        "int32 int64 interface make map nil package range return rune select string struct switch true type uint32 uint64 var "},
    [L_RUST] = {{"//"}, "/*", "*/", F_CHAR | F_DIRECTIVE, " as async await bool break const continue crate dyn else enum extern f32 f64 false fn for i32 i64 if impl in let loop match "
        "mod move mut None Ok Err Option pub ref return Result self Self Some static str String struct super trait true type u8 u32 u64 unsafe use usize Vec where while "},
    [L_JS] = {{"//"}, "/*", "*/", F_TICK | F_AT, JS_WORDS},
    [L_JVM] = {{"//"}, "/*", "*/", F_CHAR | F_AT, JVM_WORDS},
    [L_YAML] = {{"#"}, 0, 0, F_KEYS | F_PROSE, " true false null yes no on off "},
    [L_TOML] = {{"#"}, 0, 0, F_KEYS | F_SECTION, " true false "},
    [L_INI] = {{"#", ";"}, 0, 0, F_KEYS | F_SECTION | F_PROSE, " true false yes no on off "},
    [L_SQL] = {{"--"}, "/*", "*/", F_NOCASE, SQL_WORDS},
    [L_MARKUP] = {{0}, "<!--", "-->", F_PROSE, " "},
    [L_CSS] = {{"//"}, "/*", "*/", F_AT, " important inherit initial none auto "},
    [L_DOCKER] = {{"#"}, 0, 0, 0, " FROM AS RUN CMD LABEL EXPOSE ENV ADD COPY ENTRYPOINT VOLUME USER WORKDIR ARG ONBUILD STOPSIGNAL HEALTHCHECK SHELL "},
    [L_LUA] = {{"--"}, "--[[", "]]", 0, " and break do else elseif end false for function goto if in local nil not or repeat return self then true until while "},
    [L_DIFF] = {{0}, 0, 0, 0, " "},
    [L_LOG] = {{0}, 0, 0, F_PROSE, " "},
};

/* ".ext" is an extension, anything else a whole file name; any case */
static const struct { const char *names; uint8_t lang; } g_names[] = {
    {" .py .pyi .pyw SConstruct ", L_PY}, {" .sh .bash .zsh .fish .ksh .bashrc .zshrc .profile PKGBUILD ", L_SH}, {" .s .asm .inc ", L_ASM},
    {" Makefile GNUmakefile .mk CMakeLists.txt .cmake ", L_MAKE}, {" .c .h ", L_C}, {" .cc .cpp .cxx .hpp .hh .cu .ino ", L_CXX},
    {" .json .jsonc .json5 .ipynb ", L_JSON}, {" .md .markdown ", L_MD}, {" .go ", L_GO}, {" .rs ", L_RUST}, {" .js .mjs .cjs .jsx .ts .tsx .mts ", L_JS},
    {" .java .kt .kts .scala .groovy .gradle .cs ", L_JVM}, {" .yml .yaml ", L_YAML}, {" .toml ", L_TOML},
    {" .ini .cfg .conf .cnf .env .properties .service .timer .socket .mount .desktop .editorconfig .gitconfig duoprc .keymap .lang .layout ", L_INI},
    {" .sql ", L_SQL}, {" .html .htm .xml .svg .xhtml .vue ", L_MARKUP}, {" .css .scss .less ", L_CSS}, {" Dockerfile Containerfile .dockerfile ", L_DOCKER},
    {" .lua ", L_LUA}, {" .diff .patch ", L_DIFF}, {" .log .err syslog messages dmesg maillog access_log error_log ", L_LOG},
};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_alpha(char c) { return c == '_' || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z'); }
static bool is_ident(char c) { return is_alpha(c) || is_digit(c); }
static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* the n bytes at w are one of the words of " a b c " */
static bool has_word(const char *words, const char *w, size_t n, bool nocase)
{
    for (const char *p = words; *p; ) {
        while (*p == ' ') p++;
        size_t i = 0;
        while (i < n && p[i] && p[i] != ' ' && (nocase ? low(p[i]) == low(w[i]) : p[i] == w[i])) i++;
        if (n && i == n && p[i] == ' ') return true;
        while (*p && *p != ' ') p++;
    }
    return false;
}

static int by_name(const char *name, size_t n)
{
    const char *ext = nullptr;
    for (size_t i = 0; i < n; i++)
        if (name[i] == '.') ext = name + i;
    for (size_t i = 0; i < COUNT(g_names); i++)
        if (has_word(g_names[i].names, name, n, true) || (ext && has_word(g_names[i].names, ext, (size_t)(name + n - ext), true))) return g_names[i].lang;
    return str_starts_with(name, "Dockerfile.") ? L_DOCKER : L_NONE;
}

int syntax_detect(const char *path)
{
    if (!path || !*path) return L_NONE;
    const char *name = path_basename(path);
    if (str_starts_with(name, "vfs_view_") && str_len(name) > 18) name += 18;   /* a file of a server: pkg_vfs_job.c puts its name behind a number */
    size_t n = str_len(name), e = n;
    int id = by_name(name, n);
    while (e && name[e - 1] != '.') e--;
    if (!id && e > 1 && has_word(" gz zst xz bz2 lzma ", name + e, n - e, true)) id = by_name(name, n = e - 1);   /* what is packed in it */
    for (e = n; e && (is_digit(name[e - 1]) || name[e - 1] == '-'); e--) {}
    if (id || e == n || !e) return id;
    if (name[e] != '-') e--;
    return by_name(name, e) == L_LOG ? L_LOG : L_NONE;                 /* app.log.1, syslog-20261224: put aside by logrotate */
}

typedef struct Pen { ScreenBuffer *scr; const Theme *th; int x, y, left; uint32_t bg; size_t skip, take; } Pen;   /* bytes not drawn, then those that are */

/* n bytes in one colour, cut at the width that is left; in pieces that end between characters */
static void span(Pen *p, const char *s, size_t n, uint32_t fg, int attr)
{
    char buf[132];
    size_t off = n < p->skip ? n : p->skip;
    p->skip -= off;
    s += off;
    n -= off;
    if (n > p->take) n = p->take;
    p->take -= n;
    ScreenBuffer_set_pen(p->scr, fg, p->bg, attr);
    while (n && p->left > 0) {
        size_t k = n < sizeof buf - 1 ? n : sizeof buf - 1;
        if (k < n)
            while (k > 1 && ((uint8_t)s[k] & 0xC0) == 0x80) k--;
        mem_copy(buf, s, k);
        buf[k] = 0;
        int w = ScreenBuffer_draw_text(p->scr, p->x, p->y, buf, p->left);
        p->x += w;
        p->left = w < utf8_display_width(buf) ? 0 : p->left - w;   /* cut: a narrow character must not fill the gap */
        s += k;
        n -= k;
    }
}

static size_t string_len(const char *s, uint32_t flags)
{
    char q = s[0];
    size_t n = 1;
    while (s[n] && s[n] != q) n += s[n] == '\\' && s[n + 1] ? 2 : 1;
    if (q == '\'' && (flags & F_CHAR)) {
        bool one = s[n] && n > 1 && (s[1] == '\\' ? n <= 12 : n == 2 || (uint8_t)s[1] >= 0xC0);
        if (!one || n > 12) return 0;
    }
    return s[n] ? n + 1 : n;
}

static size_t number_len(const char *s)
{
    size_t n = 1;
    while (is_ident(s[n]) || (s[n] == '.' && is_digit(s[n + 1]))) n++;
    return n;
}

/* `name:` or `name =` at the start: the length of the name, quotes and all, else 0 */
static size_t key_len(const char *s, bool colon_only)
{
    size_t n = 0;
    if (s[0] == '"') {
        n = string_len(s, 0);
    } else {
        while (is_ident(s[n]) || (n && (s[n] == '-' || s[n] == '.' || s[n] == '/'))) n++;
    }
    size_t e = n;
    while (n && (s[e] == ' ' || s[e] == '\t')) e++;
    return n && (s[e] == ':' || (s[e] == '=' && !colon_only)) ? n : 0;
}

static void draw_diff(Pen *p, const char *s, size_t n)
{
    const Theme *t = p->th;
    bool head = str_starts_with(s, "+++") || str_starts_with(s, "---") || str_starts_with(s, "diff ") || str_starts_with(s, "index ");
    span(p, s, n, head ? t->muted : s[0] == '+' ? t->ok_fg : s[0] == '-' ? t->err_fg : s[0] == '@' ? t->link_fg : t->text, ATTR_NONE);
}

/* the level words of a log, whatever its format; false: an ordinary word */
static bool draw_level(Pen *p, const char *s, size_t n)
{
    static const char *const words[4] = {" error err fatal critical crit alert emerg panic failed failure ", " warning warn ", " info notice ok ", " debug trace "};
    const uint32_t fg[4] = {p->th->err_fg, p->th->warn_fg, p->th->ok_fg, p->th->muted};
    for (int i = 0; i < 4; i++)
        if (has_word(words[i], s, n, true)) {
            span(p, s, n, fg[i], i < 2 ? ATTR_BOLD : ATTR_NONE);
            return true;
        }
    return false;
}

/* the whole line in the colour of its level, the word that says it in bold; false: an ordinary line, or good news */
static bool draw_log(Pen *p, const char *s, size_t n)
{
    size_t at, len;
    int l = log_level(s, n, &at, &len);
    if (l != LOG_ERROR && l != LOG_WARN && l != LOG_DEBUG) return false;
    uint32_t fg = l == LOG_ERROR ? p->th->err_fg : l == LOG_WARN ? p->th->warn_fg : p->th->muted;
    span(p, s, at, fg, ATTR_NONE);
    span(p, s + at, len, fg, l == LOG_DEBUG ? ATTR_NONE : ATTR_BOLD);
    span(p, s + at + len, n - at - len, fg, ATTR_NONE);
    return true;
}

static size_t comment_len(const Lang *l, const char *s, const char *start)
{
    for (int i = 0; i < 2 && l->line[i]; i++) {
        bool glued = l->line[i][0] == '#' && s > start && s[-1] != ' ' && s[-1] != '\t' && s[-1] != ';';   /* $#, a#b */
        if (l == &g_langs[L_ASM] && s[0] == '#' && s > start && s[1] != ' ') continue;                                  /* #16 is a number on ARM */
        if (s[0] == '/' && s > start && s[-1] == ':') continue;                                            /* https://... */
        if (!glued && str_starts_with(s, l->line[i]) && !(l->open && str_starts_with(s, l->open))) return str_len(s);
    }
    if (!l->open || !str_starts_with(s, l->open)) return 0;
    size_t n = str_len(l->open), c = str_len(l->close);
    while (s[n] && !str_starts_with(s + n, l->close)) n++;
    return s[n] ? n + c : n;
}

/* what stands out only as the first thing on a line; returns its length */
static size_t draw_head(Pen *p, int id, const char *s)
{
    const Lang *l = &g_langs[id];
    const Theme *t = p->th;
    size_t n = 0;
    if (id == L_MD) {
        while (s[n] == '#') n++;
        if ((n && s[n] == ' ') || s[0] == '>' || str_starts_with(s, "```")) {
            size_t all = str_len(s);
            span(p, s, all, s[0] == '#' ? t->accent : t->muted, s[0] == '#' ? ATTR_BOLD : ATTR_NONE);
            return all;
        }
        return 0;
    }
    if ((l->flags & F_SECTION) && s[0] == '[') {
        while (s[n] && s[n] != ']') n++;
        while (s[n] == ']') n++;
    }
    if ((l->flags & F_DIRECTIVE) && s[0] == '#') {
        for (n = 1; s[n] == ' ' || s[n] == '[' || s[n] == '!'; n++) {}
        while (is_ident(s[n])) n++;
        span(p, s, n, t->accent, ATTR_BOLD);
        return n;
    }
    size_t dash = 0;
    if (id == L_YAML)
        while (s[dash] == '-' && s[dash + 1] == ' ') dash += 2;
    span(p, s, dash, t->text, ATTR_NONE);
    if (!n && (l->flags & F_KEYS)) n = key_len(s + dash, id == L_YAML || id == L_JSON);
    if (n) span(p, s + dash, n, t->dir_fg, ATTR_NONE);
    return dash + n;
}

/* one token at s (start: the line it is in); returns its length, at least 1 */
static size_t draw_token(Pen *p, int id, const char *s, const char *start)
{
    const Lang *l = &g_langs[id];
    const Theme *t = p->th;
    char c = s[0], before = s > start ? s[-1] : ' ';
    size_t n = comment_len(l, s, start);
    if (n) { span(p, s, n, t->muted, ATTR_NONE); return n; }
    if (c == '"' || (c == '\'' && !((l->flags & F_PROSE) && (is_ident(before) || (uint8_t)before >= 0x80))) || (c == '`' && (l->flags & F_TICK))) {
        n = string_len(s, l->flags);
        if (n) {
            size_t e = n;
            while (s[e] == ' ') e++;
            span(p, s, n, id == L_JSON && s[e] == ':' ? t->dir_fg : t->exec_fg, ATTR_NONE);
            return n;
        }
    }
    if (is_digit(c)) { n = number_len(s); span(p, s, n, t->warn_fg, ATTR_NONE); return n; }
    if (id == L_MARKUP && c == '<') {
        for (n = s[1] == '/' || s[1] == '?' || s[1] == '!' ? 2 : 1; is_ident(s[n]) || s[n] == '-' || s[n] == ':'; n++) {}
        span(p, s, n, t->accent, ATTR_BOLD);
        return n;
    }
    if (is_alpha(c) || (c == '@' && (l->flags & F_AT) && is_alpha(s[1]))) {
        for (n = 1; is_ident(s[n]); n++) {}
        if (id == L_LOG && draw_level(p, s, n)) return n;
        bool word = c == '@' || has_word(l->words, s, n, l->flags & F_NOCASE);
        span(p, s, n, word ? t->accent : t->text, word ? ATTR_BOLD : ATTR_NONE);
        return n;
    }
    for (n = 1; (uint8_t)c >= 0x80 && ((uint8_t)s[n] & 0xC0) == 0x80; n++) {}
    span(p, s, n, t->text, ATTR_NONE);
    return n;
}

void syntax_draw_part(ScreenBuffer *scr, int x, int y, const char *line, size_t from, size_t len, int max_w,
                      const char *path, const Theme *theme, uint32_t bg)
{
    int id = syntax_detect(path);
    Pen p = {scr, theme, x, y, max_w, bg, from, len};
    size_t n = 0;
    if (id == L_NONE) { span(&p, line, str_len(line), theme->text, ATTR_NONE); return; }
    if (id == L_DIFF) { draw_diff(&p, line, str_len(line)); return; }
    if (id == L_LOG && draw_log(&p, line, str_len(line))) return;
    while (line[n] == ' ') n++;
    span(&p, line, n, theme->text, ATTR_NONE);
    n += draw_head(&p, id, line + n);
    while (line[n] && p.left > 0 && p.take) n += draw_token(&p, id, line + n, line);
}

void syntax_draw_line(ScreenBuffer *scr, int x, int y, const char *line, int max_w,
                      const char *path, const Theme *theme, uint32_t bg)
{
    syntax_draw_part(scr, x, y, line, 0, SIZE_MAX, max_w, path, theme, bg);
}
