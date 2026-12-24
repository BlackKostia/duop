"""Helpers and fixture trees of tests/test_fs_reliability.py: key codes, PTY waits, copy / move / delete through the dialogs, a writable-again sweep, and the
trees the happy-path and adversarial sessions run on (returned as namespaces of their paths and hashes)."""

import hashlib
import os
import shutil
import stat
import sys
import tempfile
import time
from types import SimpleNamespace

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_pty import PtySession  # noqa: E402


REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BINARY = os.path.join(REPO_ROOT, "duop")

KEY_DOWN = b"\x1b[B"
KEY_TAB = b"\t"
KEY_ESC = b"\x1b"
KEY_F2 = b"\x1bOQ"
KEY_F5 = b"\x1b[15~"
KEY_F6 = b"\x1b[17~"
KEY_F7 = b"\x1b[18~"
KEY_F8 = b"\x1b[19~"
KEY_CTRL_N = b"\x0e"
KEY_CTRL_R = b"\x12"
KEY_CTRL_U = b"\x15"
KEY_ALT_L = b"\x1bl"


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def wait_for_text(sess: PtySession, needle: str, timeout: float = 3.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        sess.drain(wait=0.04)
        if needle in sess.vt.full_text():
            return
    raise AssertionError(f"Timed out waiting for {needle!r}; screen:\n{sess.vt.full_text()}")


def wait_for_any(sess: PtySession, needles: list[str], timeout: float = 3.0) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        sess.drain(wait=0.04)
        screen = sess.vt.full_text()
        for needle in needles:
            if needle in screen:
                return needle
    raise AssertionError(f"Timed out waiting for any of {needles!r}; screen:\n{sess.vt.full_text()}")


def wait_for_file(path: str, exists: bool = True, timeout: float = 3.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if os.path.lexists(path) == exists:
            return
        time.sleep(0.03)
    raise AssertionError(f"Timed out expecting lexists({path}) == {exists}")


def focus_by_filter(sess: PtySession, name_substr: str, mark: bool = False) -> None:
    sess.send(b"/", wait=0.05)
    sess.send(name_substr.encode("utf-8") + b"\r", wait=0.06)
    sess.send(KEY_DOWN, wait=0.05)
    if mark:
        sess.send(b" ", wait=0.05)


def clear_filter(sess: PtySession) -> None:
    sess.send(KEY_ESC, wait=0.06)


NO_SUDO = {"PATH": "/nonexistent"}        # without a sudo a refusal stays a line of status: no question whether to go on as root (test_root_job.py)


def reset_status(sess: PtySession) -> None:
    sess.send(KEY_CTRL_R, wait=0.05)
    wait_for_any(sess, ["Refreshed", "Оновлено"])


def copy_focused(sess: PtySession, custom_dst: str | None = None, confirm: bool = True, expect_text: str | None = None) -> None:
    sess.send(KEY_F5, wait=0.06)
    wait_for_any(sess, ["Copy", "Копіювати"])
    if not confirm:
        sess.send(KEY_ESC, wait=0.06)
        return
    if custom_dst is not None:
        sess.send(KEY_CTRL_U + custom_dst.encode("utf-8"), wait=0.05)
    sess.send(b"\r", wait=0.08)
    if expect_text:
        wait_for_text(sess, expect_text)


def move_focused(sess: PtySession, custom_dst: str | None = None, confirm: bool = True, expect_text: str | None = None) -> None:
    sess.send(KEY_F6, wait=0.06)
    wait_for_any(sess, ["Move", "Перемістити"])
    if not confirm:
        sess.send(KEY_ESC, wait=0.06)
        return
    if custom_dst is not None:
        sess.send(KEY_CTRL_U + custom_dst.encode("utf-8"), wait=0.05)
    sess.send(b"\r", wait=0.08)
    if expect_text:
        wait_for_text(sess, expect_text)


def delete_focused(sess: PtySession, confirm: bool = True, expect_text: str | None = None) -> None:
    sess.send(KEY_F8, wait=0.06)
    wait_for_any(sess, ["Confirm Delete", "Підтвердження видалення"])
    if not confirm:
        sess.send(KEY_ESC, wait=0.06)
        return
    sess.send(b"\r", wait=0.08)
    if expect_text:
        wait_for_text(sess, expect_text)


def find_exdev_base(base_dev: int) -> str | None:
    uid = os.getuid()
    for cand in ("/dev/shm", f"/run/user/{uid}", "/var/tmp", "/tmp"):
        if os.path.isdir(cand) and os.access(cand, os.W_OK | os.X_OK):
            try:
                if os.stat(cand).st_dev != base_dev:
                    return cand
            except OSError:
                continue
    return None


def make_writable_recursive(path: str) -> None:
    if not os.path.lexists(path):
        return
    for root, dirs, files in os.walk(path, topdown=True, followlinks=False):
        try:
            os.chmod(root, 0o755)
        except OSError:
            pass
        for d in dirs:
            p = os.path.join(root, d)
            if not os.path.islink(p):
                try:
                    os.chmod(p, 0o755)
                except OSError:
                    pass
        for f in files:
            p = os.path.join(root, f)
            if not os.path.islink(p):
                try:
                    os.chmod(p, 0o644)
                except OSError:
                    pass
    if not os.path.islink(path):
        try:
            os.chmod(path, 0o755 if os.path.isdir(path) else 0o644)
        except OSError:
            pass


def make_happy_tree(tmp: str) -> SimpleNamespace:
    """A 160 KiB binary, an empty and a 0444 file, a 340-entry folder, a 10-level tree with dotfiles, odd names, valid / dangling / escaping symlinks, a batch."""
    left = os.path.join(tmp, "left")
    right = os.path.join(tmp, "right")
    outside = os.path.join(tmp, "outside_protected")
    os.makedirs(left)
    os.makedirs(right)
    os.makedirs(outside)

    # 1. Large multi-chunk binary (160 KiB + odd tail bytes, executable 0755)
    big_src = os.path.join(left, "01_large_bin.dat")
    big_data = bytes((i * 131 + (i >> 8)) & 0xFF for i in range(160 * 1024 + 137))
    with open(big_src, "wb") as f:
        f.write(big_data)
    os.chmod(big_src, 0o755)
    big_hash = sha256_file(big_src)

    # 2. Zero-byte empty file
    empty_src = os.path.join(left, "02_empty.bin")
    with open(empty_src, "wb"):
        pass

    # 3. Read-only (0444) source file
    ro_src = os.path.join(left, "03_readonly.txt")
    ro_payload = b"immutable read-only payload\n" * 40
    with open(ro_src, "wb") as f:
        f.write(ro_payload)
    os.chmod(ro_src, 0o444)
    ro_hash = sha256_file(ro_src)

    # 4. Wide directory (>320 entries, long names -> forces multiple 8 KiB getdents64 batches)
    wide_dir = os.path.join(left, "04_wide_dir")
    os.makedirs(wide_dir)
    for i in range(340):
        fname = f"entry_{i:04d}_verylong_reliability_padding_segment.dat"
        with open(os.path.join(wide_dir, fname), "w", encoding="utf-8") as f:
            f.write(f"payload-{i}\n")

    # 5. Deep 10-level directory + dotfiles + empty dirs
    cur = os.path.join(left, "05_deep_tree")
    os.makedirs(cur)
    with open(os.path.join(cur, ".hidden_top"), "w", encoding="utf-8") as f:
        f.write("top-secret")
    for lvl in range(10):
        cur = os.path.join(cur, f"lvl_{lvl}")
        os.makedirs(cur)
        with open(os.path.join(cur, f".dot_{lvl}"), "w", encoding="utf-8") as f:
            f.write(f"secret-{lvl}")
    os.makedirs(os.path.join(cur, "empty_leaf_dir"))
    deep_leaf_file = os.path.join(cur, "leaf.txt")
    with open(deep_leaf_file, "w", encoding="utf-8") as f:
        f.write("deep-leaf-ok")

    # 6. Special filenames (spaces, quotes, leading dash, Cyrillic UTF-8)
    weird_name = "-weird 'single' \"double\" привіт файл.txt"
    weird_src = os.path.join(left, weird_name)
    weird_bytes = "Надійність файлових операцій №1!\n".encode("utf-8")
    with open(weird_src, "wb") as f:
        f.write(weird_bytes)
    weird_hash = sha256_file(weird_src)

    # 7. Symlinks: valid file symlink, dangling symlink, dir w/ symlink pointing OUTSIDE
    ln_file = os.path.join(left, "07_sym_valid")
    os.symlink("03_readonly.txt", ln_file)
    ln_dangling = os.path.join(left, "07_sym_dangling")
    os.symlink("/nonexistent/duop/dangling_target_999", ln_dangling)

    outside_guard = os.path.join(outside, "must_survive.txt")
    with open(outside_guard, "w", encoding="utf-8") as f:
        f.write("DO_NOT_DELETE_ME")
    sym_dir_holder = os.path.join(left, "08_sym_holder")
    os.makedirs(sym_dir_holder)
    with open(os.path.join(sym_dir_holder, "inside.txt"), "w", encoding="utf-8") as f:
        f.write("bye")
    os.symlink(outside, os.path.join(sym_dir_holder, "link_to_outside"))

    # 8. Batch transfer items (marked with Space)
    batch_a = os.path.join(left, "09_batch_a.txt")
    batch_b = os.path.join(left, "09_batch_b.txt")
    with open(batch_a, "wb") as f:
        f.write(b"batch-alpha")
    with open(batch_b, "wb") as f:
        f.write(b"batch-beta")
    return SimpleNamespace(left=left, right=right, big_hash=big_hash, ro_src=ro_src, ro_hash=ro_hash, wide_dir=wide_dir, weird_name=weird_name, weird_hash=weird_hash, sym_dir_holder=sym_dir_holder, outside_guard=outside_guard, batch_a=batch_a, batch_b=batch_b)


def make_adversarial_tree(tmp: str) -> SimpleNamespace:
    """A precious file, a folder to copy into itself, 0555 folders, a regular file as a target, an existing folder, a file to vanish, a rename source."""
    left = os.path.join(tmp, "left")
    right = os.path.join(tmp, "right")
    os.makedirs(left)
    os.makedirs(right)

    # Fixture files
    precious = os.path.join(left, "01_precious.txt")
    precious_bytes = b"IMPORTANT_UNCORRUPTED_USER_DATA_" * 200
    with open(precious, "wb") as f:
        f.write(precious_bytes)
    precious_hash = sha256_file(precious)

    # Loop self-copy directory fixture
    loop_dir = os.path.join(left, "02_loop_dir")
    os.makedirs(os.path.join(loop_dir, "inner_child"))
    with open(os.path.join(loop_dir, "anchor.txt"), "wb") as f:
        f.write(b"anchor-keep")

    # Read-only locked dest directory
    locked_dst = os.path.join(tmp, "locked_dst")
    os.makedirs(locked_dst)
    os.chmod(locked_dst, 0o555)

    # Locked parent subdir inside left containing undeletable file
    locked_sub = os.path.join(left, "03_locked_sub")
    os.makedirs(locked_sub)
    locked_inner = os.path.join(locked_sub, "protected.txt")
    with open(locked_inner, "wb") as f:
        f.write(b"locked-secret")
    os.chmod(locked_sub, 0o555)

    # Partial batch delete fixture: deleteme runs BEFORE 03_locked_sub (alphabetical)
    # Wait: files sort before dirs or dirs sort before files! "01_precious.txt" vs dirs:
    # Prepare two dirs so they stay in same section: "02a_deleteme_dir" and "03_locked_sub"
    del_dir = os.path.join(left, "02a_deleteme_dir")
    os.makedirs(del_dir)
    with open(os.path.join(del_dir, "temp.txt"), "w", encoding="utf-8") as f:
        f.write("temp")

    # Existing regular file target for ENOTDIR
    reg_target = os.path.join(right, "regular_not_a_dir.txt")
    with open(reg_target, "wb") as f:
        f.write(b"existing-right-data")
    reg_hash = sha256_file(reg_target)

    # Existing directory for EEXIST / EISDIR tests
    existing_dir = os.path.join(left, "04_existing_dir")
    os.makedirs(existing_dir)
    with open(os.path.join(existing_dir, "child.txt"), "w", encoding="utf-8") as f:
        f.write("inside-dir")

    # Race/TOCTOU vanish file
    vanish_file = os.path.join(left, "05_vanish.txt")
    with open(vanish_file, "wb") as f:
        f.write(b"soon-gone")

    # Rename fixture
    ren_src = os.path.join(left, "06_ren_src.txt")
    with open(ren_src, "wb") as f:
        f.write(b"rename-intact")
    return SimpleNamespace(left=left, right=right, precious=precious, precious_hash=precious_hash, loop_dir=loop_dir, locked_dst=locked_dst, locked_inner=locked_inner, del_dir=del_dir, reg_target=reg_target, reg_hash=reg_hash, existing_dir=existing_dir, vanish_file=vanish_file, ren_src=ren_src)
