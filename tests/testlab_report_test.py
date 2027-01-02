"""tools/testlab_report.py: what a phone of Firebase Test Lab showed of the game."""

import contextlib
import io
import json
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools import testlab_report as tool  # noqa: E402

DARK, LIGHT, BLACK = b"\x11\x11\x16\xff", b"\xf0\xf0\xf0\xff", b"\x00\x00\x00\xff"


def chunk(kind: bytes, body: bytes) -> bytes:
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))


def png(rows: list[bytes], filters=(0,), step: int = 4, depth: int = 8, split: bool = False) -> bytes:
    """A PNG written from the standard and not from the reader: each filter applied byte by byte."""
    colour = {1: 0, 2: 4, 3: 2, 4: 6}[step]
    raw, above = b"", bytes(len(rows[0]))
    for y, row in enumerate(rows):
        kind = filters[y % len(filters)]
        out = bytearray()
        for x, value in enumerate(row):
            a = row[x - step] if x >= step else 0
            b = above[x]
            c = above[x - step] if x >= step else 0
            near = sorted((abs(a + b - c - v), order, v) for order, v in enumerate((a, b, c)))[0][2]
            out.append((value - (0, a, b, (a + b) // 2, near)[kind]) & 255)
        raw += bytes([kind]) + out
        above = row
    data = zlib.compress(raw)
    parts = [data[:9], data[9:]] if split else [data]
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]) // step, len(rows), depth, colour, 0, 0, 0))
            + b"".join(chunk(b"IDAT", part) for part in parts) + chunk(b"IEND", b""))


def screen(width=80, height=45, things=((10, 10, 20, 12, LIGHT),), bars=8) -> list[bytes]:
    """A letterboxed screen of one colour, with boxes on it."""
    rows = []
    for y in range(height):
        row = [BLACK if x < bars or x >= width - bars else DARK for x in range(width)]
        for left, top, wide, tall, colour in things:
            if top <= y < top + tall:
                row[left:left + wide] = [colour] * wide
        rows.append(b"".join(row))
    return rows


GOOD = [
    (6293, "I", "raylib  ", "Initializing raylib 6.2"),
    (6293, "I", "raylib  ", "    > Renderer: Adreno (TM) 830"),
    (6293, "I", "raylib  ", "    > Display size: 80 x 45"),
    (2291, "I", "ActivityManager", "Start proc 32584:com.other/u0a227"),
    (6293, "W", "raylib  ", "FILEIO: [save.json] Failed to open file"),
    (6293, "I", "raylib  ", "RAY_TEST_BOOT_OK assets_failed=0 assets_requested=3 testFrames=0 vsync=1"),
]
ACTIONS = {"events": [{"sourceScreenId": "0", "destinationScreenId": "1", "launch": {}},
                      {"sourceScreenId": "1", "destinationScreenId": "1", "wait": {}},
                      {"sourceScreenId": "1", "destinationScreenId": "4", "wait": {}}]}


class PngTest(unittest.TestCase):
    def test_every_filter_gives_the_rows_back(self):
        rows = [bytes((x * 7 + y * 31 + (x * y) % 251) & 255 for x in range(4 * 13)) for y in range(17)]
        for filters in ((0,), (1,), (2,), (3,), (4,), (4, 1, 3, 0, 2)):
            for step in (1, 2, 4):
                with self.subTest(filters=filters, step=step):
                    self.assertEqual(tool.rows_of(png(rows, filters, step, split=True)), (rows, step))
        three = [row[:39] for row in rows]
        self.assertEqual(tool.rows_of(png(three, (4, 3), 3)), (three, 3))

    def test_what_is_no_picture_of_a_phone_is_said(self):
        for bad, said in ((b"GIF89a", "not a PNG"), (png([DARK], depth=16), "of a kind no phone takes")):
            with self.assertRaisesRegex(ValueError, said):
                tool.rows_of(bad)

    def test_a_screen_with_nothing_on_it_has_no_detail(self):
        self.assertEqual(tool.detail(png([DARK * 80] * 45)), 0)
        self.assertEqual(tool.detail(png(screen(things=()))), 0, "the bars of a letterbox are nothing")
        self.assertEqual(tool.detail(png([BLACK * 80] * 5 + [DARK * 80] * 35 + [BLACK * 80] * 5)), 0)

    def test_two_paddles_and_a_ball_are_something(self):
        game = screen(800, 450, ((20, 200, 12, 80, LIGHT), (768, 160, 12, 80, LIGHT), (400, 220, 12, 12, LIGHT)))
        self.assertGreater(tool.detail(png(game, (1, 2))), tool.DETAIL * 5)


class Results(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.results, self.out = Path(folder.name) / "pa1q-36-en-portrait", Path(folder.name) / "out"
        (self.results / "artifacts" / "output").mkdir(parents=True)
        self.log(GOOD)
        (self.results / "actions.json").write_text(json.dumps(ACTIONS))
        (self.results / "video.mp4").write_bytes(b"a video")
        for number, rows in ((0, [LIGHT * 45] * 80), (1, screen()), (4, screen(things=()))):
            (self.results / "artifacts" / f"{number}.png").write_bytes(png(rows))
        (self.results / "artifacts" / "output" / "sitemap.png").write_bytes(b"theirs")

    def log(self, lines) -> None:
        text = "--------- beginning of main\n" + "".join(
            f"12-27 09:13:41.{n:03d}  {pid}  6300 {level} {tag}: {said}\n"
            for n, (pid, level, tag, said) in enumerate(lines))
        (self.results / "logcat").write_text(text)

    def report(self, *argv: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = tool.main([str(self.results), str(self.out), "--device", "Samsung Galaxy S25, API 36", *argv])
        return code, out.getvalue()

    def files(self) -> list[str]:
        return sorted(str(p.relative_to(self.out)) for p in self.out.rglob("*") if p.is_file())

    def replaced(self, old: str, new: str) -> None:
        self.log([(pid, level, tag, said.replace(old, new)) for pid, level, tag, said in GOOD])


class ReportTest(Results):
    def test_a_game_that_is_right(self):
        self.out.mkdir()
        (self.out / "of-another-run.png").write_bytes(b"old")
        code, said = self.report()
        self.assertEqual(code, 0, said)
        self.assertTrue(said.startswith("# Passed: the game on Samsung Galaxy S25, API 36\n"), said)
        self.assertIn("| GPU | Adreno (TM) 830 |\n", said)
        self.assertIn("| Files | 3 of 3 loaded |\n", said)
        # The screen before the game was started is Test Lab's, and so is its map.
        self.assertEqual(self.files(), ["README.md", "game.log", "picture-1.png", "picture-2.png",
                                        "raw/logcat.txt", "report.html", "video.mp4"])
        self.assertEqual((self.out / "picture-1.png").read_bytes(), (self.results / "artifacts/1.png").read_bytes())

    def test_the_game_s_log_is_the_game_s_alone(self):
        self.report()
        log = (self.out / "game.log").read_text()
        self.assertEqual(len(log.splitlines()), 5)
        self.assertNotIn("com.other", log)
        self.assertIn("09:13:41.004 W FILEIO: [save.json] Failed to open file\n", log)
        self.assertIn("com.other", (self.out / "raw/logcat.txt").read_text())
        readme = (self.out / "README.md").read_text()
        self.assertIn("## What the game warned of\n\n```text\nFILEIO: [save.json] Failed to open file\n```", readme)
        self.assertIn("![picture-1.png](picture-1.png)", readme)
        self.assertIn("- `raw/logcat.txt`", readme)

    def test_the_page_is_one_file_with_all_of_it(self):
        self.replaced("save.json", "<script>")
        self.report("--note", "Not on the phone & why")
        page = (self.out / "report.html").read_text()
        self.assertEqual(page.count("data:image/png;base64,"), 2)
        self.assertEqual(page.count("data:video/mp4;base64,"), 1)
        self.assertIn("Not on the phone &amp; why", page)
        self.assertNotIn("<script>", page)
        self.assertNotIn("http", page)


class ProblemsTest(Results):
    def failed(self, *said: str, argv=()) -> None:
        code, out = self.report(*argv)
        self.assertEqual(code, 1, out)
        self.assertTrue(out.startswith("# FAILED: "), out)
        self.assertEqual([line for line in out.splitlines() if line.startswith("- **")],
                         [f"- **{line}**" for line in said])

    def test_a_file_that_did_not_load(self):
        # What the first two real phones said, and Test Lab passed.
        self.replaced("assets_failed=0", "assets_failed=2")
        self.failed("2 of the 3 files the game asked for did not load")
        self.log([*GOOD[:-1], (6293, "I", "raylib  ", GOOD[-1][3].replace("failed=0", "failed=2")),
                  (6293, "W", "raylib  ", "ASSETS: 'maps/a b.ldtk' is not in resources/")])
        self.failed("2 of the 3 files the game asked for did not load: maps/a b.ldtk was not found")

    def test_a_game_that_uses_too_much_stack(self):
        line = (6293, "E", "raylib  ", "RAY_TEST_STACK_FAIL used=300000 limit=262144: a function keeps")
        self.log([*GOOD, line])
        self.failed("the game used 300000 bytes of stack, over its limit of 262144")
        self.log([*GOOD, (6293, "I", "raylib  ", "RAY_TEST_STACK_OK used=34816 limit=262144")])
        code, out = self.report()
        self.assertEqual(code, 0, out)
        self.assertIn("34 KB used, of the 256 KB it may", out)

    def test_a_game_that_draws_nothing(self):
        (self.results / "artifacts/1.png").write_bytes(png(screen(things=())))
        self.failed("the game draws nothing: its pictures are of one colour")

    def test_a_picture_cut_short_is_no_traceback(self):
        whole = (self.results / "artifacts/1.png").read_bytes()
        (self.results / "artifacts/1.png").write_bytes(whole[:60])
        code, out = self.report()
        self.assertEqual(code, 1, out)
        self.assertIn("- **1.png, a picture of the game, cannot be read: ", out)

    def test_no_picture_at_all(self):
        (self.results / "actions.json").unlink()
        self.failed("Test Lab kept no picture of the game")

    def test_a_game_that_never_started(self):
        self.log(GOOD[:-1])
        self.failed("the game never got to its first frame: its log has no word of it")
        self.log([*GOOD[:-1], (6293, "E", "raylib  ", "RAY_TEST_BOOT_FAIL no window")])
        self.failed("the game had no window to draw in (RAY_TEST_BOOT_FAIL)")
        (self.results / "logcat").unlink()
        self.failed("the game said nothing in the phone's log")

    def test_a_game_that_closed_says_why_and_not_why_another_did(self):
        self.log([*GOOD,
                  (777, "E", "AndroidRuntime", "FATAL EXCEPTION: another program's"),
                  (6293, "F", "libc    ", "Fatal signal 11 (SIGSEGV), code 1 in tid 6300, pid 6293 (raytest)"),
                  (9001, "F", "DEBUG   ", "pid: 777, tid: 777, name: other  >>> com.other <<<"),
                  (2291, "I", "ActivityManager", "between the two"),
                  (9002, "F", "DEBUG   ", "pid: 6293, tid: 6300, name: raytest  >>> com.example.raytest <<<"),
                  (9002, "F", "DEBUG   ", "      #00 pc 0001  libraytest.so (update()+8)")])
        self.failed("the game closed by itself: crash.log says why", argv=("--crashed",))
        self.assertEqual((self.out / "crash.log").read_text().splitlines(), [
            "Fatal signal 11 (SIGSEGV), code 1 in tid 6300, pid 6293 (raytest)",
            "pid: 6293, tid: 6300, name: raytest  >>> com.example.raytest <<<",
            "      #00 pc 0001  libraytest.so (update()+8)"])
        self.assertIn("## Why it closed", (self.out / "README.md").read_text())

    def test_one_that_closed_before_it_said_a_word(self):
        self.log([(6293, "E", "AndroidRuntime", "FATAL EXCEPTION: main"),
                  (6293, "E", "AndroidRuntime", "java.lang.UnsatisfiedLinkError: libraytest.so")])
        self.failed("the game closed by itself: crash.log says why", "the game said nothing in the phone's log",
                    argv=("--crashed",))
        self.assertIn("UnsatisfiedLinkError", (self.out / "crash.log").read_text())

    def test_a_folder_that_is_not_there(self):
        with contextlib.redirect_stderr(io.StringIO()) as said:
            self.assertEqual(tool.main([str(self.results / "none"), str(self.out), "--device", "x"]), 2)
        self.assertIn("is not a folder", said.getvalue())


if __name__ == "__main__":
    unittest.main()
