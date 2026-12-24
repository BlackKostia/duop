"""A stand-in for rclone (the commands that packages/duop-vfs-rclone uses) on the folders of $FAKE_ROOT, one per remote, and `S3`, a small object
storage over HTTP for the real one. The name of the remote is its mood: flat has no empty folders, twice has a name two times, ..."""

import json
import os
import shutil
import sys
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from xml.sax.saxutils import escape


def die(words: str, status: int = 1) -> None:
    print(f"2026/12/24 20:28:09 {words}", file=sys.stderr)
    sys.exit(status)


def place(address: str) -> tuple[str, Path]:
    remote, _, path = address.partition(":")
    root = Path(os.environ["FAKE_ROOT"]) / remote
    if not root.is_dir():
        die(f'Failed to create file system for "{address}": didn\'t find section in config file')
    return remote, root / path


def show(p: Path) -> dict:
    st = p.stat()
    return {"Path": p.name, "Name": p.name, "Size": -1 if p.is_dir() else st.st_size, "ModTime": time.strftime("%Y-%m-%dT%H:%M:%S.123456789+02:00", time.gmtime(st.st_mtime + 7200)), "IsDir": p.is_dir()}


def prune(p: Path) -> None:
    """what an object storage does by itself: a folder is only the names of its files"""
    while p.is_dir() and p.parent != Path(os.environ["FAKE_ROOT"]) and not any(p.iterdir()):
        p.rmdir()
        p = p.parent


def lsjson(mood: str, p: Path, stat: bool) -> None:
    if not p.exists():
        if mood == "flat":                                             # as the real one: no object, so it has to be a folder
            print('{"Path":"","Name":"","Size":-1,"ModTime":"2000-01-01T00:00:00Z","IsDir":true}' if stat else "[\n]")
            return
        die("Failed to lsjson: directory not found", 3)
    if stat:
        print(json.dumps(show(p)))
        return
    entries = [show(x) for x in sorted(p.iterdir()) if not x.is_symlink() and (x.is_dir() or "--dirs-only" not in sys.argv)]
    for x in p.iterdir():
        if x.is_symlink():
            print(f"2026/12/24 20:28:09 NOTICE: {x.name}: Can't follow symlink without -L/--copy-links", file=sys.stderr)
    if mood == "twice":
        entries += [e for e in entries if e["Name"] == "same"] + [{**show(p), "Name": "../up"}, {**show(p), "Name": "bad\ufffd"}]
    print("[\n" + ",\n".join(json.dumps(e) for e in entries) + "\n]")


def copyto(mood: str, src: Path, dst: Path) -> None:
    def say(msg: str, **more: object) -> None:
        print(json.dumps({"level": "info", "msg": msg, **more}), file=sys.stderr, flush=True)
    data = src.read_bytes()
    if mood == "full":
        print(json.dumps({"level": "error", "msg": "Attempt 1/3 failed"}), file=sys.stderr)
        die("Failed to copyto: no space left on device")
    if mood == "skips":
        return
    if mood == "slow":
        for i in range(1, 6):
            say("\nTransferred:", stats={"bytes": i * 1000})
            time.sleep(0.3)
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(data)
    shutil.copystat(src, dst)
    say("Copied (new) to: x")


def change(verb: str, mood: str, p: Path, to: Path | None) -> None:
    if not p.exists() and verb != "mkdir":
        die(f"Failed to {verb}: directory not found", 3)
    if verb == "mkdir":
        if mood != "flat":
            p.mkdir(parents=True, exist_ok=True)
    elif verb == "rmdir":
        if mood != "flat":
            p.rmdir()
    elif verb == "purge":
        shutil.rmtree(p)
    elif verb == "deletefile":
        p.unlink()
    elif to is not None:
        if verb == "moveto" and "--ignore-times" not in sys.argv and to.is_file() and (to.stat().st_size, int(to.stat().st_mtime)) == (p.stat().st_size, int(p.stat().st_mtime)):
            p.unlink()                                                 # as the real one: "unchanged"
            return
        os.replace(p, to) if verb == "moveto" else os.rename(p, to)
    if mood == "flat":
        prune(p if p.is_dir() else p.parent)


def fake_rclone() -> None:
    with open(os.environ["FAKE_LOG"], "a") as log:
        log.write(repr(sys.argv[1:]) + "\n")
    assert sys.argv[1] == "--ask-password=false" and os.getcwd() == "/" and "RCLONE_DRY_RUN" not in os.environ and "RCLONE_FILTER_FROM" not in os.environ
    verb, args = sys.argv[2], sys.argv[3:]
    names = [a for a in args if not a.startswith("--") and a not in ("-v", "500ms", "1")]
    if os.environ.get("FAKE_LOCKED"):
        die("Failed to load config file \"x\": unable to decrypt configuration and not allowed to ask for password")
    if verb == "version":
        print(f"rclone {os.environ.get('FAKE_VERSION', 'v1.68.2')}\n- os/type: linux")
    elif verb == "listremotes":
        print("\n".join(f"{d}:" for d in sorted(os.listdir(os.environ["FAKE_ROOT"]))))
    elif verb == "lsjson":
        lsjson(*place(names[0]), "--stat" in args)
    elif verb == "cat":
        mood, p = place(names[0])
        data = p.read_bytes() if p.is_file() else b"".join(x.read_bytes() for x in p.rglob("*") if x.is_file())
        sys.stdout.buffer.write(data[:-1] if mood == "cut" else data)
    elif verb == "copyto":
        mood, dst = place(names[1])
        copyto(mood, Path(names[0]), dst)
    else:
        mood, p = place(names[0])
        try:
            change(verb, mood, p, place(names[1])[1] if len(names) > 1 else None)
        except OSError as e:
            die(f"Failed to {verb}: {e.strerror}")


class S3(BaseHTTPRequestHandler):
    """objects by name, no signature is looked at"""
    objects: dict[str, tuple[bytes, dict]] = {}
    protocol_version = "HTTP/1.1"

    def log_message(self, *_: object) -> None:
        pass

    def answer(self, code: int, body: bytes = b"", **headers: str) -> None:
        self.send_response(code)
        for k, v in {"Content-Length": str(len(body)), **headers}.items():
            self.send_header(k.replace("_", "-"), v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def key(self) -> tuple[str, dict]:
        u = urllib.parse.urlsplit(self.path)
        return urllib.parse.unquote(u.path).lstrip("/"), dict(urllib.parse.parse_qsl(u.query, keep_blank_values=True))

    def do_GET(self) -> None:
        key, q = self.key()
        bucket, _, name = key.partition("/")
        if not key:
            self.answer(200, b"<ListAllMyBucketsResult><Buckets><Bucket><Name>b</Name><CreationDate>2024-01-01T00:00:00Z</CreationDate></Bucket></Buckets></ListAllMyBucketsResult>")
        elif not name:
            self.listing(bucket, q)
        elif key not in self.objects:
            self.answer(404, b"<Error><Code>NoSuchKey</Code></Error>")
        else:
            data, meta = self.objects[key]
            self.answer(200, data, ETag=f'"{len(data):x}"', Last_Modified="Mon, 01 Jan 2024 00:00:00 GMT", **meta)

    do_HEAD = do_GET

    def listing(self, bucket: str, q: dict) -> None:
        prefix, sep = f"{bucket}/{q.get('prefix', '')}", q.get("delimiter", "")
        keys, folders = [], set()
        for k in sorted(self.objects):
            if k.startswith(prefix):
                head, found, _ = k[len(prefix):].partition(sep) if sep else (k, "", "")
                folders.add(prefix[len(bucket) + 1:] + head + sep) if found else keys.append(k)
        coded = urllib.parse.quote if q.get("encoding-type") == "url" else escape
        body = "".join(f"<Contents><Key>{coded(k[len(bucket) + 1:])}</Key><LastModified>2024-01-01T00:00:00Z</LastModified><Size>{len(self.objects[k][0])}</Size></Contents>" for k in keys)
        body += "".join(f"<CommonPrefixes><Prefix>{coded(f)}</Prefix></CommonPrefixes>" for f in sorted(folders))
        self.answer(200, f"<ListBucketResult><IsTruncated>false</IsTruncated>{body}</ListBucketResult>".encode())

    def do_PUT(self) -> None:
        key, _ = self.key()
        data = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        meta = {k: v for k, v in self.headers.items() if k.lower().startswith("x-amz-meta-")}
        if source := self.headers.get("x-amz-copy-source"):
            self.objects[key] = self.objects[urllib.parse.unquote(source).lstrip("/")]
            self.answer(200, b"<CopyObjectResult><ETag>x</ETag></CopyObjectResult>")
            return
        if "/" in key:
            self.objects[key] = (data, meta)
        self.answer(200, ETag='"x"')

    def do_DELETE(self) -> None:
        self.objects.pop(self.key()[0], None)
        self.answer(204)

    def do_POST(self) -> None:
        """several at once"""
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.answer(501)


def serve_s3() -> ThreadingHTTPServer:
    S3.objects = {}
    return ThreadingHTTPServer(("127.0.0.1", 0), S3)
