/* src/fs/sftp_proto.c - packets of SFTP version 3, draft-ietf-secsh-filexfer-02 (freestanding C23; include/duop_sftp.h). Bytes only: no
 * descriptors, no memory of its own. What comes from a server is not trusted (tests/test_c_sftp_proto.py reads it with sanitizers). */
#include "duop_sftp.h"

enum { ATTR_SIZE = 1, ATTR_IDS = 2, ATTR_MODE = 4, ATTR_TIMES = 8 };
#define ATTR_EXTENDED 0x80000000u

static const uint8_t *take(SftpIn *in, size_t n)
{
    if (in->bad || n > in->left) {
        in->bad = true;
        return nullptr;
    }
    const uint8_t *p = in->p;
    in->p += n;
    in->left -= n;
    return p;
}

uint8_t sftp_u8(SftpIn *in)
{
    const uint8_t *p = take(in, 1);
    return p ? *p : 0;
}

uint32_t sftp_u32(SftpIn *in)
{
    const uint8_t *p = take(in, 4);
    return p ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : 0;
}

uint64_t sftp_u64(SftpIn *in)
{
    uint64_t high = sftp_u32(in);
    return high << 32 | sftp_u32(in);
}

SftpStr sftp_str(SftpIn *in)
{
    size_t n = sftp_u32(in);
    const uint8_t *p = take(in, n);
    return (SftpStr){p, p ? n : 0};
}

SftpAttrs sftp_attrs(SftpIn *in)
{
    SftpAttrs a = {};
    uint32_t has = sftp_u32(in);
    if (has & ATTR_SIZE) a.size = sftp_u64(in);
    if (has & ATTR_IDS) {
        a.uid = sftp_u32(in);
        a.gid = sftp_u32(in);
        a.ids = true;
    }
    if (has & ATTR_MODE) a.mode = sftp_u32(in);
    if (has & ATTR_TIMES) {
        (void)sftp_u32(in);
        a.mtime = sftp_u32(in);
    }
    if (has & ATTR_EXTENDED)
        for (uint32_t n = sftp_u32(in); n && !in->bad; n--) {
            (void)sftp_str(in);
            (void)sftp_str(in);
        }
    return a;
}

int sftp_frame(const uint8_t *buf, size_t len, SftpIn *packet)
{
    SftpIn head = {buf, len, false};
    size_t n = sftp_u32(&head);
    if (head.bad) return 0;
    if (!n || n > SFTP_PACKET_MAX) return -1;
    if (n > head.left) return 0;
    *packet = (SftpIn){head.p, n, false};
    return (int)(n + 4);
}

static void put(SftpOut *out, const void *data, size_t n)
{
    if (out->bad || n > out->cap - out->len) {
        out->bad = true;
        return;
    }
    const uint8_t *from = data;
    for (size_t i = 0; i < n; i++) out->p[out->len + i] = from[i];
    out->len += n;
}

void sftp_put_u32(SftpOut *out, uint32_t v)
{
    const uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    put(out, b, 4);
}

void sftp_put_u64(SftpOut *out, uint64_t v)
{
    sftp_put_u32(out, (uint32_t)(v >> 32));
    sftp_put_u32(out, (uint32_t)v);
}

void sftp_put_str(SftpOut *out, const void *s, size_t n)
{
    sftp_put_u32(out, (uint32_t)n);
    put(out, s, n);
}

void sftp_begin(SftpOut *out, uint8_t type, uint32_t id)
{
    out->start = out->len;
    sftp_put_u32(out, 0);
    put(out, &type, 1);
    sftp_put_u32(out, id);
}

void sftp_end(SftpOut *out)
{
    if (out->bad) return;
    size_t end = out->len;
    out->len = out->start;
    sftp_put_u32(out, (uint32_t)(end - out->start - 4));
    out->len = end;
}
