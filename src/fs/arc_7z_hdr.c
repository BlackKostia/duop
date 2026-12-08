/* src/fs/arc_7z_hdr.c - the header of a .7z archive (freestanding C23): pack streams, folders and their coders, substreams, files.
 * Everything is read through a bounds-checked cursor; counts are capped (SZ_MAX_*) and cross-checked (pack streams of the folders, the files
 * with data against the substreams, the substream sizes against their folder), so a forged header can neither read outside its bytes nor
 * make the reader allocate more than its own size allows. */
#include "duop_arc7z_int.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

enum { K_END, K_HEADER, K_ARCHIVE_PROPS, K_ADD_STREAMS, K_MAIN_STREAMS, K_FILES, K_PACK_INFO, K_UNPACK_INFO, K_SUBSTREAMS, K_SIZE, K_CRC, K_FOLDER,
       K_UNPACK_SIZE, K_NUM_UNPACK, K_EMPTY_STREAM, K_EMPTY_FILE, K_ANTI, K_NAME, K_CTIME, K_ATIME, K_MTIME, K_ATTRIB };

static uint8_t byte(SzCursor *c)
{
    if (c->pos >= c->n) {
        c->bad = true;
        return 0;
    }
    return c->p[c->pos++];
}

static uint64_t le(SzCursor *c, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) v |= (uint64_t)byte(c) << (8 * i);
    return v;
}

static void skip(SzCursor *c, uint64_t n)
{
    if (n > c->n - c->pos) c->bad = true;
    else c->pos += (size_t)n;
}

/* the variable-length number: the high bits of the first byte say how many bytes follow */
uint64_t sz_number(SzCursor *c)
{
    uint8_t first = byte(c);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        uint8_t mask = (uint8_t)(0x80u >> i);
        if (!(first & mask)) return v | ((uint64_t)(first & (mask - 1)) << (8 * i));
        v |= (uint64_t)byte(c) << (8 * i);
    }
    return v;
}

/* n bits, the first one in the high bit; with all_byte, a first byte != 0 means all set */
static void bits(SzCursor *c, uint8_t *out, uint32_t n, bool all_byte)
{
    if (all_byte && byte(c)) {
        for (uint32_t i = 0; i < n; i++) out[i] = 1;
        return;
    }
    uint8_t b = 0;
    for (uint32_t i = 0; i < n && !c->bad; i++) {
        if (!(i & 7)) b = byte(c);
        out[i] = (b >> (7 - (i & 7))) & 1;
    }
}

/* CRCs of n streams (some may be absent); crc / has may be NULL to skip them */
static int digests(SzCursor *c, uint32_t n, uint32_t *crc, uint8_t *has)
{
    uint8_t *def = mem_alloc(n + 1u);
    if (!def) return -ENOMEM;
    bits(c, def, n, true);
    for (uint32_t i = 0; i < n && !c->bad; i++) {
        uint32_t v = def[i] ? (uint32_t)le(c, 4) : 0;
        if (crc) crc[i] = v;
        if (has) has[i] = def[i];
    }
    mem_free(def);
    return c->bad ? -EINVAL : 0;
}

static int pack_info(SzCursor *c, Sz *s)
{
    s->pack_pos = sz_number(c);
    uint64_t n = sz_number(c);
    if (c->bad || n > SZ_MAX_PACK || n > c->n) return -EINVAL;
    s->n_pack = (uint32_t)n;
    s->pack_size = mem_alloc(((size_t)n + 1) * sizeof *s->pack_size);
    if (!s->pack_size) return -ENOMEM;
    mem_zero(s->pack_size, ((size_t)n + 1) * sizeof *s->pack_size);
    for (uint64_t id; (id = sz_number(c)) != K_END && !c->bad;) {
        if (id == K_SIZE) {
            for (uint32_t i = 0; i < s->n_pack; i++) s->pack_size[i] = sz_number(c);
        } else if (id == K_CRC) {
            int r = digests(c, s->n_pack, nullptr, nullptr);
            if (r) return r;
        } else {
            return -EINVAL;
        }
    }
    return c->bad ? -EINVAL : 0;
}

static int coder(SzCursor *c, SzCoder *k)
{
    uint8_t flags = byte(c);
    uint32_t id_len = flags & 0x0F;
    if ((flags & 0x80) || id_len > 8) return -EOPNOTSUPP;                     /* "alternative methods": never written */
    k->id = 0;
    for (uint32_t i = 0; i < id_len; i++) k->id = k->id << 8 | byte(c);
    k->n_in = k->n_out = 1;
    if (flags & 0x10) {
        uint64_t a = sz_number(c), b = sz_number(c);
        if (a > SZ_MAX_STREAMS || b > SZ_MAX_STREAMS || !b) return -EINVAL;
        k->n_in = (uint32_t)a;
        k->n_out = (uint32_t)b;
    }
    k->props = nullptr;
    k->props_len = 0;
    if (flags & 0x20) {
        uint64_t n = sz_number(c);
        if (n > c->n - c->pos) return -EINVAL;
        k->props = c->p + c->pos;
        k->props_len = (uint32_t)n;
        skip(c, n);
    }
    return c->bad ? -EINVAL : 0;
}

static int folder(SzCursor *c, SzFolder *f)
{
    uint64_t nc = sz_number(c);
    if (!nc || nc > SZ_MAX_CODERS) return c->bad || !nc ? -EINVAL : -EOPNOTSUPP;
    f->n_coders = (uint32_t)nc;
    f->n_in = f->n_out = 0;
    for (uint32_t i = 0; i < f->n_coders; i++) {
        int r = coder(c, &f->coders[i]);
        if (r) return r;
        f->n_in += f->coders[i].n_in;
        f->n_out += f->coders[i].n_out;
    }
    if (f->n_in > SZ_MAX_STREAMS || f->n_out > SZ_MAX_STREAMS || f->n_out < 1 || f->n_in < f->n_out - 1) return -EINVAL;
    f->n_binds = f->n_out - 1;
    uint8_t bound_in[SZ_MAX_STREAMS] = {0};
    for (uint32_t i = 0; i < f->n_binds; i++) {
        uint64_t in = sz_number(c), out = sz_number(c);
        if (in >= f->n_in || out >= f->n_out || bound_in[in]) return -EINVAL;
        bound_in[in] = 1;
        f->bind_in[i] = (uint32_t)in;
        f->bind_out[i] = (uint32_t)out;
    }
    f->n_packed = f->n_in - f->n_binds;
    if (!f->n_packed) return -EINVAL;
    if (f->n_packed == 1) {
        for (uint32_t i = 0; i < f->n_in; i++)
            if (!bound_in[i]) f->packed[0] = i;
    } else {
        for (uint32_t i = 0; i < f->n_packed; i++) {
            uint64_t in = sz_number(c);
            if (in >= f->n_in || bound_in[in]) return -EINVAL;
            f->packed[i] = (uint32_t)in;
        }
    }
    return c->bad ? -EINVAL : 0;
}

static int unpack_info(SzCursor *c, Sz *s)
{
    if (sz_number(c) != K_FOLDER) return -EINVAL;
    uint64_t n = sz_number(c);
    if (c->bad || n > SZ_MAX_FOLDERS || n > c->n) return -EINVAL;
    if (byte(c)) return -EOPNOTSUPP;                                          /* "external": the folders in another stream */
    s->n_folders = (uint32_t)n;
    s->folders = mem_alloc(((size_t)n + 1) * sizeof *s->folders);
    if (!s->folders) return -ENOMEM;
    mem_zero(s->folders, ((size_t)n + 1) * sizeof *s->folders);
    uint32_t pack = 0;
    for (uint32_t i = 0; i < s->n_folders; i++) {
        int r = folder(c, &s->folders[i]);
        if (r) return r;
        s->folders[i].first_pack = pack;
        s->folders[i].n_sub = 1;
        pack += s->folders[i].n_packed;
        if (pack > s->n_pack) return -EINVAL;
    }
    if (sz_number(c) != K_UNPACK_SIZE) return -EINVAL;
    for (uint32_t i = 0; i < s->n_folders; i++)
        for (uint32_t j = 0; j < s->folders[i].n_out; j++) s->folders[i].out_size[j] = sz_number(c);
    for (uint64_t id; (id = sz_number(c)) != K_END && !c->bad;) {
        if (id != K_CRC) return -EINVAL;
        uint32_t *crc = mem_alloc(((size_t)s->n_folders + 1) * 4);
        uint8_t *has = mem_alloc((size_t)s->n_folders + 1);
        int r = crc && has ? digests(c, s->n_folders, crc, has) : -ENOMEM;
        for (uint32_t i = 0; !r && i < s->n_folders; i++) {
            s->folders[i].crc = crc[i];
            s->folders[i].has_crc = has[i];
        }
        mem_free(crc);
        mem_free(has);
        if (r) return r;
    }
    return c->bad ? -EINVAL : 0;
}

uint64_t sz_folder_size(const SzFolder *f)
{
    for (uint32_t o = 0; o < f->n_out; o++) {
        bool bound = false;
        for (uint32_t b = 0; b < f->n_binds; b++) bound |= f->bind_out[b] == o;
        if (!bound) return f->out_size[o];
    }
    return 0;
}

static int sub_alloc(Sz *s, uint64_t total)
{
    if (total > SZ_MAX_FILES) return -EINVAL;
    s->n_sub = (uint32_t)total;
    s->sub_size = mem_alloc(((size_t)total + 1) * sizeof *s->sub_size);
    s->sub_crc = mem_alloc(((size_t)total + 1) * sizeof *s->sub_crc);
    s->sub_has_crc = mem_alloc((size_t)total + 1);
    if (!s->sub_size || !s->sub_crc || !s->sub_has_crc) return -ENOMEM;
    mem_zero(s->sub_has_crc, (size_t)total + 1);
    return 0;
}

/* the substream sizes: all but the last of each folder are stored, the last is what remains of the folder */
static int sub_sizes(SzCursor *c, Sz *s, bool stored)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < s->n_folders; i++) {
        SzFolder *f = &s->folders[i];
        if (!f->n_sub) continue;
        uint64_t left = sz_folder_size(f);
        for (uint32_t j = 0; j + 1 < f->n_sub; j++) {
            uint64_t v = stored ? sz_number(c) : 0;
            if (v > left) return -EINVAL;
            s->sub_size[k++] = v;
            left -= v;
        }
        s->sub_size[k++] = left;
    }
    return c->bad ? -EINVAL : 0;
}

/* the CRCs: a folder of one substream with its own CRC passes it on, the others come in one digest list */
static int sub_crcs(SzCursor *c, Sz *s, bool stored)
{
    uint32_t unknown = 0, k = 0;
    for (uint32_t i = 0; i < s->n_folders; i++)
        unknown += s->folders[i].n_sub == 1 && s->folders[i].has_crc ? 0 : s->folders[i].n_sub;
    uint32_t *crc = mem_alloc(((size_t)unknown + 1) * 4);
    uint8_t *has = mem_alloc((size_t)unknown + 1);
    int r = crc && has ? 0 : -ENOMEM;
    if (!r && stored) r = digests(c, unknown, crc, has);
    else if (!r) mem_zero(has, (size_t)unknown + 1);
    for (uint32_t i = 0, u = 0; !r && i < s->n_folders; i++) {
        const SzFolder *f = &s->folders[i];
        for (uint32_t j = 0; j < f->n_sub; j++, k++) {
            bool own = f->n_sub == 1 && f->has_crc;
            s->sub_crc[k] = own ? f->crc : crc[u];
            s->sub_has_crc[k] = own ? 1 : has[u];
            u += !own;
        }
    }
    mem_free(crc);
    mem_free(has);
    return r;
}

static int substreams(SzCursor *c, Sz *s, bool present)
{
    uint64_t id = present ? sz_number(c) : K_END, total = 0;
    if (id == K_NUM_UNPACK) {
        for (uint32_t i = 0; i < s->n_folders; i++) {
            uint64_t n = sz_number(c);
            if (n > SZ_MAX_FILES) return -EINVAL;
            s->folders[i].n_sub = (uint32_t)n;
        }
        id = sz_number(c);
    }
    for (uint32_t i = 0; i < s->n_folders; i++) total += s->folders[i].n_sub;
    int r = sub_alloc(s, total);
    if (!r) r = sub_sizes(c, s, id == K_SIZE);
    if (!r && id == K_SIZE) id = sz_number(c);
    if (!r) r = sub_crcs(c, s, id == K_CRC);
    if (!r && id == K_CRC) id = sz_number(c);
    return r ? r : c->bad || id != K_END ? -EINVAL : 0;
}

int sz_streams_info(SzCursor *c, Sz *s)
{
    uint64_t id = sz_number(c);
    int r = 0;
    if (id == K_PACK_INFO) {
        r = pack_info(c, s);
        id = sz_number(c);
    }
    if (!r && id == K_UNPACK_INFO) {
        r = unpack_info(c, s);
        id = sz_number(c);
    }
    if (!r) r = substreams(c, s, id == K_SUBSTREAMS);
    if (!r && id == K_SUBSTREAMS) id = sz_number(c);
    return r ? r : c->bad || id != K_END ? -EINVAL : 0;
}

/* the UTF-16LE names, one NUL-terminated per file, as UTF-8 (a lone surrogate becomes U+FFFD) */
static int names(SzCursor *c, Sz *s)
{
    if (byte(c)) return -EOPNOTSUPP;                                          /* external */
    size_t cap = (c->n - c->pos) / 2 * 3 + s->n_files + 1, o = 0;
    s->names = mem_alloc(cap);
    if (!s->names) return -ENOMEM;
    for (uint32_t i = 0; i < s->n_files; i++) {
        s->files[i].name = (uint32_t)o;
        for (;;) {
            uint32_t u = (uint32_t)le(c, 2);
            if (c->bad) return -EINVAL;
            if (!u) break;
            if (u >= 0xD800 && u < 0xDC00 && c->n - c->pos >= 2 && (c->p[c->pos + 1] & 0xFC) == 0xDC) {
                uint32_t lo = (uint32_t)le(c, 2);
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            } else if (u >= 0xD800 && u < 0xE000) {
                u = 0xFFFD;
            }
            if (o + 5 >= cap) return -EINVAL;
            if (u < 0x80) s->names[o++] = (char)u;
            else if (u < 0x800) { s->names[o++] = (char)(0xC0 | u >> 6); s->names[o++] = (char)(0x80 | (u & 0x3F)); }
            else if (u < 0x10000) { s->names[o++] = (char)(0xE0 | u >> 12); s->names[o++] = (char)(0x80 | (u >> 6 & 0x3F)); s->names[o++] = (char)(0x80 | (u & 0x3F)); }
            else { s->names[o++] = (char)(0xF0 | u >> 18); s->names[o++] = (char)(0x80 | (u >> 12 & 0x3F)); s->names[o++] = (char)(0x80 | (u >> 6 & 0x3F)); s->names[o++] = (char)(0x80 | (u & 0x3F)); }
        }
        s->names[o++] = 0;
    }
    s->names_len = o;
    return 0;
}

/* times or attributes: a defined vector, "external" 0, then a value of `bytes` for every defined file */
static int values(SzCursor *c, Sz *s, int bytes, uint8_t *def)
{
    bits(c, def, s->n_files, true);
    if (byte(c)) return -EOPNOTSUPP;
    for (uint32_t i = 0; i < s->n_files && !c->bad; i++) {
        if (!def[i]) continue;
        uint64_t v = le(c, bytes);
        if (bytes == 8) {
            s->files[i].mtime_ft = v;
            s->files[i].has_mtime = true;
        } else {
            s->files[i].attrib = (uint32_t)v;
            s->files[i].has_attrib = true;
        }
    }
    return c->bad ? -EINVAL : 0;
}

/* empty-stream files (folders and empty files), then which of them are empty files and which "anti" items (deletions of an update) */
static int empties(SzCursor *c, Sz *s, uint64_t type, uint8_t *v, uint32_t *n_empty)
{
    uint32_t n = type == K_EMPTY_STREAM ? s->n_files : *n_empty;
    bits(c, v, n, false);
    for (uint32_t i = 0, e = 0; i < s->n_files && !c->bad; i++) {
        if (type == K_EMPTY_STREAM) {
            s->files[i].dir = v[i];                                           /* for now: an empty stream; emptiness of a file below */
            *n_empty += v[i];
        } else if (s->files[i].dir) {
            if (type == K_EMPTY_FILE && v[e]) s->files[i].empty = true;
            if (type == K_ANTI && v[e]) s->files[i].anti = true;
            e++;
        }
    }
    return c->bad ? -EINVAL : 0;
}

static int files_props(SzCursor *c, Sz *s, uint8_t *v)
{
    uint32_t n_empty = 0;
    for (uint64_t type; (type = sz_number(c)) != K_END;) {
        uint64_t size = sz_number(c);
        if (c->bad || size > c->n - c->pos) return -EINVAL;
        SzCursor sub = {c->p + c->pos, (size_t)size, 0, false};
        int r = 0;
        if (type == K_EMPTY_STREAM || type == K_EMPTY_FILE || type == K_ANTI) r = empties(&sub, s, type, v, &n_empty);
        else if (type == K_NAME) r = names(&sub, s);
        else if (type == K_MTIME) r = values(&sub, s, 8, v);
        else if (type == K_ATTRIB) r = values(&sub, s, 4, v);
        if (r) return r;
        skip(c, size);                                                        /* ctime, atime, start positions, padding: not needed */
    }
    return c->bad ? -EINVAL : 0;
}

/* files with data take the substreams in order; an empty stream that is not an empty file is a folder */
static int files_info(SzCursor *c, Sz *s)
{
    uint64_t n = sz_number(c);
    if (c->bad || n > SZ_MAX_FILES || n > c->n) return -EINVAL;
    s->n_files = (uint32_t)n;
    s->files = mem_alloc(((size_t)n + 1) * sizeof *s->files);
    uint8_t *v = mem_alloc((size_t)n + 1);
    int r = s->files && v ? 0 : -ENOMEM;
    if (!r) {
        mem_zero(s->files, ((size_t)n + 1) * sizeof *s->files);
        r = files_props(c, s, v);
    }
    mem_free(v);
    if (r) return r;
    if (!s->names) return -EINVAL;
    uint32_t k = 0;
    for (uint32_t i = 0; i < s->n_files; i++) {
        SzFile *f = &s->files[i];
        if (f->dir) {                                                         /* an empty stream */
            f->dir = !f->empty && !f->anti;
            continue;
        }
        if (k >= s->n_sub) return -EINVAL;
        f->size = s->sub_size[k];
        f->crc = s->sub_crc[k];
        f->has_crc = s->sub_has_crc[k];
        f->stream = true;
        k++;
    }
    return k == s->n_sub ? 0 : -EINVAL;
}

int sz_header(SzCursor *c, Sz *s)
{
    uint64_t id = sz_number(c);
    if (id == K_ARCHIVE_PROPS) {
        for (uint64_t t; (t = sz_number(c)) != K_END && !c->bad;) skip(c, sz_number(c));
        id = sz_number(c);
    }
    if (id == K_ADD_STREAMS) {
        Sz extra = {0};
        int r = sz_streams_info(c, &extra);
        sz_free(&extra);
        if (r) return r;
        id = sz_number(c);
    }
    if (id == K_MAIN_STREAMS) {
        int r = sz_streams_info(c, s);
        if (r) return r;
        id = sz_number(c);
    } else {
        int r = sub_alloc(s, 0);
        if (r) return r;
    }
    if (id == K_FILES) {
        int r = files_info(c, s);
        if (r) return r;
        id = sz_number(c);
    } else if (s->n_sub) {
        return -EINVAL;                                                       /* data without files */
    }
    return c->bad || id != K_END ? -EINVAL : 0;
}

void sz_free(Sz *s)
{
    mem_free(s->pack_size);
    mem_free(s->folders);
    mem_free(s->sub_size);
    mem_free(s->sub_crc);
    mem_free(s->sub_has_crc);
    mem_free(s->files);
    mem_free(s->names);
    mem_free(s->hdr);
    mem_zero(s, sizeof *s);
}
