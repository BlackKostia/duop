/* include/duop_arccpio_int.h - the header of one cpio member (src/fs/arc_cpio_hdr.c) as arc_cpio.c reads it. Internal to the cpio parser. */
#pragma once
#include "duop_arcparse.h"

typedef struct CpioHdr {
    uint64_t hdr;                   /* size of the header in bytes (110 newc / crc, 76 odc, 26 old binary) */
    uint32_t align;                 /* the name and the data end on a multiple of this (4 newc / crc, 1 odc, 2 old binary), counted from the start of the archive */
    uint32_t mode, nlink;
    int64_t mtime;
    uint64_t ino, dev, namesize, filesize;
} CpioHdr;

/* the header at h (avail bytes there): 0, -EINVAL when it is none, -EOPNOTSUPP for the "stripped" 07070X format of rpm (names are file numbers) */
int arc_cpio_header(const uint8_t *h, uint64_t avail, CpioHdr *c);
