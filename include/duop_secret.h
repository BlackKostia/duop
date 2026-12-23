/* include/duop_secret.h - the one password Duop knows at a time (src/core/secret.c), freestanding C23.
 * It lives in a page of its own that is never swapped out or dumped, and once a password was there no other program can read this process. */
#pragma once
#include "duop_abi.h"

#define SECRET_MAX 1024
int secret_set(const void *pw, size_t n);            /* replaces the one before: 0, -EINVAL (empty, longer than SECRET_MAX) or -ENOMEM */
const uint8_t *secret_get(size_t *n);                /* NULL: none */
void secret_forget(void);                            /* wiped; nothing happens without one */
void secret_after_fork(void);                        /* in a worker that goes on using it: a lock on memory is not inherited */
uint64_t secret_work_max(void);                      /* the bytes a key may be stretched over: bounded where nobody could cancel, i.e. outside a worker */

/* whether somebody can be asked for a password: then an unpack without the right one ends before it writes anything (-ENOKEY, -EKEYREJECTED);
 * otherwise only the encrypted members are left out */
extern bool g_secret_ask;
