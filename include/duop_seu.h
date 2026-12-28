/* include/duop_seu.h - single-event-upset (SEU) guards for the file operations (src/fs/seu_guard.c). Freestanding C23.
 *
 * A bit flipped in a register or stack slot can corrupt an operation's path between the moment it is built and the
 * irreversible syscall that acts on it (rename, unlink). seu_fingerprint takes a cheap 64-bit digest of a path at a
 * trusted point; comparing a fresh digest just before the destructive call turns such a corruption into a loud error
 * (-EIO) instead of a move or delete acting on the wrong target. This is defence in depth: it detects a corrupted
 * path, not a flipped return address, saved register or the digest's own storage - those need hardware ECC / CFI. */
#pragma once
#include "duop_abi.h"

uint64_t seu_fingerprint(const char *s);     /* FNV-1a-64 of the NUL-terminated string; any one-bit change alters it */
