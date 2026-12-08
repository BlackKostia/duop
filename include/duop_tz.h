/* include/duop_tz.h - the local time zone without libc (src/core/tz_local.c): TZ, /etc/localtime, TZif files and POSIX rules. */
#pragma once
#include <stdint.h>

#define TZ_MAX_TRANS 2048          /* transitions kept from a TZif file (the most recent ones) */
#define TZ_FILE_MAX 131072         /* bytes read from a TZif file */

int32_t tz_offset_at(int64_t utc);  /* seconds east of UTC of the local time at the instant utc (0: UTC, or a zone that cannot be read) */
void tz_reset(void);                /* the next call reads TZ and the zone again (tests) */
