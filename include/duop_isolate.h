/* include/duop_isolate.h - decoders of other people's files in a process without rights (src/fs/isolate.c, isolate_view.c).
 *
 * The child can read one file (or none), use memory and write its answer into a pipe: it opens, creates, changes and deletes nothing else,
 * starts no program, has no network, no terminal and no shared memory. What it answers is checked like any other untrusted input. */
#pragma once
#include "duop_img.h"
#include "duop_preview.h"

typedef struct Isolated { int pid, fd; } Isolated;
/* what stays open in the child, -1: nothing. path: the one file it may open, or NULL */
typedef struct IsolateKeep { const char *path; int out[3], in[2]; } IsolateKeep;
#define ISOLATE_NOTHING (IsolateKeep){nullptr, {-1, -1, -1}, {-1, -1}}
extern bool g_isolated;                                                  /* this process has given up its rights: it decodes in place, it could not fork */
typedef void (*IsolatedFn)(void *ctx, int out);                          /* runs in the child and writes its answer to out */

DUOP_NODISCARD int  isolated_start(Isolated *p, const char *path, IsolatedFn fn, void *ctx);   /* path: the one file fn may open, or NULL. 0 or -errno */
DUOP_NODISCARD bool isolated_read(const Isolated *p, void *buf, size_t n);   /* exactly n bytes of the answer; false: it ended or fell silent */
DUOP_NODISCARD int isolated_start_keep(Isolated *p, const IsolateKeep *keep, IsolatedFn fn, void *ctx);   /* out[0] is the answer pipe, whatever it says */
void isolated_end(Isolated *p);                                          /* in every case after a start that succeeded */
void isolated_end_wait(Isolated *p);                                     /* the same, and the child is gone when it returns: nothing it shares changes any more */
void isolate_self(const IsolateKeep *keep);                              /* in a forked child: for good */

/* the same results as the functions they are named after */
int img_decode_isolated(const uint8_t *d, size_t n, int fmt, Image *out);
int arc_preview_isolated(const char *path, char *out, int max_len);
int arc_summary_isolated(const char *path, ArcSummary *s);
int arc_detect_isolated(const char *path);                               /* arc_detect_file; 0 also when the child could not answer */
