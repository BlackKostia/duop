/* src/fs/drop_stack.c - the list of the Drop Stack (freestanding C23).
 *
 * Absolute paths in the order they were added, each once, at most DROP_STACK_MAX. An entry whose file is moved or deleted from the stack is
 * marked "leaving" first and dropped by drop_stack_settle only when the file is really gone: a cancelled or failed operation keeps it, and a
 * file that vanished for any other reason stays listed (the pane shows it as missing). */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_stack.h"

typedef struct {
    char *path;
    uint32_t hash;
    bool leaving;
} Item;

static Item g_items[DROP_STACK_MAX];
static uint32_t g_count;

static uint32_t hash_of(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

static uint32_t find(const char *path)                                 /* its index, or g_count */
{
    uint32_t h = hash_of(path), i = 0;
    while (i < g_count && (g_items[i].hash != h || str_cmp(g_items[i].path, path))) i++;
    return i;
}

static char *dup_path(const char *path)
{
    size_t n = str_len(path) + 1;
    char *p = mem_alloc(n);
    if (p) mem_copy(p, path, n);
    return p;
}

static void drop_at(uint32_t i)
{
    mem_free(g_items[i].path);
    for (g_count--; i < g_count; i++) g_items[i] = g_items[i + 1];
    g_items[g_count] = (Item){};
}

int drop_stack_add(const char *path)
{
    if (path[0] != '/' || !path[1]) return -EINVAL;
    if (find(path) < g_count) return 0;
    if (g_count >= DROP_STACK_MAX) return -ENOSPC;
    char *p = dup_path(path);
    if (!p) return -ENOMEM;
    g_items[g_count++] = (Item){p, hash_of(path), false};
    return 1;
}

bool drop_stack_remove(const char *path)
{
    uint32_t i = find(path);
    if (i == g_count) return false;
    drop_at(i);
    return true;
}

bool drop_stack_has(const char *path) { return find(path) < g_count; }
uint32_t drop_stack_count(void) { return g_count; }
const char *drop_stack_get(uint32_t i) { return i < g_count ? g_items[i].path : nullptr; }

void drop_stack_clear(void)
{
    while (g_count) drop_at(g_count - 1);
}

void drop_stack_rename(const char *from, const char *to)
{
    uint32_t i = find(from);
    if (i == g_count || to[0] != '/') return;
    if (find(to) < g_count) {                                          /* the new name is listed already */
        if (str_cmp(from, to)) drop_at(i);
        return;
    }
    char *p = dup_path(to);
    if (!p) return;                                                    /* the old name stays, shown as missing */
    mem_free(g_items[i].path);
    g_items[i] = (Item){p, hash_of(to), false};
}

void drop_stack_leaving(const char *path)
{
    uint32_t i = find(path);
    if (i < g_count) g_items[i].leaving = true;
}

void drop_stack_settle(void)
{
    for (uint32_t i = g_count; i--;) {
        FileStat st;
        if (!g_items[i].leaving) continue;
        int r = os_statat(AT_FDCWD, g_items[i].path, &st, 0);
        if (r == -ENOENT || r == -ENOTDIR) drop_at(i);
    }
}
