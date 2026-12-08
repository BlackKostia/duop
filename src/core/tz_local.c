/* src/core/tz_local.c - the local time zone without libc (freestanding C23): the offset from UTC of the local time at an instant.
 *
 * The zone comes from TZ as glibc takes it: unset or empty - /etc/localtime; ":<file>" - that TZif file (relative names below
 * /usr/share/zoneinfo); anything else - that file when it reads as one ("Europe/Kyiv", "EST5EDT"), else a POSIX rule
 * ("EET-2EEST,M3.5.0/3,M10.5.0/4"; like glibc, its dates are applied from 1970 on). A TZif file is read once per process (its 64-bit
 * part: transitions and offsets); past its last transition the POSIX rule of its footer decides (current zoneinfo files are "slim": the rule
 * is all there is for today). Unknown or unreadable zones are UTC (offset 0). Used for DeletionDate of the trash, which the freedesktop
 * specification wants in local time. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tz.h"

typedef struct { int32_t kind, month, week, day, time; } TzWhen;          /* kind: 'M' (month.week.day), 'J' (1..365, no leap day), 'N' (0..365) */
typedef struct { int32_t std_off, dst_off; bool has_dst; TzWhen start, end; } TzRule;   /* offsets: seconds EAST of UTC */

static TzRule g_rule;
static int64_t g_trans[TZ_MAX_TRANS];
static int32_t g_trans_off[TZ_MAX_TRANS], g_first_off;
static uint32_t g_ntrans;
static bool g_loaded, g_has_rule;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static int64_t be64(const uint8_t *p) { return (int64_t)((uint64_t)be32(p) << 32 | be32(p + 4)); }

/* ---- POSIX TZ rules ---- */
static const char *num(const char *s, int32_t *v, int32_t max)
{
    if (*s < '0' || *s > '9') return nullptr;
    int32_t n = 0;
    while (*s >= '0' && *s <= '9') {
        n = n * 10 + (*s++ - '0');
        if (n > max) return nullptr;
    }
    *v = n;
    return s;
}

/* [+-]hh[:mm[:ss]] as seconds */
static const char *hms(const char *s, int32_t *out)
{
    int32_t sign = 1, h, m = 0, sec = 0;
    if (*s == '+' || *s == '-') sign = *s++ == '-' ? -1 : 1;
    if (!(s = num(s, &h, 167))) return nullptr;
    if (*s == ':' && !(s = num(s + 1, &m, 59))) return nullptr;
    if (s && *s == ':' && !(s = num(s + 1, &sec, 59))) return nullptr;
    *out = sign * (h * 3600 + m * 60 + sec);
    return s;
}

static const char *name(const char *s)
{
    if (*s == '<') {
        while (*s && *s != '>') s++;
        return *s ? s + 1 : nullptr;
    }
    const char *b = s;
    while ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')) s++;
    return s - b >= 3 ? s : nullptr;
}

static const char *when(const char *s, TzWhen *w)
{
    w->time = 7200;
    if (*s == 'M') {
        w->kind = 'M';
        if (!(s = num(s + 1, &w->month, 12)) || *s != '.' || !(s = num(s + 1, &w->week, 5)) || *s != '.' || !(s = num(s + 1, &w->day, 6))) return nullptr;
        if (w->month < 1 || w->week < 1) return nullptr;
    } else if (*s == 'J') {
        w->kind = 'J';
        if (!(s = num(s + 1, &w->day, 365)) || w->day < 1) return nullptr;
    } else {
        w->kind = 'N';
        if (!(s = num(s, &w->day, 365))) return nullptr;
    }
    if (*s == '/' && !(s = hms(s + 1, &w->time))) return nullptr;
    return s;
}

static bool tz_parse_rule(const char *s, TzRule *r)
{
    int32_t off;
    if (!(s = name(s)) || !(s = hms(s, &off))) return false;
    r->std_off = -off;                                                        /* POSIX counts west of UTC */
    r->has_dst = false;
    if (!*s) return true;
    if (!(s = name(s))) return false;
    r->dst_off = r->std_off + 3600;
    if (*s && *s != ',') {
        if (!(s = hms(s, &off))) return false;
        r->dst_off = -off;
    }
    if (!*s) {                                                                /* no dates: the US rules of POSIX */
        r->start = (TzWhen){'M', 3, 2, 0, 7200};
        r->end = (TzWhen){'M', 11, 1, 0, 7200};
    } else if (*s != ',' || !(s = when(s + 1, &r->start)) || *s != ',' || !(s = when(s + 1, &r->end)) || *s) {
        return false;
    }
    r->has_dst = true;
    return true;
}

/* ---- dates ---- */
static int64_t days_from_civil(int64_t y, int32_t m, int32_t d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int64_t year_of(int64_t t)
{
    int64_t z = (t >= 0 ? t : t - 86399) / 86400 + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 3 : mp - 9;
    return yoe + era * 400 + (m <= 2);
}

static bool leap(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

/* the local time (seconds since the epoch, as if UTC) at which the rule fires in year y */
static int64_t fires(const TzWhen *w, int64_t y)
{
    int64_t day;
    if (w->kind == 'M') {
        static const int8_t mdays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        int64_t first = days_from_civil(y, w->month, 1);
        int64_t wd = ((first % 7) + 11) % 7;                                    /* 1970-01-01 was a Thursday (4) */
        int64_t d = 1 + (w->day - wd + 7) % 7 + (w->week - 1) * 7;
        int64_t len = mdays[w->month - 1] + (w->month == 2 && leap(y));
        while (d > len) d -= 7;
        day = first + d - 1;
    } else {
        day = days_from_civil(y, 1, 1) + (w->kind == 'J' ? w->day - 1 + (leap(y) && w->day >= 60) : w->day);
    }
    return day * 86400 + w->time;
}

static int32_t rule_offset(const TzRule *r, int64_t t)
{
    if (!r->has_dst || t < -r->std_off) return r->std_off;                    /* before 1970 (local): standard time, as glibc does */
    int64_t y = year_of(t + r->std_off);
    int64_t s = fires(&r->start, y) - r->std_off, e = fires(&r->end, y) - r->dst_off;
    bool dst = s < e ? (t >= s && t < e) : !(t >= e && t < s);
    return dst ? r->dst_off : r->std_off;
}

/* ---- TZif ---- */
static bool parse_tzif(const uint8_t *d, size_t n)
{
    if (n < 44 || __builtin_memcmp(d, "TZif", 4)) return false;
    int v2 = d[4] >= '2';
    size_t at = 0, tsz = 4;
    for (int pass = 0; pass <= v2; pass++) {
        if (at + 44 > n) return false;
        uint32_t isut = be32(d + at + 20), isstd = be32(d + at + 24), leaps = be32(d + at + 28), times = be32(d + at + 32), types = be32(d + at + 36), chars = be32(d + at + 40);
        if (times > 1u << 20 || types > 256 || chars > 1u << 16 || leaps > 1u << 16 || isut > 256 || isstd > 256 || !types) return false;
        size_t body = times * tsz + times + types * 6 + chars + leaps * (tsz + 4) + isstd + isut;
        if (at + 44 + body > n) return false;
        if (pass < v2) {                                                       /* the 32-bit part of a v2+ file: skipped */
            at += 44 + body;
            tsz = 8;
            continue;
        }
        const uint8_t *tp = d + at + 44, *ip = tp + times * tsz, *ty = ip + times;
        g_first_off = (int32_t)be32(ty);
        uint32_t skip = times > TZ_MAX_TRANS ? times - TZ_MAX_TRANS : 0;      /* keep the most recent ones */
        g_ntrans = 0;
        for (uint32_t i = skip; i < times; i++) {
            if (ip[i] >= types) return false;
            g_trans[g_ntrans] = tsz == 8 ? be64(tp + i * 8) : (int64_t)(int32_t)be32(tp + i * 4);
            g_trans_off[g_ntrans++] = (int32_t)be32(ty + ip[i] * 6);
        }
        at += 44 + body;
    }
    if (v2 && at < n && d[at] == '\n') {                                      /* the footer: the POSIX rule after the last transition */
        char rule[128];
        size_t k = 0;
        for (at++; at < n && d[at] != '\n' && k < sizeof rule - 1; at++) rule[k++] = (char)d[at];
        rule[k] = 0;
        g_has_rule = k && at < n && tz_parse_rule(rule, &g_rule);
    }
    return true;
}

static bool load_file(const char *path)
{
    uint8_t *buf = mem_alloc(TZ_FILE_MAX);
    if (!buf) return false;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);
    size_t n = 0;
    if (fd >= 0) {
        for (intptr_t r; n < TZ_FILE_MAX && (r = sys_read_retry((int)fd, buf + n, TZ_FILE_MAX - n)) > 0;) n += (size_t)r;
        (void)os_close((int)fd);                                               /* fault-checked: read-only descriptor */
    }
    bool ok = n && parse_tzif(buf, n);
    if (!ok) {                                                                 /* no file, or a damaged one: UTC */
        g_ntrans = 0;
        g_has_rule = false;
        g_first_off = 0;
    }
    mem_free(buf);
    return ok;
}

static bool has_dotdot(const char *s)
{
    for (; *s; s++)
        if (s[0] == '.' && s[1] == '.') return true;
    return false;
}

static void load(void)
{
    g_loaded = true;
    g_ntrans = 0;
    g_has_rule = false;
    g_first_off = 0;
    const char *tz = nullptr;
    for (char **e = g_envp; e && *e; e++)
        if (str_starts_with(*e, "TZ=")) tz = *e + 3;
    char path[PATH_MAX];
    if (!tz || !*tz) {
        load_file("/etc/localtime");
        return;
    }
    bool file_only = *tz == ':';
    tz += file_only;
    bool named = *tz == '/' ? str_copy(path, tz, PATH_MAX) < PATH_MAX - 1 : !has_dotdot(tz) && path_join(path, "/usr/share/zoneinfo", tz, PATH_MAX) >= 0;
    if (named && load_file(path)) return;
    if (!file_only) g_has_rule = tz_parse_rule(tz, &g_rule);
}

void tz_reset(void) { g_loaded = false; }

int32_t tz_offset_at(int64_t utc)
{
    if (!g_loaded) load();
    if (!g_ntrans) return g_has_rule ? rule_offset(&g_rule, utc) : g_first_off;
    if (utc < g_trans[0]) return g_first_off;
    if (utc >= g_trans[g_ntrans - 1] && g_has_rule) return rule_offset(&g_rule, utc);
    uint32_t lo = 0, hi = g_ntrans;                                            /* the last transition at or before utc */
    while (hi - lo > 1) {
        uint32_t mid = (lo + hi) / 2;
        if (g_trans[mid] <= utc) lo = mid;
        else hi = mid;
    }
    return g_trans_off[lo];
}
