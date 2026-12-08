/* include/duop_arciso_int.h - the pieces of the ISO 9660 reader (src/fs/arc_iso.c, arc_iso_rr.c, arc_iso_name.c). Internal to it. */
#pragma once
#include "duop_arcparse.h"
#include "duop_fs.h"

#define ISO_NAME_MAX 1024u          /* a Rock Ridge name or a symlink target is cut here (the entry is skipped) */

typedef struct IsoRr {              /* what the Rock Ridge (SUSP) entries of one directory record say */
    char name[ISO_NAME_MAX], link[ISO_NAME_MAX];
    size_t name_len, link_len;
    uint32_t mode;
    int64_t mtime;
    uint64_t cl_lba;                /* CL: the real folder of a placeholder */
    bool has_name, has_link, has_mode, has_time, has_re, has_cl, too_long, link_cont;
} IsoRr;

/* the system-use area su[0, n) of a record (and the continuation areas it points to, inside data[0, len), blocks of bs bytes): into rr */
void iso_rr_scan(const uint8_t *data, uint64_t len, uint64_t bs, const uint8_t *su, size_t n, IsoRr *rr);
bool iso_rr_has_sp(const uint8_t *su, size_t n, unsigned *skip);       /* the SP entry of the root's "." record: Rock Ridge is in use, `skip` bytes precede the entries */
/* names: UTF-8 into out (NUL-terminated) with the ";1" version cut; the length, 0 when empty / too long / not representable */
size_t iso_name_plain(const uint8_t *id, size_t n, char *out, size_t cap);
size_t iso_name_ucs2(const uint8_t *id, size_t n, char *out, size_t cap);
int64_t iso_date7(const uint8_t *d);                                    /* the 7-byte record date as Unix time (0 when invalid) */
