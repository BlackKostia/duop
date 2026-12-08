"""Mutation check of archive editing (ED9 of tests/test_c_arc_edit.py): each mutant changes one line of arc_edit.c, arc_pack_out.c or arc_pack.c, and at
least one of the checks ED1-ED6 must fail with it (or the build must)."""

import subprocess
from pathlib import Path

import c_harness as H
import test_c_arc_edit as T

FILES = ["src/fs/arc_edit.c", "src/fs/arc_pack_out.c", "src/fs/arc_pack.c"]
# Not listed: the progress totals of an edit (no check sees them) and the truncated-member check, which every cut tar also trips as a damaged archive.
MUTANTS: list[tuple[str, str, str]] = [
    ("part boundary", "    return !c || c == '/';\n}", "    return true;\n}"),
    ("delete only deletes", "    if (ed->o->op != ARC_EDIT_DELETE) return false;\n", ""),
    ("rename boundary", "|| (n[ol] && n[ol] != '/')) return n;", ") return n;"),
    ("hard link follows", "e.link = str_copy(ed->link, new_name(ed, link), PATH_MAX) ? ed->link : link;", "e.link = link;"),
    ("hard link keeps data", "        if (deleted(ed, link)) {", "        if (false) {"),
    ("stored stays stored", "it->method == 0 && ed->src.type == ARC_ZIP};", "false};"),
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
CHECKS = (T.test_delete, T.test_rename, T.test_add, T.test_refusals, T.test_stale_and_stored)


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
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError, KeyError, IndexError, OSError):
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
