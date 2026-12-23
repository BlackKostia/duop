"""Mutation check of archive editing (ED9 of tests/test_c_arc_edit.py): each mutant changes one line of arc_edit.c, arc_pack_out.c, arc_pack.c or zip_write.c, and at
least one of the checks ED1-ED6, ED10, ED11 must fail with it (or the build must)."""

import lzma
import subprocess
import zipfile
import zlib
from pathlib import Path

import c_harness as H
import test_c_arc_edit as T

FILES = ["src/fs/arc_edit.c", "src/fs/arc_pack_out.c", "src/fs/arc_pack.c", "src/fs/zip_write.c"]
# Not listed: the progress totals of an edit (no check sees them) and the truncated-member check, which every cut tar also trips as a damaged archive.
MUTANTS: list[tuple[str, str, str]] = [
    ("part boundary", "    return !c || c == '/';\n}", "    return true;\n}"),
    ("delete only deletes", "    if (ed->o->op != ARC_EDIT_DELETE) return false;\n", ""),
    ("rename boundary", "|| (n[ol] && n[ol] != '/')) return n;", ") return n;"),
    ("hard link follows", "e.link = str_copy(ed->link, new_name(ed, link), PATH_MAX) ? ed->link : link;", "e.link = link;"),
    ("hard link keeps data", "        if (deleted(ed, link)) {", "        if (false) {"),
    ("zip as packed", "bool packed = ed->src.type == ARC_ZIP && e.type != '5';", "bool packed = false;"),
    ("zip member verified", "        r = x.sink_err ? x.sink_err : x_rc;\n    }\n    if (r) return (int)r;", "        (void)x_rc;\n    }\n    if (r) return (int)r;"),
    ("zip comment kept", "    if (ed->info.comment_len) arc_pack_put_comment(", "    if (false) arc_pack_put_comment("),
    ("zip comment length", "    put16(t + k + 20, z->comment_len);", "    put16(t + k + 20, 0);"),
    ("raw flags", "c->flags = r->flags & 6;", "c->flags = 0;"),
    ("raw method", "    c->method = r->method;\n", ""),
    ("raw size", "    c->usize = r->usize;\n", ""),
    ("raw not packed again", "    if (c->raw) {\n        c->csize += n;", "    if (false) {\n        c->csize += n;"),
    ("zip symlink target", "        if (!link) {                                                   /* a zip keeps", "        if (false) {                                                   /* a zip keeps"),
    ("current version only", "        if (!ed->cur[i] || (it->flags & ARC_F_UNSAFE)) continue;\n        if (fs_progress", "        if (it->flags & ARC_F_UNSAFE) continue;\n        if (fs_progress"),
    ("damaged refused", "    if (ed->info.damaged) return -EBADMSG;\n", ""),
    ("special refused", "(ARC_F_SPECIAL | ARC_F_ENCRYPTED)) return -EOPNOTSUPP;", "(ARC_F_ENCRYPTED)) return -EOPNOTSUPP;"),
    ("zip methods", "m != 0 && m != 8 && m != 9 &&", "m != 0 && m != 8 && m != 9 && m != 98 &&"),
    ("rename conflict", "    if (hit && ed->o->op == ARC_EDIT_RENAME && path_exists(ed, ed->neu)) return -EEXIST;\n", ""),
    ("implied folder", "    return pos < ed->idx.unique && starts(", "    return false && starts("),
    ("inside itself", "|| under(ed->neu, \"\", ed->old)) return -EINVAL;", ") return -EINVAL;"),
    ("dot dot", "(l == 2 && p[0] == '.' && p[1] == '.')", "false"),
    ("symlink refused", "    if ((lst.mode & S_IFMT) == S_IFLNK) return -ELOOP_;", ""),
    ("zip writable", "type == ARC_ZIP ? ARC_PACK_ZIP : -1;", "-1;"),
    ("stale refused", "        return -ESTALE_;", "        (void)0;"),
    ("keeps permissions", "o->replace && os_fchmodat(AT_FDCWD, o->part, o->replace->mode & 07777) < 0", "o->replace && false"),
    ("existing kept", "    if (have && type != S_IFDIR) {", "    if (false) {"),
    ("folder not twice", "        r = have ? 0 : put_dir(p, &st);", "        r = put_dir(p, &st);"),
    ("prefix", "p->o->prefix ? p->o->prefix : \"\"", "\"\""),
    ("copy first", "    if (p->o->edit) rc = p->o->edit->copy(p->o->edit->ctx, p);", ""),
]
CHECKS = (T.test_delete, T.test_rename, T.test_add, T.test_refusals, T.test_stale_and_stored, T.test_zip_as_packed)


def test_mutants(work: Path) -> None:
    texts = {f: (H.ROOT / f).read_text() for f in FILES}
    for name, old, _ in MUTANTS:
        assert sum(t.count(old) for t in texts.values()) == 1, f"mutation anchor vanished or not unique: {name}"
    survivors: list[str] = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"em{i}"
            md.mkdir()
            for f, t in texts.items():
                (md / Path(f).name).write_text(t.replace(old, new, 1) if old in t else t)
            srcs = [str(md / Path(s).name) if s in FILES else s for s in T.SRCS]
            try:
                exe = T.build(md / "b", srcs=srcs)
                for k, check in enumerate(CHECKS):
                    (md / f"c{k}").mkdir()
                    check(exe, md / f"c{k}")
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError, KeyError, IndexError, OSError, EOFError, ValueError, zlib.error, lzma.LZMAError, zipfile.BadZipFile):
                return
            survivors.append(name)
        return go

    T.QUIET = True
    try:
        H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    finally:
        T.QUIET = False
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] ED9. {len(MUTANTS)}/{len(MUTANTS)} mutants of archive editing break a check")
