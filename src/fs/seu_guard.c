/* src/fs/seu_guard.c - single-event-upset (SEU) guard primitive for the file operations (freestanding C23).
 *
 * seu_fingerprint digests an operation's path so the move / delete engines can confirm, immediately before the
 * irreversible syscall, that the path they are about to act on is the one they were handed - a bit flipped in the
 * path (or its pointer) between the two points changes the digest and is refused rather than silently misdirecting
 * the operation. See include/duop_seu.h for what this does and does not defend. */
#include "duop_seu.h"

#define FNV_OFFSET 0xcbf29ce484222325ULL
#define FNV_PRIME  0x00000100000001b3ULL

uint64_t seu_fingerprint(const char *s)
{
    uint64_t h = FNV_OFFSET;
    if (s)
        for (; *s; s++) {
            h ^= (uint8_t)*s;
            h *= FNV_PRIME;
        }
    h ^= h >> 32;                                                    /* fold so the empty string is not the bare offset basis */
    return h ? h : FNV_OFFSET;                                       /* never 0: a cleared digest cannot masquerade as a match */
}
