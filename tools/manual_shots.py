#!/usr/bin/env python3
"""The pictures of the manuals: runs ./duop on a small tree of everyday files, in Ukrainian and in English, replays the examples of
docs/USER_GUIDE.md and docs/MANUAL.en.md and writes docs/media/manual/<language>-<scene>.svg. The same binary gives the same pictures.

    python3 tools/manual_shots.py [--bin ./duop] [--out docs/media/manual] [--only copy,search]     (DUOP_SHOT_TXT=1: the text beside each)
"""

import argparse
import copy
import os
import shutil
import tempfile
from pathlib import Path

import screenshot_svg as S

ENTER, ESC, SPACE, TAB, DOWN, LEFT, RIGHT = b"\r", b"\x1b", b" ", b"\t", b"\x1b[B", b"\x1b[D", b"\x1b[C"
F3, F4, F5, F10, HOME, END, CTRL_F = b"\x1b[13~", b"\x1b[14~", b"\x1b[15~", b"\x1b[21~", b"\x1b[H", b"\x1b[F", b"\x06"
ALT_B, ALT_D, ALT_Y, ALT_F5 = b"\x1bb", b"\x1bd", b"\x1by", b"\x1b[15;3~"

NAMES = {
    "uk": {"docs": "Документи", "disk": "Флешка", "report": "звіт.txt", "plan": "план.md", "budget": "бюджет.csv", "photos": "Фото", "notes": "нотатки.txt",
           "contract": "договір", "photo": "Карпати", "word": "бюджет", "find": "звіт", "film": "фільм.mkv", "filter": "error|помилка",
           "text": "Звіт за грудень\n\nБюджет проєкту: 12 000 грн.\nВитрачено: 9 450 грн.\n", "other": "Звіт за листопад\n\nБюджет: 10 000 грн.\n"},
    "en": {"docs": "Documents", "disk": "Stick", "report": "report.txt", "plan": "plan.md", "budget": "budget.csv", "photos": "Photos", "notes": "notes.txt",
           "contract": "contract", "photo": "Carpathians", "word": "budget", "find": "report", "film": "film.mkv", "filter": "error|failed",
           "text": "Report for December\n\nProject budget: 12 000.\nSpent: 9 450.\n", "other": "Report for November\n\nBudget: 10 000.\n"},
}
LOG = "".join(f"2026-12-24 10:{m:02}:07 {level} {text}\n" for m, level, text in (
    (1, "INFO", "server started on port 8080"), (2, "INFO", "GET /index.html 200"), (3, "WARN", "slow answer: 1204 ms"),
    (4, "ERROR", "cannot connect to the database"), (5, "INFO", "GET /style.css 200"), (6, "INFO", "retry in 5 s"),
    (7, "ERROR", "connection timed out"), (8, "INFO", "connected"), (9, "INFO", "GET /index.html 200")))


def build(base: Path, n: dict) -> None:
    docs, disk = base / n["docs"], base / n["disk"]
    files = {
        docs / n["report"]: n["text"], docs / n["plan"]: f"# {n['plan']}\n\n- {n['report']}\n- {n['budget']}\n", docs / n["budget"]: "a;12000\nb;9450\n" * 40,
        docs / n["notes"]: f"{n['word']}?\n" * 3, docs / "server.log": LOG, docs / "2026" / (n["contract"] + "-1.txt"): f"{n['word']} 1\n", docs / "2026" / (n["contract"] + "-2.txt"): "-\n",
        disk / n["report"]: n["other"],
    }
    files.update({docs / n["photos"] / f"IMG_{i}.jpg": "x" * (90000 + i * 7) for i in range(4101, 4106)})
    for path, text in files.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    (disk / n["photos"]).mkdir()
    for top, dirs, names in os.walk(base):
        for name in dirs + names:
            path = Path(top, name)
            os.utime(path, (S.EPOCH, S.EPOCH) if path != disk / n["report"] else (S.EPOCH - 2592000,) * 2)


def scenes(n: dict) -> dict:
    """scene -> [(keys, seconds)]; the left pane starts on "..", folders come first"""
    def text(s: str) -> list:
        return [(s.encode(), 0.4)]
    mark = [(DOWN * 3, 0.3), (SPACE, 0.2), (SPACE, 0.3)]
    return {
        "main": [(DOWN * 3, 0.4)],
        "copy": [*mark, (F5, 0.6)],
        "search": [(CTRL_F, 0.5), *text("*.txt"), (TAB, 0.2), *text(n["word"])],
        "found": [(CTRL_F, 0.5), *text("*.txt"), (TAB, 0.2), *text(n["word"]), (ENTER, 1.2)],
        "rename": [(HOME + DOWN * 2, 0.3), (ENTER, 0.6), (b"*", 0.3), (ALT_B, 0.6), *text(n["photo"] + "-{n}.{ext}")],
        "log": [(b"/", 0.3), *text("server"), (ENTER, 0.4), (HOME + DOWN, 0.3), (F3, 0.6), (b"/", 0.3), *text(n["filter"])],
        "pack": [*mark, (ALT_F5, 0.6)],
        "sync": [(ALT_Y, 1.2)],
        "editor": [(b"/", 0.3), *text(n["find"]), (ENTER, 0.4), (HOME + DOWN, 0.3), (F4, 0.8)],
        "disk": [(ALT_D, 1.5)],
        "conflict": [(b"/", 0.3), *text(n["find"]), (ENTER, 0.4), (HOME + DOWN, 0.3), (F5, 0.6), (ENTER, 1.0)],
        "quit": [(b"/", 0.3), *text("mkv"), (ENTER, 0.4), (HOME + DOWN, 0.3), (F5, 0.6), (ENTER, 0.8), (ESC, 0.5), (F10, 0.5)],
    }


def capture(binary: str, base: Path, lang: str, keys: list):
    n = NAMES[lang]
    home = base / "home"
    home.mkdir()
    env = {"HOME": str(home), "XDG_CONFIG_HOME": str(home / ".config"), "XDG_STATE_HOME": str(home / ".state"), "DUOP_IMG_MODE": "blocks",
           "COLORTERM": "truecolor", "EDITOR": ""}
    s = S.PtySession(binary, ["--lang", lang, str(base / n["docs"]), str(base / n["disk"])], cols=S.COLS, rows=S.ROWS, extra_env=env)
    try:
        s.drain(1.0)
        for seq, wait in keys:
            s.send(seq, wait)
            s.drain(0.2)
        s.drain(0.4)
        return copy.deepcopy(s.vt)
    finally:
        os.kill(s.pid, 9)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--bin", default=str(S.ROOT / "duop"))
    ap.add_argument("--out", default=str(S.ROOT / "docs" / "media" / "manual"))
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    S.ROWS = 24
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    base = Path(tempfile.gettempdir()) / "duop-manual"       # a fixed path: it is on the screen
    for lang, n in NAMES.items():
        for scene, keys in scenes(n).items():
            if args.only and scene not in args.only.split(","):
                continue
            shutil.rmtree(base, ignore_errors=True)
            build(base, n)
            if scene == "quit":                                       # a copy that never ends: nobody writes into the pipe
                os.mkfifo(base / n["docs"] / n["film"])
                os.utime(base / n["docs"] / n["film"], (S.EPOCH, S.EPOCH))
            vt = capture(os.path.abspath(args.bin), base, lang, keys)
            path = out / f"{lang}-{scene}.svg"
            path.write_text(S.to_svg(vt, f"Duop — {scene}"), encoding="utf-8")
            if os.environ.get("DUOP_SHOT_TXT"):
                path.with_suffix(".txt").write_text(vt.full_text() + "\n", encoding="utf-8")
            print(path)
    shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    main()
