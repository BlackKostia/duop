/* src/fs/arc_edit.c - changing an existing archive: delete, rename, add (freestanding C23; include/duop_arcedit.h).
 *
 * The archive is indexed as for unpacking, checked (a writable format, not damaged, nothing that cannot be written back), and then written
 * again by arc_pack with an edit hook: copy() streams every current member - in the order of the archive, renamed or left out as asked - into
 * the new archive (the data decoded and verified by arc_extract_to on the way; a zip
 * member is then copied as it was packed, whatever its method, and the comment of the zip follows), then the files to add are walked as arc_pack walks them, and
 * arc_pack_out.c puts the result in place of the old file only while that is still the file that was read. A hard link whose target leaves the
 * archive becomes a file with the target's data; one whose target is renamed follows it. */
#include "duop_arcbox.h"
#include "duop_arcedit.h"
#include "duop_arcpack_int.h"
#include "duop_arcunpack_int.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_string.h"
#include "duop_sys.h"

enum { EROFS_ = 30, ELOOP_ = 40 };
#define RAW_CHUNK (1u << 20)
#define EDIT_UNPACK_MAX (4ull << 30)                                   /* a compressed tar is unpacked up to this size to be rewritten */

typedef struct Edit {
    const ArcEditOpts *o;
    ArcEditReport *r;
    ArcSource src;
    ArcIndex idx;
    ArcParseInfo info;
    uint8_t *cur;                      /* per member: 1 when it is the version of its name that counts (the last one) */
    const char *folder;                /* delete / rename: the archive folder of the entries */
    char *old, *neu, *name, *link;     /* rename: the old and new path; scratch for a member's new name and link target (PATH_MAX each) */
    ArcOwner owner;                    /* of the member in work */
} Edit;

/* the first n bytes of s are p (s may be shorter: then not) */
static bool starts(const char *s, const char *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (s[i] != p[i]) return false;
    return true;
}

/* does archive path n (a folder's ends in '/') fall under entry e of the folder: the entry itself, or below it */
static bool under(const char *n, const char *folder, const char *e)
{
    size_t fl = str_len(folder), el = str_len(e);
    if (!starts(n, folder, fl) || !starts(n + fl, e, el)) return false;
    char c = n[fl + el];
    return !c || c == '/';
}

static bool deleted(const Edit *ed, const char *n)
{
    if (ed->o->op != ARC_EDIT_DELETE) return false;
    const char *e = ed->folder + str_len(ed->folder) + 1;
    for (uint32_t k = 0; k < ed->o->count; k++, e += str_len(e) + 1)
        if (under(n, ed->folder, e)) return true;
    return false;
}

/* the name a member is written under (rename), in ed->name or n itself */
static const char *new_name(Edit *ed, const char *n)
{
    size_t ol = str_len(ed->old);
    if (ed->o->op != ARC_EDIT_RENAME || !starts(n, ed->old, ol) || (n[ol] && n[ol] != '/')) return n;
    size_t nl = str_copy(ed->name, ed->neu, PATH_MAX);
    (void)str_copy(ed->name + nl, n + ol, PATH_MAX - nl);
    return ed->name;
}

static intptr_t to_nowhere(void *ctx, const uint8_t *b, size_t n)
{
    (void)ctx;
    (void)b;
    (void)n;
    return 0;
}

/* the packed bytes of a zip member (its header is written) */
static int put_packed(Pack *p, const uint8_t *b, uint64_t n)
{
    int r = 0;
    while (n && !r) {
        size_t c = n < RAW_CHUNK ? (size_t)n : RAW_CHUNK;
        r = arc_pack_put_data(p, b, c);
        b += c;
        n -= c;
    }
    return r;
}

/* a file or symlink from zip to zip: decoded once to verify it (a symlink was, for its target), then its header and its packed bytes */
static int put_zip_member(Edit *ed, Pack *p, const ArcItem *it, PackEntry *e)
{
    const uint8_t *b;
    intptr_t r = arc_zip_packed(&ed->src, it, &b);
    if (!r && e->type == '0') {
        CodecSink sink = {to_nowhere, nullptr};
        ArcXfer x = {arc_xfer_progress, nullptr, nullptr, 0, 0, 0, &sink};
        intptr_t x_rc = arc_extract_to(&ed->src, it, -1, &x);
        r = x.sink_err ? x.sink_err : x_rc;
    }
    if (r) return (int)r;
    ZipRaw raw = {it->comp_size, it->size, it->crc32, it->method, load_le16(ed->src.data + it->off + 6)};
    e->raw = &raw;
    int w = arc_pack_put(p, e);
    e->raw = nullptr;
    return w ? w : put_packed(p, b, it->comp_size);
}

static intptr_t to_pack(void *ctx, const uint8_t *b, size_t n) { return arc_pack_put_data(ctx, b, n); }

/* one member into the new archive under `name` */
static int put_member(Edit *ed, Pack *p, const ArcItem *it, const char *name)
{
    const char *link = arc_item_link(&ed->idx, it);
    uint16_t f = it->flags;
    PackEntry e = {.name = name, .size = it->size, .mtime = it->mtime, .mode = it->mode & 07777, .type = '0'};
    if (ed->src.type != ARC_ZIP) {                                     /* a zip does not know whose its members are */
        if (!arc_box_owner(&ed->src, it, &ed->owner)) return -EIO;
        e.uid = ed->owner.uid;
        e.gid = ed->owner.gid;
        e.uname = ed->owner.uname;
        e.gname = ed->owner.gname;
    }
    const ArcItem *data = it;
    if (f & ARC_F_DIR) {
        e.type = '5';
        e.size = 0;
    } else if (f & ARC_F_SYMLINK) {
        e.type = '2';
        e.link = link;
        if (!link) {                                                   /* a zip keeps the target as the member's data */
            ArcXfer t = {nullptr, nullptr, (uint8_t *)ed->link, PATH_MAX - 1, 0, 0, nullptr};
            intptr_t lr = arc_extract_to(&ed->src, it, -1, &t);
            if (lr) return (int)lr;
            ed->link[t.len] = 0;
            e.link = ed->link;
        }
        e.size = str_len(e.link);
    } else if (f & ARC_F_HARDLINK) {
        const ArcItem *t = link ? arc_idx_find(&ed->idx, link) : nullptr;
        if (!t || (t->flags & (ARC_F_DIR | ARC_F_SYMLINK | ARC_F_HARDLINK))) return -EBADMSG;
        if (deleted(ed, link)) {                                       /* its target leaves: this name keeps the data */
            data = t;
            e.size = t->size;
        } else {
            e.type = '1';
            e.link = str_copy(ed->link, new_name(ed, link), PATH_MAX) ? ed->link : link;
            e.size = 0;
        }
    }
    fs_progress_begin(name);
    bool packed = ed->src.type == ARC_ZIP && e.type != '5';
    int r = packed ? put_zip_member(ed, p, it, &e) : arc_pack_put(p, &e);
    if (!r && !packed && e.type == '0') {
        CodecSink sink = {to_pack, p};
        ArcXfer x = {arc_xfer_progress, nullptr, nullptr, 0, 0, 0, &sink};
        intptr_t x_rc = arc_extract_to(&ed->src, data, -1, &x);
        r = (int)(x.sink_err ? x.sink_err : x_rc);
    }
    if (!r) r = arc_pack_put_end(p);
    fs_progress_item();
    return r;
}

/* the old archive into the new one: every current member, in archive order */
static int copy_members(void *ctx, Pack *p)
{
    Edit *ed = ctx;
    if (ed->info.comment_len) arc_pack_put_comment(p, ed->src.data + ed->info.comment_off, ed->info.comment_len);
    for (uint32_t i = 0; i < ed->idx.count; i++) {
        const ArcItem *it = &ed->idx.items[i];
        if (!ed->cur[i] || (it->flags & ARC_F_UNSAFE)) continue;
        if (fs_progress_cancelled()) return -ECANCELED;
        const char *n = arc_item_name(&ed->idx, it);
        if (deleted(ed, n)) continue;
        const char *nn = new_name(ed, n);
        int r = put_member(ed, p, it, nn);
        if (r) return r;
        ed->r->kept++;
        ed->r->renamed += nn != n;
    }
    return 0;
}

/* adding: a name the archive already holds (a file, or a folder: then only its entry is not written again) */
static bool archive_has(void *ctx, const char *path)
{
    Edit *ed = ctx;
    size_t n = str_copy(ed->name, path, PATH_MAX - 2);
    if (arc_idx_find(&ed->idx, ed->name)) return true;
    ed->name[n] = '/';
    ed->name[n + 1] = 0;
    return arc_idx_find(&ed->idx, ed->name) != nullptr;
}

/* a relative archive path without "." / ".." / empty parts (for the new name of a rename) */
static bool clean_path(const char *s)
{
    if (!*s || *s == '/') return false;
    for (const char *p = s; *p;) {
        const char *q = p;
        while (*q && *q != '/') q++;
        size_t l = (size_t)(q - p);
        if (!l || (l == 1 && p[0] == '.') || (l == 2 && p[0] == '.' && p[1] == '.')) return false;
        p = *q ? q + 1 : q;
    }
    return s[str_len(s) - 1] != '/';
}

/* the archive holds path as a file, as a folder entry, or as a folder only implied by the names below it */
static bool path_exists(Edit *ed, const char *path)
{
    size_t n = str_copy(ed->link, path, PATH_MAX - 2);
    if (arc_idx_find(&ed->idx, ed->link)) return true;
    ed->link[n] = '/';
    ed->link[n + 1] = 0;
    uint32_t pos = arc_idx_lower(&ed->idx, ed->link);
    return pos < ed->idx.unique && starts(arc_item_name(&ed->idx, &ed->idx.items[ed->idx.order[pos]]), ed->link, n + 1);
}

/* which members count, what the edit removes and renames, and whether the archive can be written back at all */
static int plan(Edit *ed)
{
    for (uint32_t i = 0; i < ed->idx.unique; i++) ed->cur[ed->idx.order[i]] = 1;
    if (ed->info.damaged) return -EBADMSG;
    bool hit = ed->o->op == ARC_EDIT_ADD;
    for (uint32_t i = 0; i < ed->idx.count; i++) {
        const ArcItem *it = &ed->idx.items[i];
        if (it->flags & ARC_F_UNSAFE) {
            ed->r->dropped++;
            continue;
        }
        if (!ed->cur[i]) continue;
        if (it->flags & ARC_F_TRUNCATED) return -EBADMSG;
        if (it->flags & (ARC_F_SPECIAL | ARC_F_ENCRYPTED)) return -EOPNOTSUPP;
        uint16_t m = it->method;
        if (ed->src.type == ARC_ZIP && m != 0 && m != 8 && m != 9 && m != 12 && m != 14 && m != 93 && m != 95) return -EOPNOTSUPP;
        const char *n = arc_item_name(&ed->idx, it);
        if (deleted(ed, n)) {
            ed->r->removed++;
            hit = true;
        } else if (new_name(ed, n) != n) {
            hit = true;
        }
    }
    if (hit && ed->o->op == ARC_EDIT_RENAME && path_exists(ed, ed->neu)) return -EEXIST;
    return hit ? 0 : -ENOENT;
}

static int writable(int type)
{
    return type == ARC_TAR ? ARC_PACK_TAR : type == ARC_TGZ ? ARC_PACK_TGZ : type == ARC_TZST ? ARC_PACK_TZST : type == ARC_ZIP ? ARC_PACK_ZIP : -1;
}

/* the rename's old and new paths; -EINVAL for a new name that is not a clean relative path or one inside the old */
static int rename_paths(Edit *ed)
{
    const char *e = ed->folder + str_len(ed->folder) + 1;
    if (!ed->o->to || !clean_path(ed->o->to) || !clean_path(e)) return -EINVAL;
    size_t fl = str_copy(ed->old, ed->folder, PATH_MAX);
    (void)str_copy(ed->old + fl, e, PATH_MAX - fl);
    fl = str_copy(ed->neu, ed->folder, PATH_MAX);
    (void)str_copy(ed->neu + fl, ed->o->to, PATH_MAX - fl);
    if (!str_cmp(ed->old, ed->neu) || under(ed->neu, "", ed->old)) return -EINVAL;
    return 0;
}

static intptr_t run(Edit *ed, const char *archive, const FileStat *st, int format)
{
    intptr_t rc = ed->o->op == ARC_EDIT_RENAME ? rename_paths(ed) : 0;
    if (!rc) rc = arc_source_open_max(&ed->src, archive, ed->src.type, EDIT_UNPACK_MAX);
    if (rc) return rc;
    arc_idx_init(&ed->idx);
    TryFrame f;
    volatile int pr = -EIO;
    if (os_try_begin(&f) == 0) {                                       /* the archive may be cut short under its mapping */
        pr = arc_parse_source(&ed->src, archive, &ed->idx, &ed->info);
        os_try_end(&f);
    }
    if (pr == 0) pr = arc_idx_finish(&ed->idx);
    ed->cur = pr ? nullptr : mem_alloc(ed->idx.count + 1);
    if (!pr && !ed->cur) pr = -ENOMEM;
    if (!pr) pr = plan(ed);
    if (pr) return pr;
    ArcPackEdit hook = {*st, copy_members, archive_has, ed, 0, 0};
    for (uint32_t i = 0; i < ed->idx.count; i++) {
        const ArcItem *it = &ed->idx.items[i];
        if (ed->cur[i] && !(it->flags & (ARC_F_UNSAFE | ARC_F_DIR))) {
            hook.total_files++;
            hook.total_bytes += it->size;
        }
    }
    bool add = ed->o->op == ARC_EDIT_ADD;
    ArcPackOpts po = {(uint32_t)format, ed->o->level, 0, 0, 0, nullptr, add ? ed->o->to : nullptr, &hook};
    if (os_try_begin(&f) == 0) {                                       /* reading the old archive may fault: nothing is replaced then */
        rc = arc_pack(archive, add ? ed->o->names : nullptr, add ? ed->o->count : 0, &po, &ed->r->pack);
        os_try_end(&f);
    } else {
        rc = -EIO;
    }
    return rc;
}

intptr_t arc_edit(const char *archive, const ArcEditOpts *o, ArcEditReport *r)
{
    mem_zero(r, sizeof *r);
    FileStat lst, st;
    if (os_statat(AT_FDCWD, archive, &lst, 0) < 0 || os_statat(AT_FDCWD, archive, &st, 1) < 0) return -ENOENT;   /* 0: the name itself, 1: what it names */
    if ((lst.mode & S_IFMT) == S_IFLNK) return -ELOOP_;               /* replacing it would replace the link, not the archive */
    if ((st.mode & S_IFMT) != S_IFREG) return -EINVAL;
    int type = arc_detect_file(archive), format = writable(type);
    if (format < 0) return type <= 0 ? -EINVAL : -EROFS_;
    if (o->op < ARC_EDIT_DELETE || o->op > ARC_EDIT_ADD || (o->op != ARC_EDIT_ADD && !o->count) || !o->names) return -EINVAL;
    Edit *ed = mem_alloc(sizeof *ed + 4 * PATH_MAX);
    if (!ed) return -ENOMEM;
    mem_zero(ed, sizeof *ed);
    ed->o = o;
    ed->r = r;
    ed->src.type = type;
    ed->folder = o->names;
    ed->old = (char *)(ed + 1);
    ed->neu = ed->old + PATH_MAX;
    ed->name = ed->neu + PATH_MAX;
    ed->link = ed->name + PATH_MAX;
    intptr_t rc = run(ed, archive, &st, format);
    mem_free(ed->cur);
    arc_idx_free(&ed->idx);
    arc_source_close(&ed->src);
    mem_free(ed);
    return rc;
}
