#!/usr/bin/env python3
"""The animated demo of the README: replays a key script in ./duop on the tree of screenshot_svg.py and writes the frames as one
SVG with CSS animation, docs/media/demo.svg. No recorder is needed and the same binary gives the same file.

    python3 tools/demo_svg.py [--bin ./duop] [--out docs/media/demo.svg]
"""

import argparse
import copy
import io
import re
import shutil
import tarfile
import tempfile
from pathlib import Path

import screenshot_svg as S

RIGHT_PANE, ENTER, ESC, F3, INSERT, ALT_L = b"\t", b"\r", b"\x1b", b"\x1b[13~", b"\x1b[2~", b"\x1bl"
UP, END = b"\x1b[A", b"\x1b[F"

# (keys, seconds on the screen, what is shown)
SCRIPT = [
    (b"", 1.8, "Duop: two panes, one static file"),
    (S.DOWN, 0.4, "Duop: two panes, one static file"),
    (S.DOWN, 0.4, "Duop: two panes, one static file"),
    (S.DOWN * 4, 0.6, "Duop: two panes, one static file"),
    (S.F9, 2.0, "F9: preview of what is under the cursor"),
    (S.F9, 0.4, "F9: preview of what is under the cursor"),
    (UP * 4, 0.5, "Enter: into a folder"),
    (ENTER, 0.8, "Enter: into a folder"),
    (S.DOWN, 0.5, "Enter: into a folder"),
    (F3, 2.4, "F3: viewer with highlighting for 22 languages"),
    (ESC, 0.4, "F3: viewer with highlighting for 22 languages"),
    (RIGHT_PANE, 0.5, "Tab: the other pane"),
    (END, 0.5, "Enter: an archive opens like a folder"),
    (UP, 0.6, "Enter: an archive opens like a folder"),
    (ENTER, 0.8, "Enter: an archive opens like a folder"),
    (S.DOWN + ENTER, 2.0, "Enter: an archive opens like a folder"),
    (S.CTRL_K, 1.4, "Ctrl+K: every command by its name"),
    (b"theme", 1.2, "Ctrl+K: every command by its name"),
    (ESC, 0.4, "Ctrl+K: every command by its name"),
    (S.ALT_T, 1.0, "Alt+T: next theme"),
    (ALT_L, 1.8, "Alt+L: next language"),
]


def add_archive(demo: Path) -> None:
    path = demo / "media" / "site.tar.gz"
    with tarfile.open(path, "w:gz", compresslevel=9) as t:
        for name in ("site", "site/css"):
            info = tarfile.TarInfo(name)
            info.type, info.mtime, info.mode = tarfile.DIRTYPE, S.EPOCH, 0o755
            t.addfile(info)
        for name, size in (("site/index.html", 5120), ("site/css/main.css", 2048), ("site/README.md", 700), ("site/deploy.sh", 310)):
            info = tarfile.TarInfo(name)
            info.size, info.mtime, info.mode = size, S.EPOCH, 0o644
            t.addfile(info, io.BytesIO(b"x" * size))
    S.os.utime(path, (S.EPOCH, S.EPOCH))
    S.os.utime(path.parent, (S.EPOCH, S.EPOCH))


def record(binary: str, demo: Path) -> list:
    home = demo / "home"
    home.mkdir()
    env = {"HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config"), "XDG_STATE_HOME": str(home / ".state"),
           "DUOP_IMG_MODE": "blocks", "COLORTERM": "truecolor"}
    s = S.PtySession(binary, ["--lang", "en", str(demo / "project"), str(demo / "media")], cols=S.COLS, rows=S.ROWS, extra_env=env)
    frames = []
    try:
        s.drain(1.2)
        for keys, secs, text in SCRIPT:
            if keys:
                s.send(keys, 0.5)
                s.drain(0.3)
            frames.append((copy.deepcopy(s.vt), secs, text))
        return frames
    finally:
        s.send(ESC + ESC, 0.1)
        s.send(S.F10, 0.2)
        try:
            s.wait_exit(1.5)
        except Exception:  # noqa: BLE001 - never hang on a stuck child
            S.os.kill(s.pid, 9)


def animate(frames: list) -> str:
    total = sum(f[1] for f in frames)
    css, body, at, head = [], [], 0.0, ""
    for i, (vt, secs, text) in enumerate(frames):
        svg = S.to_svg(vt, "Duop demo")
        open_g = svg.index('<g transform')
        head = head or svg[:open_g]
        background = re.search(r'<rect width="100%"[^>]*/>', svg)[0]
        a, b = 100 * at / total, 100 * (at + secs) / total
        at += secs
        steps = f"0%{{visibility:hidden}}{a:.2f}%{{visibility:visible}}" if i else "0%{visibility:visible}"
        css.append(f"@keyframes k{i}{{{steps}{b:.2f}%{{visibility:{'hidden' if i + 1 < len(frames) else 'visible'}}}}}"
                   f"#f{i}{{visibility:{'hidden' if i else 'visible'};animation:k{i} {total:.1f}s step-end infinite}}")
        body.append(f'<g id="f{i}">{background}<text x="50%" y="20" text-anchor="middle" fill="#a9b1d6">{S.esc(text)}</text>'
                    + svg[open_g:].replace("</svg>", "").rstrip() + "</g>")
    dots = "".join(re.findall(r"<circle[^>]*/>", head))
    head = re.sub(r"<circle[^>]*/>", "", head)
    # who asked for less motion sees the first frame
    style = "<style>" + "".join(css) + "@media (prefers-reduced-motion:reduce){g{animation:none!important}}</style>"
    return head + style + "\n".join(body) + dots + "</svg>\n"


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--bin", default=str(S.ROOT / "duop"))
    ap.add_argument("--out", default=str(S.ROOT / "docs" / "media" / "demo.svg"))
    args = ap.parse_args()
    demo = Path(tempfile.gettempdir()) / "duop-demo"  # the path is in the pane headers
    shutil.rmtree(demo, ignore_errors=True)
    S.os.umask(0o022)
    demo.mkdir()
    try:
        S.build_demo(demo)
        add_archive(demo)
        frames = record(S.os.path.abspath(args.bin), demo)
    finally:
        shutil.rmtree(demo, ignore_errors=True)
    Path(args.out).write_text(animate(frames), encoding="utf-8")
    if S.os.environ.get("DUOP_SHOT_TXT"):
        Path(args.out + ".txt").write_text("\n\n".join(f"=== {t}\n{vt.full_text()}" for vt, _, t in frames), encoding="utf-8")
    print(args.out)


if __name__ == "__main__":
    main()
