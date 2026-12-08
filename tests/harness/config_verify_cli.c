/* Host harness for the verify_copy key of duoprc: every stdin line goes through parse_config_line, then "verify=<g_cfg_verify_copy>" is printed.
 * Shims stand in for the allocator and the PAL. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct { uint64_t dev, ino; int64_t size, mtime; uint32_t mode, mtime_nsec; uint64_t nlink; uint32_t uid, gid; } FileStat;
void *mem_alloc(uint64_t n) { return calloc(1, n); }
void mem_free(void *p) { free(p); }
void mem_zero(void *p, uint64_t n) { memset(p, 0, n); }
intptr_t sys_read_retry(int fd, void *b, size_t n) { ssize_t r; while ((r = read(fd, b, n)) < 0 && errno == EINTR) {} return r; }
int os_fstat(int fd, FileStat *o) { struct stat s; if (fstat(fd, &s) < 0) return -1; memset(o, 0, sizeof *o); o->mode = s.st_mode; o->size = s.st_size; return 0; }
intptr_t os_openat(int d, const char *p, int f, unsigned m) { int r = openat(d, p, f, m); return r < 0 ? -errno : r; }
intptr_t os_close(int fd) { return close(fd); }

extern int32_t g_cfg_verify_copy;
extern void parse_config_line(char *);

int main(void)
{
    char line[512];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        parse_config_line(line);
        printf("verify=%d\n", g_cfg_verify_copy);
    }
    return 0;
}
