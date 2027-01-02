#!/usr/bin/env python3
"""What a device of Firebase Test Lab showed of the game, looked at and put where it can be read.

    python3 tools/testlab_report.py RESULTS OUT --device "Samsung Galaxy S25, API 36" [--crashed] [--note TEXT]

Test Lab says "Passed" of a game that started and did not close. One whose pictures never loaded
passes, and so does one that draws nothing: the first game it ran on a real phone had lost every
file of its resources/, and passed. So the game's own log is read here, and its pictures.

RESULTS is one device's folder, as Test Lab leaves it in its bucket: `logcat`, a log of the whole
phone, tens of thousands of lines; `artifacts/N.png`; `video.mp4`; `actions.json`. OUT is made anew:

    README.md        what is wrong, first; what the device is; what the game warned of
    picture-1.png    what was on the screen, in order, since the game was started
    video.mp4
    game.log         what the game said, and nothing else
    crash.log        why it closed, when it did
    raw/logcat.txt   the phone's whole log
    report.html      all of it but that one, in one file a browser opens

Exit: 0 nothing is wrong, 1 something is, 2 a usage error.
"""

from __future__ import annotations

import argparse
import base64
import html
import itertools
import json
import re
import shutil
import struct
import sys
import zlib
from collections import Counter
from pathlib import Path
from typing import NamedTuple

LINE = re.compile(r"^\d\d-\d\d (\d\d:\d\d:\d\d\.\d+)\s+(\d+)\s+(\d+) ([VDIWEFA]) (.*?)\s*: (.*)$")
FACTS = {"GPU": "    > Renderer: ", "OpenGL": "    > Version:  ", "Screen": "    > Display size: "}
# The least of a picture that is something: a small game's two paddles and a ball are 0.6 %.
DETAIL = 0.001


class Line(NamedTuple):
    time: str
    pid: str
    level: str
    tag: str
    text: str


def lines_of(logcat: str) -> list[Line]:
    found = (LINE.match(raw) for raw in logcat.splitlines())
    return [Line(m[1], m[2], m[4], m[5], m[6]) for m in found if m]


def crash_of(lines: list[Line], pid: str | None) -> list[str]:
    """Why the game closed: Java's exception, the signal, and the system's account of it."""
    ours = [line for line in lines if pid is None or line.pid == pid]
    out = [line.text for line in ours if line.tag == "AndroidRuntime" and line.level == "E"]
    out += [line.text for line in ours if line.tag == "libc" and line.level == "F"]
    # The backtrace is written by a process of its own, which names the one that died.
    for _, group in itertools.groupby((line for line in lines if line.tag == "DEBUG"), key=lambda line: line.pid):
        block = [line.text for line in group]
        if pid is None or any(re.match(rf"pid: {pid}\b", text) for text in block):
            out += block
    return out


def screens(actions: str) -> list[str]:
    """The numbers of the pictures taken since the game was started, in order. The one before
    it is a screen of Test Lab's own, with the phone's details."""
    out: list[str] = []
    started = False
    for event in json.loads(actions).get("events", []):
        started = started or "launch" in event
        if started and event.get("destinationScreenId") is not None:
            out.append(str(event["destinationScreenId"]))
    return list(dict.fromkeys(out))


def _added(line: bytes, above: bytes) -> bytes:
    """Each byte of one and of the other, added without carrying: one big number a row."""
    low, high = (int.from_bytes(bytes([b]) * len(line), "big") for b in (0x7F, 0x80))
    a, b = int.from_bytes(line, "big"), int.from_bytes(above, "big")
    return (((a & low) + (b & low)) ^ ((a ^ b) & high)).to_bytes(len(line), "big")


def _paeth(left: int, up: int, corner: int) -> int:
    guess = left + up - corner
    near = (abs(guess - left), abs(guess - up), abs(guess - corner))
    return left if near[0] <= near[1] and near[0] <= near[2] else up if near[1] <= near[2] else corner


def rows_of(png: bytes) -> tuple[list[bytes], int]:
    """The rows of a PNG as a phone takes one, 8 bits a channel, and how many bytes a pixel is."""
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("it is not a PNG")
    at, data, header = 8, b"", None
    while at + 8 <= len(png):
        size, kind = struct.unpack(">I4s", png[at:at + 8])
        body = png[at + 8:at + 8 + size]
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        data += body if kind == b"IDAT" else b""
        at += 12 + size
    if header is None or header[2] != 8 or header[3] not in (0, 2, 4, 6) or header[6]:
        raise ValueError("it is a PNG of a kind no phone takes")
    width, height, step = header[0], header[1], {0: 1, 2: 3, 4: 2, 6: 4}[header[3]]
    raw, stride = zlib.decompress(data), width * step
    rows: list[bytes] = []
    above = bytes(stride)
    for y in range(height):
        kind, row = raw[y * (stride + 1)], raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)]
        if kind == 1:
            sums = bytearray(stride)
            for channel in range(step):
                sums[channel::step] = bytes(v & 255 for v in itertools.accumulate(row[channel::step]))
            row = bytes(sums)
        elif kind == 2:
            row = _added(row, above)
        elif kind in (3, 4):
            full = bytearray(step) + bytearray(row)
            before = bytes(step) + above
            for x in range(step, stride + step):
                left, up = full[x - step], before[x]
                full[x] = (full[x] + ((left + up) >> 1 if kind == 3 else _paeth(left, up, before[x - step]))) & 255
            row = bytes(full[step:])
        rows.append(row)
        above = row
    return rows, step


def detail(png: bytes) -> float:
    """How much of a picture is something: neither the colour its row is of, nor what most rows have
    in that place. A screen of one colour has none, and nor has one with the bars of a letterbox."""
    rows, step = rows_of(png)
    typical = Counter(rows).most_common(1)[0][0]
    usual = [typical[x:x + step] for x in range(0, len(typical), step)]
    some = 0
    for row, count in Counter(rows).items():
        if row == typical:
            continue
        pixels = [row[x:x + step] for x in range(0, len(row), step)]
        main = Counter(pixels).most_common(1)[0][0]
        some += count * sum(p not in (main, u) for p, u in zip(pixels, usual))
    return some / (len(rows) * len(usual))


class Seen(NamedTuple):
    problems: list[str]
    facts: dict[str, str]
    warnings: list[str]
    game: list[str]
    crash: list[str]
    pictures: list[Path]


def look(results: Path, crashed: bool) -> Seen:
    logcat = results / "logcat"
    lines = lines_of(logcat.read_text(encoding="utf-8", errors="replace")) if logcat.is_file() else []
    ours = [line for line in lines if line.tag == "raylib"]
    said = "\n".join(line.text for line in ours)
    problems = ["the game closed by itself: crash.log says why"] if crashed else []

    whole = "RAY_TEST_BOOT_OK assets_failed=0 " in said
    boot = re.search(r"^RAY_TEST_\w+ assets_failed=(\d+) assets_requested=(\d+)", said, re.M)
    if not ours:
        problems.append("the game said nothing in the phone's log")
    elif "RAY_TEST_BOOT_FAIL" in said:
        problems.append("the game had no window to draw in (RAY_TEST_BOOT_FAIL)")
    elif not boot:
        problems.append("the game never got to its first frame: its log has no word of it")
    elif not whole:
        name = re.search(r"^ASSETS: '(.*)' is not in ", said, re.M)
        problems.append(f"{boot[1]} of the {boot[2]} files the game asked for did not load"
                        + (f": {name[1]} was not found" if name else ""))
    if stack := re.search(r"^RAY_TEST_STACK_FAIL used=(\d+) limit=(\d+)", said, re.M):
        problems.append(f"the game used {stack[1]} bytes of stack, over its limit of {stack[2]}")

    actions = results / "actions.json"
    numbers = screens(actions.read_text(encoding="utf-8")) if actions.is_file() else []
    pictures = [path for number in numbers if (path := results / "artifacts" / f"{number}.png").is_file()]
    drawn = []
    for path in pictures:
        try:
            drawn.append(detail(path.read_bytes()) >= DETAIL)
        except (ValueError, IndexError, struct.error, zlib.error) as error:
            problems.append(f"{path.name}, a picture of the game, cannot be read: {error}")
    if not pictures:
        problems.append("Test Lab kept no picture of the game")
    elif drawn and not any(drawn):
        problems.append("the game draws nothing: its pictures are of one colour")

    facts = {name: line.text.removeprefix(mark).strip()
             for name, mark in FACTS.items() for line in ours if line.text.startswith(mark)}
    if stack := re.search(r"^RAY_TEST_STACK_\w+ used=(\d+) limit=(\d+)", said, re.M):
        facts["Stack"] = f"{int(stack[1]) // 1024} KB used, of the {int(stack[2]) // 1024} KB it may"
    if boot:
        facts["Files"] = f"{int(boot[2]) - int(boot[1])} of {boot[2]} loaded"
    return Seen(problems, facts, [line.text for line in ours if line.level in "WEF"],
                [f"{line.time} {line.level} {line.text}" for line in ours],
                crash_of(lines, ours[0].pid if ours else None), pictures)


def summary(seen: Seen, device: str, note: str) -> str:
    """The first page of it, in Markdown: what CI shows, and the top of README.md."""
    out = [f"# {'FAILED' if seen.problems else 'Passed'}: the game on {device}", ""]
    out += [f"- **{problem}**" for problem in seen.problems] or ["It started, loaded its files and drew."]
    out += ["", note] if note else []
    out += ["", "| | |", "|---|---|", *(f"| {name} | {value} |" for name, value in seen.facts.items())]
    return "\n".join(out) + "\n"


def readme(seen: Seen, top: str, files: list[str]) -> str:
    out = [top]
    out += ["## On the screen, in order\n", *(f"![{name}]({name})\n" for name in files if name.endswith(".png"))]
    if seen.crash:
        out += ["## Why it closed\n", "```text", *seen.crash[:40], "```\n"]
    if seen.warnings:
        out += ["## What the game warned of\n", "```text", *seen.warnings[:40], "```\n"]
    out += ["## Beside this file\n", *(f"- `{name}`" for name in files)]
    return "\n".join(out) + "\n"


STYLE = """body{font:16px/1.5 system-ui,sans-serif;max-width:70rem;margin:2rem auto;padding:0 1rem;color:#1c1c22;background:#fff}
h1.bad{color:#b3261e}h1.good{color:#1b6e3c}img,video{max-width:100%;border:1px solid #8886;border-radius:6px;margin:.4rem 0}
td{padding:.2rem 1rem .2rem 0}pre{overflow:auto;background:#8881;padding:1rem;border-radius:6px;font-size:13px}
@media(prefers-color-scheme:dark){body{color:#e6e6ea;background:#16161a}h1.bad{color:#ff8a80}h1.good{color:#7ddb9b}}"""


def page(seen: Seen, out: Path, device: str, note: str) -> str:
    """The same in one file, with the pictures and the video in it."""
    def inside(path: Path, kind: str) -> str:
        return f"data:{kind};base64,{base64.b64encode(path.read_bytes()).decode()}"

    def text(title: str, lines: list[str]) -> list[str]:
        return [f"<h2>{title}</h2>", f"<pre>{html.escape(chr(10).join(lines))}</pre>"] if lines else []

    title = f"{'FAILED' if seen.problems else 'Passed'}: the game on {device}"
    body = [f"<h1 class={'bad' if seen.problems else 'good'}>{html.escape(title)}</h1>"]
    body += ["<ul>", *(f"<li>{html.escape(p)}</li>" for p in seen.problems), "</ul>"] if seen.problems else []
    body += [f"<p>{html.escape(note)}</p>"] if note else []
    body += ["<table>", *(f"<tr><td>{n}</td><td>{html.escape(v)}</td></tr>" for n, v in seen.facts.items()), "</table>"]
    body += ["<h2>On the screen, in order</h2>"]
    body += [f'<img src="{inside(p, "image/png")}" alt="{p.name}">' for p in sorted(out.glob("picture-*.png"))]
    if (out / "video.mp4").is_file():
        body += ["<h2>The video</h2>", f'<video controls src="{inside(out / "video.mp4", "video/mp4")}"></video>']
    body += text("Why it closed", seen.crash) + text("What the game warned of", seen.warnings)
    body += text("All the game said", seen.game)
    return (f'<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width">'
            f"<title>{html.escape(title)}</title><style>{STYLE}</style>\n" + "\n".join(body) + "\n</html>\n")


def write(seen: Seen, results: Path, out: Path, device: str, note: str) -> str:
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    for number, picture in enumerate(seen.pictures, 1):
        shutil.copyfile(picture, out / f"picture-{number}.png")
    (out / "raw").mkdir()
    for name, new in (("video.mp4", "video.mp4"), ("logcat", "raw/logcat.txt")):
        if (results / name).is_file():
            shutil.copyfile(results / name, out / new)
    for name, lines in (("game.log", seen.game), ("crash.log", seen.crash)):
        if lines:
            (out / name).write_text("\n".join(lines) + "\n", encoding="utf-8")
    (out / "report.html").write_text(page(seen, out, device, note), encoding="utf-8")
    top = summary(seen, device, note)
    (out / "README.md").write_text(readme(seen, top, sorted(str(p.relative_to(out)) for p in out.rglob("*") if p.is_file())), encoding="utf-8")
    return top


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(prog="testlab_report.py", description="One device's results, looked at.")
    parser.add_argument("results", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--device", required=True, help="what it ran on, as a person says it")
    parser.add_argument("--crashed", action="store_true", help="Test Lab says that the game closed")
    parser.add_argument("--note", default="", help="a sentence for the top of the report")
    args = parser.parse_args(argv)
    if not args.results.is_dir():
        print(f"testlab_report: {args.results} is not a folder", file=sys.stderr)
        return 2
    seen = look(args.results, args.crashed)
    print(write(seen, args.results, args.out, args.device, args.note), end="")
    return 1 if seen.problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
