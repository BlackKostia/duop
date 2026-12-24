/* duop_arcflow.h - src/fs/arc_flow.c: a single compressed file being unpacked by a process of its own */
#ifndef DUOP_ARCFLOW_H
#define DUOP_ARCFLOW_H
#include "duop_abi.h"

typedef struct ArcFlow {
    uint64_t len;                          /* bytes unpacked so far, all of them in fd */
    int src, fd, pipe, pid;                /* the packed file, the unpacked text (it has no name), what the process says (-1: it has ended) */
    int rc;                                /* once pipe is -1: 0 or -errno, the text is then what came before the damage */
} ArcFlow;

int arc_flow_start(ArcFlow *f, const char *path);     /* 1, 0: no single compressed file, or -errno */
bool arc_flow_poll(ArcFlow *f);                       /* true: len or rc is new */
void arc_flow_stop(ArcFlow *f);
#endif
