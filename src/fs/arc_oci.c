/* src/fs/arc_oci.c - the whiteouts of an image layer in a tar index (freestanding C23).
 *
 * A container image layer is a tar in which a file deleted by the layer is the empty member ".wh.<name>" and an emptied folder carries ".wh..wh..opq". The layer is shown the way
 * overlayfs mounts it: ".wh.<name>" becomes <name>, a whiteout (flags ARC_F_WHITEOUT | ARC_F_SPECIAL: listed as a character device, never extracted, never created by an unpack),
 * ".wh..wh..opq" keeps its name. Other ".wh..wh.*" names are bookkeeping of aufs and stay what they are. Works on the names of the index in place (a name only gets shorter), so it
 * can neither fail nor allocate. */
#include "duop_arcparse.h"
#include "duop_string.h"

#define WH ".wh."
#define WH_LEN 4u

void arc_oci_mark(ArcIndex *x)
{
    for (uint32_t i = 0; i < x->count; i++) {
        ArcItem *it = &x->items[i];
        if (it->flags & (ARC_F_UNSAFE | ARC_F_SYMLINK | ARC_F_HARDLINK)) continue;                    /* a folder's name ends in '/': it never matches */
        char *name = x->names + it->name_off, *base = name;
        for (char *p = name; *p; p++)
            if (*p == '/') base = p + 1;
        if (__builtin_memcmp(base, WH, WH_LEN) || !base[WH_LEN]) continue;
        if (!__builtin_memcmp(base + WH_LEN, ".wh.", 4)) {                       /* ".wh..wh.<x>": only the opaque marker is a whiteout */
            if (str_cmp(base + WH_LEN, ".wh..opq")) continue;
        } else {
            size_t rest = str_len(base + WH_LEN) + 1;
            __builtin_memmove(base, base + WH_LEN, rest);                         /* the name loses its prefix: the slot only shrinks */
        }
        it->flags |= ARC_F_WHITEOUT | ARC_F_SPECIAL;
        it->size = it->comp_size = 0;
    }
}
