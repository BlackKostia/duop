#!/usr/bin/env python3
"""src/fs/sftp_proto.c and sftp_uri.c alone, compiled with AddressSanitizer and UBSan: every byte of a packet comes from a server.

SP1 the packets we send are those of the protocol, byte for byte; a full buffer is refused, not overrun
SP2 packets we read: fields, attributes with every combination of flags, cut at each length: zeros and `bad`, never a byte past the end
SP3 100 000 damaged packets
SP4 addresses: what is one, what is none; names: encoded and decoded again
SP5 mutation check
"""

import os
import random
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = {"proto": ROOT / "src/fs/sftp_proto.c", "uri": ROOT / "src/fs/sftp_uri.c"}
SEED = 0x5F7
MAIN = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "duop_sftp.h"
void mem_copy(void *d, const void *s, size_t n) { memcpy(d, s, n); }
int str_starts_with(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
const char *str_chr(const char *s, int c) { return strchr(s, c); }

static void hexout(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", p[i]); }
static uint8_t *unhex(const char *s, size_t *n)
{
    *n = strlen(s) / 2;
    uint8_t *p = malloc(*n ? *n : 1);                  /* exactly as long: one byte more is an error */
    for (size_t i = 0; i < *n; i++) { unsigned v; sscanf(s + 2 * i, "%2x", &v); p[i] = (uint8_t)v; }
    return p;
}
static void packet(size_t cap)
{
    SftpOut o = {malloc(cap ? cap : 1), 0, cap, 0, false};
    sftp_begin(&o, SSH_FXP_READ, 7);
    sftp_put_str(&o, "hndl", 4);
    sftp_put_u64(&o, 0x0102030405060708);
    sftp_put_u32(&o, 32768);
    sftp_end(&o);
    if (o.bad) printf("full"); else hexout(o.p, o.len);
    free(o.p);
}
/* N <hex>: a frame with a NAME body, read to its end */
static void names(const char *hex)
{
    size_t n;
    uint8_t *p = unhex(hex, &n);
    SftpIn in;
    int f = sftp_frame(p, n, &in);
    printf("%d", f);
    if (f > 0) {
        unsigned type = sftp_u8(&in), id = sftp_u32(&in);
        printf(" %u %u", type, id);
        for (uint32_t k = sftp_u32(&in); k && !in.bad; k--) {
            SftpStr a = sftp_str(&in), b = sftp_str(&in);
            SftpAttrs t = sftp_attrs(&in);
            printf(" [");
            hexout(a.p, a.n);
            printf(" %zu %llu %o %u]", b.n, (unsigned long long)t.size, t.mode, t.mtime);
        }
        printf(" left=%zu bad=%d", in.left, in.bad);
    }
    free(p);
}
int main(void)
{
    static char line[1 << 20];
    static SftpUri u;
    while (fgets(line, sizeof line, stdin)) {
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = 0;
        if (line[0] == 'P') packet((size_t)atoi(line + 2));
        else if (line[0] == 'N') names(line + 2);
        else if (line[0] == 'U') {
            if (sftp_uri_parse(line + 2, &u)) { printf("%s|%s|%s|", u.user, u.host, u.port); hexout((uint8_t *)u.path, strlen(u.path)); }
            else printf("none");
        } else if (line[0] == 'E') {
            size_t m;
            uint8_t *p = unhex(line + 2, &m);
            char out[256];
            size_t w = sftp_name_encode(p, m, out, sizeof out);
            if (w) hexout((uint8_t *)out, w); else printf("none");
            free(p);
        }
        printf("\n");
    }
}
"""


def build(t: Path, src: dict[str, Path] = SRC) -> Path:
    (t / "main.c").write_text(MAIN)
    exe = t / "sp"
    subprocess.run(["gcc", "-std=gnu2x", "-g", "-O1", "-w", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", f"-I{ROOT}/include",
                    "-fno-builtin", str(t / "main.c"), str(src["proto"]), str(src["uri"]), "-o", str(exe)], check=True, capture_output=True)
    return exe


def run(exe: Path, lines: list[str], timeout: float = 50) -> list[str]:
    r = subprocess.run([str(exe)], input="\n".join(lines) + "\n", capture_output=True, text=True, timeout=timeout, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    assert r.returncode == 0, r.stderr[-1500:]
    return r.stdout.splitlines()


def s(b: bytes) -> bytes:
    return struct.pack(">I", len(b)) + b


def attrs(flags: int, size: int, mode: int, mtime: int) -> bytes:
    out = struct.pack(">I", flags)
    if flags & 1:
        out += struct.pack(">Q", size)
    if flags & 2:
        out += struct.pack(">II", 1000, 1000)
    if flags & 4:
        out += struct.pack(">I", mode)
    if flags & 8:
        out += struct.pack(">II", 5, mtime)
    if flags & 0x80000000:
        out += struct.pack(">I", 2) + (s(b"a@b") + s(b"xyz")) * 2
    return out


FLAGS = [f | e for f in range(16) for e in (0, 0x80000000)]
BODY = b"".join(s(b"n%d" % i) + s(b"long") + attrs(f, 1 << 40, 0o100644, 77) for i, f in enumerate(FLAGS))
NAMES = s(struct.pack(">BII", 104, 9, len(FLAGS)) + BODY)


def check(exe: Path) -> None:
    want = s(struct.pack(">BI", 5, 7) + s(b"hndl") + struct.pack(">QI", 0x0102030405060708, 32768)).hex()
    out = run(exe, [f"P {c}" for c in range(40)])
    assert out == ["full"] * (len(want) // 2) + [want] * (40 - len(want) // 2), out

    entries = "".join(f" [{(b'n%d' % i).hex()} 4 {(1 << 40) * (f & 1)} {'100644' if f & 4 else 0} {77 if f & 8 else 0}]" for i, f in enumerate(FLAGS))
    out = run(exe, [f"N {NAMES.hex()}", f"N {(NAMES + b'more').hex()}"])
    assert out == [f"{len(NAMES)} 104 9{entries} left=0 bad=0"] * 2, out
    out = run(exe, [f"N {NAMES[:n].hex()}" for n in range(len(NAMES))])
    assert out == ["0"] * len(NAMES), "a packet that is not all there"
    short = run(exe, [f"N {s(NAMES[4:n]).hex()}" for n in range(5, len(NAMES))])
    assert all(line.endswith("bad=1") for line in short), [x for x in short if not x.endswith("bad=1")]
    endless = s(struct.pack(">BII", 104, 9, 1) + s(b"n") + s(b"l") + struct.pack(">II", 0x80000000, 0xFFFFFFFF))
    assert run(exe, [f"N {endless.hex()}"], timeout=2)[0].endswith("bad=1"), "a count that promises too much"
    assert run(exe, ["N 00000000", "N 00100001", "N ffffffff", "N 0010000068"]) == ["-1", "-1", "-1", "0"]


def check_noise(exe: Path) -> None:
    rng = random.Random(SEED)
    lines = []
    for _ in range(100_000):
        b = bytearray(NAMES[4:rng.randrange(9, 200)])
        for _ in range(rng.randrange(1, 5)):
            b[rng.randrange(5, len(b)) if len(b) > 5 else 0] = rng.choice([0, 1, 4, 0x7F, 0x80, 0xFF])
        lines.append("N " + s(bytes(b)).hex())
    parts = [lines[i::8] for i in range(8)]
    with ThreadPoolExecutor(8) as pool:
        assert sum(len(x) for x in pool.map(lambda p: run(exe, p), parts)) == len(lines)


def check_uri(exe: Path) -> None:
    big = "h" * 255
    good = {"sftp://": "|||/", "sftp://h": "|h||/", "sftp://h/": "|h||/", "sftp://u@h:22/a/b/": "u|h|22|/a/b", "sftp://h/~": "|h||.", "sftp://h/~/": "|h||.",
            "sftp://h/~/x/": "|h||x", "sftp://h/~x": "|h||/~x", "sftp://[::1]:9/%41%2f%zz%4": "|::1|9|/A/%zz%4", "sftp://a.b-c_d/": "|a.b-c_d||/",
            "sftp://web+1.x-y@h/": "web+1.x-y|h||/", "sftp://h//": "|h||/", "sftp://h/%0a": "|h||/\n", f"sftp://{big}/": f"|{big}||/"}
    for uri, want in good.items():
        head, path = want.rsplit("|", 1)
        assert run(exe, [f"U {uri}"]) == [f"{head}|{path.encode().hex()}"], uri
    bad = ["sftp:/h", "ftp://h/", "sftp:///x", "sftp://-h/", "sftp://u@-h/", "sftp://-u@h/", "sftp://@h/", "sftp://u@/", "sftp://h:/", "sftp://h:1a/", "sftp://h:123456/",
           "sftp://h h/", "sftp://h;x/", "sftp://$h/", "sftp://a@b@c/", "sftp://[h]/", "sftp://[::1/", "sftp://[::1]x/", "sftp://[]/", "sftp://h/%00", f"sftp://{'h' * 256}/",
           f"sftp://{'u' * 128}@h/", f"sftp://h/{'x' * 4096}", "sftp://ü/"]
    assert run(exe, [f"U {u}" for u in bad]) == ["none"] * len(bad), [u for u, o in zip(bad, run(exe, [f"U {u}" for u in bad])) if o != "none"]
    names = [b"a", b"a b", b"...", b"%41", b"50%", b"%4", b"%%41", b"\t\n\x7f", b"\xff\xfe", b"~", b"x" * 255] + [bytes([c]) for c in range(1, 256) if c not in b"/."]
    for name, out in zip(names, run(exe, [f"E {n.hex()}" for n in names])):
        text = bytes.fromhex(out)
        assert not any(c < 32 or c == 127 for c in text), name
        assert name != b"~" or text == b"%7E", "sftp://h/~ is the home folder, not an entry of /"
        if name in names[:8]:
            assert run(exe, ["U sftp://h/d/" + text.decode()]) == ["|h||" + (b"/d/" + name).hex()], name
    assert run(exe, [f"E {n.hex()}" for n in (b".", b"..", b"a/b", b"/", b"a\0b", b"", b"x" * 256, b"\n" * 86, b"a" + b"\n" * 85)]) == ["none"] * 9


MUTANTS = [
    ("proto", "bounds", "n > in->left", "n > in->left + 1"),
    ("proto", "string end", "(SftpStr){p, p ? n : 0}", "(SftpStr){p, n + 1}"),
    ("proto", "endless", "n && !in->bad; n--", "n; n--"),
    ("proto", "frame limit", "n > SFTP_PACKET_MAX", "n > SFTP_PACKET_MAX + 1"),
    ("proto", "frame part", "if (n > head.left) return 0;", ""),
    ("proto", "ids", "if (has & ATTR_IDS) (void)take(in, 8);", ""),
    ("proto", "times", "(void)sftp_u32(in);\n        a.mtime", "a.mtime"),
    ("proto", "out bounds", "n > out->cap - out->len", "n > out->cap - out->len + 1"),
    ("proto", "length", "end - out->start - 4", "end - out->start"),
    ("uri", "option", "if (!alnum(*s)) return false;", ""),
    ("uri", "zero byte", "if (!c) return false;", ""),
    ("uri", "path room", "n + 1 >= PATH_MAX", "n >= PATH_MAX + 1"),
    ("uri", "slash", "c == '/' || ", ""),
    ("uri", "name room", "w + (odd ? 3 : 1) >= cap", "w + 1 >= cap"),
    ("uri", "percent", "n - i > 2 && ", ""),
    ("uri", "del", "c < 32 || c == 127", "c < 32"),
    ("uri", "home folder", "(c == '~' && n == 1)", "false"),
]


def mutant(t: Path, m: tuple[str, str, str, str]) -> bool:
    key, name, old, new = m
    text = SRC[key].read_text()
    assert old in text, f"mutation anchor vanished: {name}"
    d = t / name.replace(" ", "_")
    d.mkdir()
    (d / "x.c").write_text(text.replace(old, new, 1))
    try:
        exe = build(d, {**SRC, key: d / "x.c"})
        check(exe)
        check_uri(exe)
    except (AssertionError, subprocess.SubprocessError, ValueError):
        return True
    return False


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_sp_") as d:
        t = Path(d)
        exe = build(t)
        check(exe)
        print("[PASS] SP1, SP2. packets out and in, cut at every length")
        check_noise(exe)
        print("[PASS] SP3. 100000 damaged packets")
        check_uri(exe)
        print("[PASS] SP4. addresses and names")
        with ThreadPoolExecutor(8) as pool:
            lost = [m[1] for m, ok in zip(MUTANTS, pool.map(lambda m: mutant(t, m), MUTANTS)) if not ok]
        assert not lost, f"mutants not noticed: {lost}"
        print(f"[PASS] SP5. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")
    print("ALL SFTP PROTOCOL TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
