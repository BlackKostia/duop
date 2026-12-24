#!/usr/bin/env python3
"""Extensive reliability, data-integrity, and fault-injection PTY tests for Duop FS ops (helpers and fixture trees: fs_reliability_support.py)."""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fs_reliability_support import (BINARY, KEY_ALT_L, KEY_CTRL_N, KEY_CTRL_R, KEY_CTRL_U, KEY_DOWN, KEY_ESC, KEY_F2, KEY_F5, KEY_F6, KEY_F7,  # noqa: E402
                                    KEY_F8, NO_SUDO, PtySession, clear_filter, copy_focused, delete_focused, find_exdev_base, focus_by_filter,
                                    make_adversarial_tree, make_happy_tree, make_writable_recursive, move_focused, reset_status, sha256_file,
                                    wait_for_text)


def happy_files(sess: PtySession, f) -> None:
    """R1-R4: a multi-chunk binary, an empty file, a 0444 source, a 340-entry folder."""
    right, big_hash, ro_src, ro_hash, wide_dir = f.right, f.big_hash, f.ro_src, f.ro_hash, f.wide_dir
    # A1: Multi-chunk binary F5 Copy
    focus_by_filter(sess, "01_large_bin")
    copy_focused(sess, expect_text="Copied successfully")
    clear_filter(sess)
    big_dst = os.path.join(right, "01_large_bin.dat")
    assert os.path.isfile(big_dst) and sha256_file(big_dst) == big_hash, "Multi-chunk copy corrupted data"
    assert (os.stat(big_dst).st_mode & 0o100) != 0, "Multi-chunk copy lost executable bit"
    print("[PASS] R1. Multi-chunk 160 KiB copy byte/SHA-256 & mode preservation")

    # A2: Zero-byte file F5 Copy & F6 Move
    focus_by_filter(sess, "02_empty")
    copy_focused(sess, expect_text="Copied successfully")
    clear_filter(sess)
    empty_dst = os.path.join(right, "02_empty.bin")
    assert os.path.isfile(empty_dst) and os.path.getsize(empty_dst) == 0, "Empty file copy failed"
    print("[PASS] R2. Zero-byte empty file copy")

    # A3: Read-only (0444) source file copy
    focus_by_filter(sess, "03_readonly")
    copy_focused(sess, expect_text="Copied successfully")
    clear_filter(sess)
    ro_dst = os.path.join(right, "03_readonly.txt")
    assert os.path.isfile(ro_dst) and sha256_file(ro_dst) == ro_hash, "0444 read-only file copy failed"
    assert sha256_file(ro_src) == ro_hash, "0444 source modified during copy"
    print("[PASS] R3. Read-only (0444) source file copy preserves source & copies contents")

    # A4: Wide directory (>340 files across getdents64 batches) Copy & Delete
    focus_by_filter(sess, "04_wide_dir")
    copy_focused(sess, expect_text="Copied successfully")
    wide_dst = os.path.join(right, "04_wide_dir")
    assert len(os.listdir(wide_dst)) == 340, f"Expected 340 copied files, got {len(os.listdir(wide_dst))}"
    assert open(os.path.join(wide_dst, "entry_0339_verylong_reliability_padding_segment.dat")).read() == "payload-339\n"
    delete_focused(sess, expect_text="Deleted successfully")
    clear_filter(sess)
    assert not os.path.exists(wide_dir), "Wide dir delete left directory behind"
    print("[PASS] R4. Multi-batch getdents64 (340 files) recursive Copy & Delete")


def happy_trees(sess: PtySession, f) -> None:
    """R5-R8: a deep tree with dotfiles, odd names, symlinks and a no-follow delete, batch copy and move."""
    left, right, weird_name, weird_hash, sym_dir_holder, outside_guard, batch_a, batch_b = f.left, f.right, f.weird_name, f.weird_hash, f.sym_dir_holder, f.outside_guard, f.batch_a, f.batch_b
    # A5: Deep tree + hidden dotfiles + empty subdir Copy & Delete
    focus_by_filter(sess, "05_deep_tree")
    copy_focused(sess, expect_text="Copied successfully")
    clear_filter(sess)
    copied_leaf = os.path.join(
        right, "05_deep_tree", *(f"lvl_{i}" for i in range(10)), "leaf.txt"
    )
    copied_empty = os.path.join(
        right, "05_deep_tree", *(f"lvl_{i}" for i in range(10)), "empty_leaf_dir"
    )
    copied_dot = os.path.join(right, "05_deep_tree", ".hidden_top")
    assert os.path.isfile(copied_leaf) and open(copied_leaf).read() == "deep-leaf-ok"
    assert os.path.isdir(copied_empty), "Empty leaf subdir lost during recursive copy"
    assert os.path.isfile(copied_dot), "Hidden dotfile lost during recursive copy"
    print("[PASS] R5. 10-level deep tree + dotfiles + empty leaf recursive copy")

    # A6: Special filenames (spaces, quotes, leading dash, Cyrillic) Copy & Move
    focus_by_filter(sess, "привіт файл")
    copy_focused(sess, expect_text="Copied successfully")
    clear_filter(sess)
    weird_dst = os.path.join(right, weird_name)
    assert os.path.isfile(weird_dst) and sha256_file(weird_dst) == weird_hash, "Special filename copy mismatch"
    print("[PASS] R6. Special chars / quotes / leading dash / Cyrillic filename copy")

    # A7: Symlink preservation (valid & dangling) + NO-FOLLOW delete safety
    focus_by_filter(sess, "07_sym_valid")
    copy_focused(sess, expect_text="Copied successfully")
    clear_filter(sess)
    sym_v_dst = os.path.join(right, "07_sym_valid")
    assert os.path.islink(sym_v_dst) and os.readlink(sym_v_dst) == "03_readonly.txt", "Valid symlink dereferenced or broken"

    focus_by_filter(sess, "07_sym_dangling")
    copy_focused(sess, expect_text="Copied successfully")
    clear_filter(sess)
    sym_d_dst = os.path.join(right, "07_sym_dangling")
    assert os.path.islink(sym_d_dst) and os.readlink(sym_d_dst) == "/nonexistent/duop/dangling_target_999"

    focus_by_filter(sess, "08_sym_holder")
    delete_focused(sess, expect_text="Deleted successfully")
    clear_filter(sess)
    assert not os.path.lexists(sym_dir_holder), "Holder dir was not deleted"
    assert os.path.isfile(outside_guard) and open(outside_guard).read() == "DO_NOT_DELETE_ME", \
        "CRITICAL: Recursive delete followed symlink outside target tree!"
    print("[PASS] R7. Symlink preservation (valid & dangling) & AT_SYMLINK_NOFOLLOW delete safety")

    # A8: Heterogeneous batch mark Copy -> Move -> Delete
    focus_by_filter(sess, "09_batch_")
    sess.send(b" ", wait=0.05)  # mark first batch entry
    sess.send(KEY_DOWN + b" ", wait=0.05)  # mark second batch entry
    wait_for_text(sess, "2 selected")
    copy_focused(sess, expect_text="Copied successfully")
    assert os.path.isfile(os.path.join(right, "09_batch_a.txt"))
    assert os.path.isfile(os.path.join(right, "09_batch_b.txt"))
    assert os.path.isfile(batch_a) and os.path.isfile(batch_b), "Copy batch removed sources"

    # Still filtered to 09_batch_, mark both and Move into custom subfolder
    batch_sub = os.path.join(right, "batch_moved_dst")
    os.makedirs(batch_sub)
    sess.send(b"*", wait=0.05)
    wait_for_text(sess, "2 selected")
    move_focused(sess, custom_dst=batch_sub, expect_text="Moved successfully")
    clear_filter(sess)
    assert not os.path.exists(batch_a) and not os.path.exists(batch_b), "Move batch left sources"
    assert open(os.path.join(batch_sub, "09_batch_a.txt"), "rb").read() == b"batch-alpha"
    assert open(os.path.join(batch_sub, "09_batch_b.txt"), "rb").read() == b"batch-beta"
    print("[PASS] R8. Batch Copy & Batch Move preserve payload and source semantics")


def run_happy_scale_and_edge_tests() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_rel_a_") as tmp:
        f = make_happy_tree(tmp)
        sess = PtySession(BINARY, ["--lang", "en", f.left, f.right], extra_env=NO_SUDO)
        try:
            sess.drain(0.25)
            happy_files(sess, f)
            happy_trees(sess, f)

            sess.send(b"q", wait=0.05)
            rc = sess.wait_exit(timeout=2.0)
            assert rc == 0, f"Unexpected exit code {rc}"
        finally:
            make_writable_recursive(tmp)


def adversarial_cancel_self(sess: PtySession, f) -> None:
    """F1-F4: cancelled dialogs, operations on "..", a copy onto itself and into its own descendant."""
    left, right, precious, precious_hash, loop_dir = f.left, f.right, f.precious, f.precious_hash, f.loop_dir
    # F1: Dialog Cancellation Safety (F5, F6, F8, F2, F7 Esc -> 0 changes)
    focus_by_filter(sess, "01_precious")
    copy_focused(sess, confirm=False)
    move_focused(sess, confirm=False)
    delete_focused(sess, confirm=False)
    sess.send(KEY_F2, wait=0.05)
    wait_for_text(sess, "Rename")
    sess.send(KEY_ESC, wait=0.05)
    sess.send(KEY_F7, wait=0.05)
    wait_for_text(sess, "Create Directory")
    sess.send(b"should_not_exist" + KEY_ESC, wait=0.05)
    clear_filter(sess)
    assert os.path.isfile(precious) and sha256_file(precious) == precious_hash
    assert not os.path.exists(os.path.join(right, "01_precious.txt"))
    assert not os.path.exists(os.path.join(left, "should_not_exist"))
    print("[PASS] F1. Cancel (Esc) on Copy/Move/Delete/Rename/Mkdir leaves disk untouched")

    # F2: Reject operations on '..' (FE_IS_PARENT)
    sess.send(b"\x1b[H", wait=0.05)  # Home -> cursor on '..'
    sess.send(KEY_F5, wait=0.06)
    wait_for_text(sess, "Cannot operate on '..'")
    sess.send(KEY_F6, wait=0.06)
    wait_for_text(sess, "Cannot operate on '..'")
    sess.send(KEY_F2, wait=0.06)
    wait_for_text(sess, "Cannot operate on '..'")
    sess.send(KEY_F8, wait=0.06)
    assert "Confirm Delete" not in sess.vt.full_text(), "F8 opened Confirm Delete on '..'"
    print("[PASS] F2. Safe rejection of F2/F5/F6/F8 on '..' parent entry")

    # F3: Copy onto self -> err_same & ZERO truncation of existing content!
    focus_by_filter(sess, "01_precious")
    copy_focused(sess, custom_dst=precious, expect_text="Source and destination are the same")
    clear_filter(sess)
    assert os.path.isfile(precious) and sha256_file(precious) == precious_hash, \
        "CRITICAL: Self-copy truncated/corrupted source file!"
    print("[PASS] F3. Copy onto same file/inode rejected without O_TRUNC data loss")

    # F4: Copy directory into its own descendant (loop_dir -> loop_dir/inner_child & loop_dir/new_sub)
    reset_status(sess)
    focus_by_filter(sess, "02_loop_dir")
    copy_focused(
        sess,
        custom_dst=os.path.join(loop_dir, "new_sub"),
        expect_text="Source and destination are the same",
    )
    assert not os.path.exists(os.path.join(loop_dir, "new_sub")), \
        "CRITICAL: Self-descendant copy created recursive directory tree on disk!"
    # Also test existing subdirectory target where exec_batch_transfer joins loop_dir basename!
    reset_status(sess)
    copy_focused(
        sess,
        custom_dst=os.path.join(loop_dir, "inner_child"),
        expect_text="Source and destination are the same",
    )
    clear_filter(sess)
    assert not os.path.exists(os.path.join(loop_dir, "inner_child", "02_loop_dir")), \
        "CRITICAL: Copy into existing child subdir triggered self-copy tree!"
    assert open(os.path.join(loop_dir, "anchor.txt"), "rb").read() == b"anchor-keep"
    print("[PASS] F4. Copy directory into own descendant safely blocked (no infinite recursion)")


def adversarial_errors(sess: PtySession, f) -> None:
    """F5-F7: EACCES, ENOENT and ENOTDIR keep the source and the target intact; a partial batch delete reloads the pane."""
    right, precious, precious_hash, locked_dst, locked_inner, del_dir, reg_target, reg_hash = f.right, f.precious, f.precious_hash, f.locked_dst, f.locked_inner, f.del_dir, f.reg_target, f.reg_hash
    # F5: Copy & Move to read-only (0555) directory -> Permission denied + source untouched!
    reset_status(sess)
    focus_by_filter(sess, "01_precious")
    copy_focused(sess, custom_dst=os.path.join(locked_dst, "c.txt"), expect_text="Permission denied")
    assert not os.path.exists(os.path.join(locked_dst, "c.txt"))
    assert sha256_file(precious) == precious_hash

    reset_status(sess)
    move_focused(sess, custom_dst=os.path.join(locked_dst, "m.txt"), expect_text="Permission denied")
    clear_filter(sess)
    assert os.path.isfile(precious) and sha256_file(precious) == precious_hash, \
        "CRITICAL: Failed Move deleted or corrupted source file!"
    assert not os.path.exists(os.path.join(locked_dst, "m.txt"))
    print("[PASS] F5. EACCES on Copy/Move preserves source file 100% intact")

    # F6: Copy & Move to nonexistent parent (ENOENT) and multi-move into regular file (ENOTDIR)
    reset_status(sess)
    focus_by_filter(sess, "01_precious")
    copy_focused(
        sess,
        custom_dst=os.path.join(right, "missing_parent", "sub", "x.txt"),
        expect_text="File or directory not found",
    )
    reset_status(sess)
    move_focused(
        sess,
        custom_dst=os.path.join(right, "missing_parent", "sub", "x.txt"),
        expect_text="File or directory not found",
    )
    assert os.path.isfile(precious) and sha256_file(precious) == precious_hash

    # Batch move onto an existing regular file -> ENOTDIR, source & existing file untouched!
    sess.send(b" ", wait=0.05)
    move_focused(sess, custom_dst=reg_target, expect_text="Not a directory")
    sess.send(b" ", wait=0.05)  # unmark
    clear_filter(sess)
    assert os.path.isfile(precious) and sha256_file(precious) == precious_hash
    assert sha256_file(reg_target) == reg_hash
    print("[PASS] F6. ENOENT & ENOTDIR on Copy/Move leave both source and regular target intact")

    # F7: Partial Batch Delete failure reloads pane honestly & protects locked item
    reset_status(sess)
    dx1, dy1 = sess.vt.find_text("02a_deleteme_dir")
    sess.send_mouse(0, dx1, dy1, "M", wait=0.05); sess.send_mouse(0, dx1, dy1, "m", wait=0.05)
    sess.send(b" ", wait=0.05)
    dx2, dy2 = sess.vt.find_text("03_locked_sub")
    sess.send_mouse(0, dx2, dy2, "M", wait=0.05); sess.send_mouse(0, dx2, dy2, "m", wait=0.05)
    sess.send(b" ", wait=0.05)
    wait_for_text(sess, "2 selected")
    delete_focused(sess, expect_text="Permission denied")
    assert not os.path.exists(del_dir), "Valid item before failing item was expected deleted"
    assert os.path.exists(locked_inner), "Locked protected file should still exist"
    assert "02a_deleteme_dir" not in sess.vt.full_text(), \
        "Stale phantom entry '02a_deleteme_dir' stayed visible in panel after partial delete failure!"
    assert "selected" not in sess.vt.full_text(), \
        "Stale selection counter remained after partial delete reload!"
    print("[PASS] F7. Partial batch Delete shows error, protects EACCES subtree & refreshes pane")


def adversarial_races_ua(sess: PtySession, f) -> None:
    """F8-F10: a source that vanishes behind an open dialog, EEXIST without clobbering, Rename EACCES, Ukrainian error parity."""
    right, precious, precious_hash, locked_dst, existing_dir, vanish_file, ren_src = f.right, f.precious, f.precious_hash, f.locked_dst, f.existing_dir, f.vanish_file, f.ren_src
    # F8: TOCTOU race — file disappears between opening dialog and pressing Enter
    focus_by_filter(sess, "05_vanish")
    sess.send(KEY_F5, wait=0.06)
    wait_for_text(sess, "Copy")
    os.unlink(vanish_file)
    sess.send(b"\r", wait=0.08)
    wait_for_text(sess, "File or directory not found")
    clear_filter(sess)
    assert not os.path.exists(os.path.join(right, "05_vanish.txt"))
    sess.send(KEY_CTRL_R, wait=0.06)
    print("[PASS] F8. Vanished source during open dialog handled cleanly without crash")

    # F9: Mkdir EEXIST, NewFile EEXIST (must NOT clobber existing file or dir!), Rename EACCES
    reset_status(sess)
    sess.send(KEY_F7, wait=0.05)
    wait_for_text(sess, "Create Directory")
    sess.send(b"04_existing_dir\r", wait=0.08)
    wait_for_text(sess, "Destination already exists")

    reset_status(sess)
    sess.send(KEY_CTRL_N, wait=0.05)
    wait_for_text(sess, "Create New File")
    sess.send(b"04_existing_dir\r", wait=0.08)
    wait_for_text(sess, "Destination already exists")
    assert os.path.isdir(existing_dir) and os.path.isfile(os.path.join(existing_dir, "child.txt"))

    reset_status(sess)
    sess.send(KEY_CTRL_N, wait=0.05)
    wait_for_text(sess, "Create New File")
    sess.send(b"01_precious.txt\r", wait=0.08)
    wait_for_text(sess, "Destination already exists")
    assert sha256_file(precious) == precious_hash, \
        "CRITICAL: Ctrl+N New File truncated existing file!"

    reset_status(sess)
    focus_by_filter(sess, "06_ren_src")
    sess.send(KEY_F2, wait=0.05)
    wait_for_text(sess, "Rename")
    sess.send(KEY_CTRL_U + os.path.join(locked_dst, "nope.txt").encode("utf-8") + b"\r", wait=0.08)
    wait_for_text(sess, "Permission denied")
    clear_filter(sess)
    assert os.path.isfile(ren_src) and open(ren_src, "rb").read() == b"rename-intact"
    print("[PASS] F9. Mkdir/NewFile EEXIST non-clobber & Rename EACCES safe rejections")

    # F10: Switch live to Ukrainian (Alt+L) and check localized error parity
    sess.send(KEY_ALT_L, wait=0.06)
    sess.send(b"\x1b[H", wait=0.05)  # Home -> '..'
    sess.send(KEY_F5, wait=0.06)
    wait_for_text(sess, "Неможливо виконати над '..'")
    focus_by_filter(sess, "01_precious")
    copy_focused(sess, custom_dst=precious, expect_text="Джерело і призначення збігаються")
    copy_focused(sess, custom_dst=os.path.join(locked_dst, "ua.txt"), expect_text="Доступ заборонено")
    clear_filter(sess)
    print("[PASS] F10. Ukrainian error banners parity (.., ErrSame, Permission denied)")



def run_adversarial_failure_tests() -> None:
    if os.geteuid() == 0:
        print("[SKIP] Running as root bypasses POSIX 0555 EACCES tests")
        return

    with tempfile.TemporaryDirectory(prefix="duop_rel_f_") as tmp:
        f = make_adversarial_tree(tmp)
        sess = PtySession(BINARY, ["--lang", "en", f.left, f.right], extra_env=NO_SUDO)
        try:
            sess.drain(0.25)
            adversarial_cancel_self(sess, f)
            adversarial_errors(sess, f)
            adversarial_races_ua(sess, f)

            sess.send(b"q", wait=0.05)
            rc = sess.wait_exit(timeout=2.0)
            assert rc == 0, f"Unexpected exit code {rc}"
        finally:
            make_writable_recursive(tmp)


def run_cross_device_exdev_tests() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_exdev_src_") as src_tmp:
        exdev_parent = find_exdev_base(os.stat(src_tmp).st_dev)
        if not exdev_parent:
            print("[SKIP] No distinct writable mount found for live -EXDEV cross-filesystem test")
            return

        with tempfile.TemporaryDirectory(prefix="duop_exdev_dst_", dir=exdev_parent) as dst_tmp:
            assert os.stat(src_tmp).st_dev != os.stat(dst_tmp).st_dev
            left = os.path.join(src_tmp, "left")
            right = os.path.join(dst_tmp, "right")
            locked_mount_dst = os.path.join(dst_tmp, "locked_right")
            os.makedirs(left)
            os.makedirs(right)
            os.makedirs(locked_mount_dst)

            # Payload on source FS
            tree_src = os.path.join(left, "01_xdev_tree")
            os.makedirs(os.path.join(tree_src, "nested"))
            big_xdev = os.path.join(tree_src, "nested", "128k.bin")
            with open(big_xdev, "wb") as f:
                f.write(bytes((i * 73) & 0xFF for i in range(128 * 1024 + 19)))
            xdev_hash = sha256_file(big_xdev)

            ro_xdev = os.path.join(tree_src, "ro.txt")
            with open(ro_xdev, "wb") as f:
                f.write(b"xdev-ro")
            os.chmod(ro_xdev, 0o444)

            sym_xdev = os.path.join(tree_src, "sym_in_tree")
            os.symlink("ro.txt", sym_xdev)

            # File to test -EXDEV fallback FAILURE preservation
            keep_src = os.path.join(left, "02_must_survive_exdev_err.txt")
            keep_payload = b"SURVIVES_CROSS_FS_COPY_FAILURE_" * 100
            with open(keep_src, "wb") as f:
                f.write(keep_payload)
            keep_hash = sha256_file(keep_src)

            if os.geteuid() != 0:
                os.chmod(locked_mount_dst, 0o555)

            sess = PtySession(BINARY, ["--lang", "en", left, right], extra_env=NO_SUDO)
            try:
                sess.drain(0.25)

                # X1: Successful cross-FS Move (triggers EXDEV -> copy + delete fallback)
                focus_by_filter(sess, "01_xdev_tree")
                move_focused(sess, expect_text="Moved successfully")
                clear_filter(sess)
                assert not os.path.exists(tree_src), "Cross-FS Move left source behind"
                dst_tree = os.path.join(right, "01_xdev_tree")
                assert sha256_file(os.path.join(dst_tree, "nested", "128k.bin")) == xdev_hash
                assert open(os.path.join(dst_tree, "ro.txt"), "rb").read() == b"xdev-ro"
                assert os.path.islink(os.path.join(dst_tree, "sym_in_tree"))
                assert os.readlink(os.path.join(dst_tree, "sym_in_tree")) == "ro.txt"
                print("[PASS] X1. Live -EXDEV cross-FS recursive Move (128 KiB + 0444 + symlink)")

                # X2: Cross-FS Move failure to read-only target mount -> source stays 100% intact!
                if os.geteuid() != 0:
                    focus_by_filter(sess, "02_must_survive_exdev_err")
                    move_focused(
                        sess,
                        custom_dst=os.path.join(locked_mount_dst, "fail.txt"),
                        expect_text="Permission denied",
                    )
                    clear_filter(sess)
                    assert os.path.isfile(keep_src) and sha256_file(keep_src) == keep_hash, \
                        "CRITICAL: Source deleted after cross-FS fallback copy failure!"
                    assert not os.path.exists(os.path.join(locked_mount_dst, "fail.txt"))
                    print("[PASS] X2. Live -EXDEV cross-FS Move EACCES failure preserves source 100%")

                sess.send(b"q", wait=0.05)
                rc = sess.wait_exit(timeout=2.0)
                assert rc == 0, f"Unexpected exit code {rc}"
            finally:
                make_writable_recursive(src_tmp)
                make_writable_recursive(dst_tmp)


def main() -> None:
    if not os.path.isfile(BINARY):
        raise SystemExit(f"Binary not found: {BINARY}")
    t0 = time.monotonic()
    run_happy_scale_and_edge_tests()
    run_adversarial_failure_tests()
    run_cross_device_exdev_tests()
    dt = time.monotonic() - t0
    print(f"ALL FS RELIABILITY TESTS PASSED ({dt:.2f}s).")


if __name__ == "__main__":
    main()
