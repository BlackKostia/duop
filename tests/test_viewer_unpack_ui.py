#!/usr/bin/env python3
"""F3 on a compressed file (src/ui/viewer_unpack.c, src/fs/arc_flow.c) on a real process through a pty.

VU1 .gz .zst .xz .bz2 .lzma and a .gz of several members show their text with line numbers, whatever the name is; a .tar.gz and a plain file stay what they were
VU2 Z shows the packed bytes and back; F, and E in Hex mode, say why not; the file is never written to
VU3 a damaged or cut file is shown up to the damage and says so; one that gives nothing shows its bytes
VU4 a big one: its beginning is there at once, keys are answered, the filter counts all of it at the end
VU5 closing the viewer at any time leaves no process, no open file and nothing on the disk; so does killing Duop
VU6 the limit of what may be unpacked: the beginning and a word about it
VU7 empty and binary contents, the filter and levels of an unpacked log, a member of an archive
"""

import bz2
import gzip
import io
import lzma
import os
import random
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import KEY_ESC, focus_by_filter, wait_for_gone, wait_for_text, wait_until  # noqa: E402
from test_viewer_filter_ui import END, F3, View, sample  # noqa: E402


def zstd(data: bytes) -> bytes | None:
    exe = shutil.which("zstd")
    return subprocess.run([exe, "-c", "-q"], input=data, capture_output=True, check=True).stdout if exe else None


def children(pid: int) -> list[int]:
    out = []
    for p in os.listdir("/proc"):
        if p.isdigit():
            try:
                with open(f"/proc/{p}/stat") as f:
                    fields = f.read().rsplit(")", 1)[1].split()
            except OSError:
                continue
            if int(fields[1]) == pid and fields[0] != "Z":
                out.append(int(p))
    return out


def files(pid: int) -> int:
    return len(os.listdir(f"/proc/{pid}/fd"))


def test_formats(tmp: str) -> None:
    text = sample(300).encode()
    cases = {"app.log.1.gz": gzip.compress(text), "two.gz": gzip.compress(text[:5000]) + gzip.compress(text[5000:]), "a.xz": lzma.compress(text), "a.bz2": bz2.compress(text),
             "a.lzma": lzma.compress(text, format=lzma.FORMAT_ALONE), "noname": gzip.compress(text)}
    z = zstd(text)
    if z:
        cases["a.log.zst"] = z
    for i, (name, data) in enumerate(cases.items()):
        with View(os.path.join(tmp, str(i)), data, name=name) as v:
            wait_for_text(v.s, "[UNPACKED]")
            assert v.rows()[0] == (1, "10:00:01 host app[1]: request 1 took 7 ms"), (name, v.rows()[:2])
            v.keys(END)
            v.wait_numbers(list(range(301 - len(v.numbers()), 301)))
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode="w:gz") as t:
        t.addfile(tarfile.TarInfo("x"))
    for i, (name, data) in enumerate({"a.tar.gz": b.getvalue(), "a.txt": b"BZh is no archive\n"}.items()):
        with View(os.path.join(tmp, f"p{i}"), data, name=name) as v:
            assert "[UNPACKED]" not in v.s.vt.full_text() and ("1f 8b" in v.s.vt.full_text()) == (i == 0), v.s.vt.full_text()
    print(f"[PASS] VU1. {len(cases)} compressed files show their text; a .tar.gz and a plain file as before")


def test_raw(tmp: str) -> None:
    data = gzip.compress(sample(300).encode())
    with View(tmp, data) as v:
        wait_for_text(v.s, "[UNPACKED]")
        v.keys(b"f")
        wait_for_text(v.s, "[Only a regular file can be followed]")
        v.keys(b"z")
        wait_for_text(v.s, "[PACKED]")
        wait_for_text(v.s, "1f 8b 08")
        v.keys(b"z", b"h")
        wait_for_text(v.s, "31 30 3a 30 30")
        v.keys(b"e")
        wait_for_text(v.s, "[Unpacked text cannot be edited")
        v.keys(b"f", b"f", b"\x13", b"z", b"e", b"0", b"0", b"\x1a", b"z")
        wait_for_text(v.s, "[PACKED]")                                 # begun to edit: the bytes stay
        with open(v.log, "rb") as f:
            assert f.read() == data
    print("[PASS] VU2. Z shows the file itself; no following, no editing of unpacked text; the file is as it was")


def test_damaged(tmp: str) -> None:
    text = "".join(f"{i} {random.Random(i).random()}\n" for i in range(60_000)).encode()
    whole = gzip.compress(text)
    broken = bytearray(whole)
    broken[len(whole) // 2:len(whole) // 2 + 50] = bytes(50)
    for i, data in enumerate((whole[:len(whole) // 2], bytes(broken), whole[:-6])):
        with View(os.path.join(tmp, str(i)), data, name="x.gz") as v:
            wait_for_text(v.s, "[DAMAGED")
            assert v.rows()[0][1].startswith("0 0."), v.rows()[:2]
            v.keys(END)
            assert v.numbers()[-1] > (10_000 if i < 2 else 59_990), v.numbers()
    with View(os.path.join(tmp, "n"), whole[:30] + bytes(3000), name="x.gz") as v:
        wait_for_text(v.s, "[DAMAGED")
        wait_for_text(v.s, "1f 8b 08")
    print("[PASS] VU3. damaged files are shown up to the damage and say so")


def big(mb: int) -> bytes:
    block = sample(20_000).encode()
    z = gzip.compress(block, 1)
    return z * (mb * 1_000_000 // len(block))


def test_big(tmp: str) -> None:
    data = big(400)
    with View(tmp, data, name="big.log.gz") as v:
        wait_for_text(v.s, "request 1 took", timeout=1)
        assert "[UNPACKING]" in v.s.vt.full_text(), "400 MB cannot be done already"
        t0 = time.monotonic()
        v.keys(b"/", b"request 20000 ")
        wait_for_text(v.s, "request 20000 _", timeout=1)
        assert time.monotonic() - t0 < 1
        wait_until(lambda: v.numbers()[:1] == [20_000], "found while it is unpacked", timeout=10, sess=v.s)
        wait_for_text(v.s, "[UNPACKED]", timeout=40)
        n = data.count(b"\x1f\x8b\x08\x00")
        wait_until(lambda: f"  {n} " in v.s.vt.row_text(32) and "%" not in v.s.vt.row_text(32), "all of them are counted", timeout=20, sess=v.s)
        assert not children(v.s.pid)
    print("[PASS] VU4. 400 MB: the beginning at once, the filter works meanwhile and counts all of it")


def test_leaves_nothing(tmp: str) -> None:
    data, scratch = big(400), os.path.join(tmp, "scratch")
    os.makedirs(scratch)
    os.environ["TMPDIR"] = scratch
    with View(tmp, data, name="big.log.gz") as v:
        wait_for_text(v.s, "[UNPACKING]", timeout=1)
        inside = files(v.s.pid)
        for pause in (0, 0.03, 0.2):
            v.keys(KEY_ESC)
            wait_for_gone(v.s, "[UNPACKING]")
            wait_until(lambda: not children(v.s.pid), "the process ends with the window", sess=v.s)
            assert files(v.s.pid) < inside and not os.listdir(scratch)
            v.s.send(F3, wait=pause)
        wait_until(lambda: len(children(v.s.pid)) == 1, "unpacking again", sess=v.s)
        kid = children(v.s.pid)[0]
        os.kill(v.s.pid, 9)
        wait_until(lambda: not os.path.exists(f"/proc/{kid}") or open(f"/proc/{kid}/stat").read().split(")")[1].split()[0] == "Z", "it ends with Duop")
        assert not os.listdir(scratch)
    print("[PASS] VU5. nothing stays behind: closed at any moment, or Duop killed")


def test_limit(tmp: str) -> None:
    os.makedirs(os.path.join(tmp, ".config", "duop"))
    with open(os.path.join(tmp, ".config", "duop", "duoprc"), "w") as f:
        f.write("arc_open_max_mb = 3\n")
    with View(tmp, big(20), name="big.log.gz") as v:
        wait_for_text(v.s, "[NO ROOM: only the beginning]")
        v.keys(END)
        n = v.numbers()
        assert n and 40_000 < n[-1] < 90_000, n
    print("[PASS] VU6. over the limit: the beginning, and the viewer says so")


def test_contents(tmp: str) -> None:
    with View(os.path.join(tmp, "e"), gzip.compress(b""), name="e.gz") as v:
        wait_for_text(v.s, "[UNPACKED]")
        v.keys(END, b"/", b"x", b"\r", b"h", b"h", b"z", b"z", KEY_ESC)
        os.kill(v.s.pid, 0)
    with View(os.path.join(tmp, "b"), gzip.compress(bytes(range(64)) * 10), name="b.gz") as v:
        wait_for_text(v.s, "00 01 02 03")
    with View(os.path.join(tmp, "l"), gzip.compress(b"INFO a\nERROR b\n  at c\nWARN d\n"), name="app.log.2.gz") as v:
        v.keys(b"l", b"l")
        v.wait_numbers([2, 3])
        v.keys(b"z", b"z")
        v.wait_numbers([2, 3])
    d = os.path.join(tmp, "t")
    b = io.BytesIO()
    inner = gzip.compress(b"inner text\n")
    with tarfile.open(fileobj=b, mode="w") as t:
        i = tarfile.TarInfo("in.log.gz")
        i.size = len(inner)
        t.addfile(i, io.BytesIO(inner))
    with View(d, b.getvalue(), name="a.tar") as v:
        v.keys(KEY_ESC)
        v.s.drain(0.2)
        v.keys(b"\r", KEY_ESC)                                         # Esc: the filter that found a.tar
        wait_for_text(v.s, "in.log.gz")
        focus_by_filter(v.s, "in.log")
        v.keys(F3)
        wait_for_text(v.s, "inner text")
    print("[PASS] VU7. empty, binary, levels of an unpacked log, a compressed member of an archive")


TESTS = [test_formats, test_raw, test_damaged, test_big, test_leaves_nothing, test_limit, test_contents]


def main() -> None:
    import multiprocessing as mp
    todo = [t for t in TESTS if len(sys.argv) < 2 or t.__name__ in sys.argv[1:]]

    def one(test) -> None:
        with tempfile.TemporaryDirectory(prefix="duop_vu_") as d:
            test(d)
    ps = [mp.get_context("fork").Process(target=one, args=(t,)) for t in todo]
    for p in ps:
        p.start()
    for p in ps:
        p.join()
    assert not any(p.exitcode for p in ps), [t.__name__ for t, p in zip(todo, ps) if p.exitcode]
    print("ALL VIEWER UNPACK TESTS PASSED.")


if __name__ == "__main__":
    main()
