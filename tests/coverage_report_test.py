"""Tests for tools/coverage_report.py and the probe of tools/coverage_check.sh.

Run with:  python3 -m unittest discover -s tests -p coverage_report_test.py

Every FAIL the report can say is made to happen here, on a tree built in a
temporary folder: a src/rmp file, an LCOV export and one of decisions written by
hand, the floor file, the list of untested functions and a public header that
clang reads. What the two exports look like is asked of clang itself, once.
Each test asks for the exact sentence and the exit status, and the passing
fixture is the same tree with nothing wrong in it -- so a gate that also
failed the good tree would be caught as surely as one that passed the bad.

The functions half needs clang++ and llvm-cxxfilt. Without them those tests
skip, unless RMP_REQUIRE_CLANG=1 or this is the build image, which has both:
there a skip would be a gate's tests that proved nothing.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))
import coverage_report as report  # noqa: E402

IN_BUILD_IMAGE = Path("/etc/rmp-image-build.json").is_file()
NOWHERE = Path("/nonexistent/rmp-image-build.json")


def tools_or_skip(case: unittest.TestCase):
    missing = [t for t in ("clang++", "llvm-cxxfilt") if shutil.which(t) is None]
    if missing:
        if IN_BUILD_IMAGE or os.environ.get("RMP_REQUIRE_CLANG") == "1":
            case.fail(f"{' and '.join(missing)} missing, and the image has them")
        case.skipTest(f"no {' or '.join(missing)}: the report cannot read the headers")


# One public header: what is public, and each thing that is not.
HEADER = """\
#pragma once
namespace rmp {
int called(int x);
int never(int x);
struct Box {
    Box();
    int get() const;
    void set(int v);
    Box(const Box &) = default;
    void gone() = delete;
  private:
    int hidden();
    int _v = 0;
};
template <class T> T twice(T v) { return v + v; }
namespace detail {
int internal();
}
} // namespace rmp
"""

# Called (count > 0) unless the test says otherwise. The constructor is the
# C2 symbol -- the one clang emits a body for -- and the header's AST names C1.
CALLS = {
    "_ZN3rmp6calledEi": 3,
    "_ZN3rmp5neverEi": 0,
    "_ZN3rmp3BoxC2Ev": 1,
    "_ZNK3rmp3Box3getEv": 2,
    "_ZN3rmp3Box3setEi": 1,
    "_ZN3rmp5twiceIiEET_S1_": 4,
    "_ZN3rmp6detail8internalEv": 0,
}
API = {"rmp::called(int)", "rmp::never(int)", "rmp::Box::Box()", "rmp::Box::get() const",
       "rmp::Box::set(int)", "rmp::twice [template]"}

SOURCE = "int f(int x) {\n    return x;\n}\n" * 10  # 30 lines, all "code"


class Tree:
    """A tree for the report: src/rmp/, include/rmp/api.h, the two lists."""

    def __init__(self, root: Path):
        self.root = root
        (root / "include" / "rmp").mkdir(parents=True)
        (root / "include" / "rmp" / "api.h").write_text(HEADER)
        (root / "src" / "rmp").mkdir(parents=True)
        self.lines: dict[str, dict[int, int]] = {}
        self.decisions: dict[str, list] = {}
        self.branches: dict[str, list] = {}
        self.calls = dict(CALLS)
        self.badges = root / "badges.txt"
        self.hold_badges = False  # BadgesTest's: what the others measure is not the point there
        self.floor = root / "floor.txt"
        self.untested = root / "untested.txt"
        # The good tree: one file, 20 of 30 lines run, at its floor of 66.
        self.source("src/rmp/a.cpp", SOURCE, run=20, of=30)
        self.floor.write_text("# a comment\nsrc/rmp/a.cpp 66\n")
        self.untested.write_text("# a comment\nrmp::never(int)\n")

    def source(self, rel: str, text: str, run: int = 0, of: int = 0):
        """A file with `of` mapped lines, the first `run` of them run."""
        (self.root / rel).parent.mkdir(parents=True, exist_ok=True)
        (self.root / rel).write_text(text)
        if of:
            self.lines[rel] = {n: (1 if n <= run else 0) for n in range(1, of + 1)}

    def lcov(self) -> Path:
        out = []
        for rel, lines in self.lines.items():
            out.append(f"SF:{self.root / rel}")
            out += [f"DA:{n},{c}" for n, c in sorted(lines.items())]
            out.append("end_of_record")
        out.append(f"SF:{self.root / 'include/rmp/api.h'}")
        for name, count in self.calls.items():
            out += [f"FN:1,{name}", f"FNDA:{count},{name}"]
        out.append("end_of_record")
        path = self.root / "coverage.lcov"
        path.write_text("\n".join(out) + "\n")
        return path

    def decide(self, rel: str, *shown: list[bool], line: int = 2):
        """A decision for each of `shown`, a line each from `line` on."""
        self.decisions[rel] = [[line + i, 5, line + i, 30, 0, 5, one]
                               for i, one in enumerate(shown)]

    def mcdc(self) -> Path:
        path = self.root / "mcdc.json"
        path.write_text(json.dumps({"data": [{"files": [
            {"filename": str(self.root / rel), "branches": self.branches.get(rel, []),
             "mcdc_records": self.decisions.get(rel, [])}
            for rel in {**self.lines, **self.decisions}]}]}))
        return path

    def run(self, *extra: str, image: bool = True):
        """(exit status, what it printed). `image`: as inside the build image."""
        argv = ["--lcov", str(self.lcov()), "--mcdc", str(self.mcdc()), "--root", str(self.root),
                "--floor", str(self.floor), "--untested", str(self.untested),
                "--badges", str(self.badges),
                "--out", str(self.root / "out"), *extra]
        manifest = Path(__file__) if image else NOWHERE  # a file that exists, or not
        out = io.StringIO()
        judge = report.judge_badges if self.hold_badges else mock.Mock()
        with mock.patch.object(report, "IMAGE_MANIFEST", manifest), \
                mock.patch.object(report, "judge_badges", judge), \
                contextlib.redirect_stdout(out):
            code = report.main(argv)
        return code, out.getvalue()


class ReportTestCase(unittest.TestCase):
    def setUp(self):
        tools_or_skip(self)
        self.tmp = tempfile.TemporaryDirectory()
        self.tree = Tree(Path(self.tmp.name))

    def tearDown(self):
        self.tmp.cleanup()

    def fails(self, said: str, *extra: str, image: bool = True):
        code, out = self.tree.run(*extra, image=image)
        self.assertEqual(code, 1, out)
        self.assertIn(said, out)
        return out


class GoodTreeTest(ReportTestCase):
    def test_the_good_tree_passes_in_the_image_and_out_of_it(self):
        for image in (True, False):
            with self.subTest(image=image):
                code, out = self.tree.run(image=image)
                self.assertEqual(code, 0, out)
                self.assertIn("PASS: 66.67% of src/rmp's lines run", out)
                self.assertNotIn("FAIL", out)

    def test_it_reads_the_api_it_was_given(self):
        """Public, outside detail, not private, implicit, defaulted or deleted;
        a template once, by name."""
        api = report.public_api("clang++", self.tree.root / "include",
                                ["-std=c++20", f"-I{self.tree.root / 'include'}"])
        self.assertEqual(set(api), API)

    def test_it_writes_what_it_measured(self):
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        got = (self.tree.root / "out" / "untested_api.txt").read_text()
        self.assertEqual([l for l in got.splitlines() if not l.startswith("#")],
                         ["rmp::never(int)"])
        self.assertIn("| `src/rmp/a.cpp` | 30 | 20 | 66.67 | 66 |  |  |  |  |  |",
                      (self.tree.root / "out" / "summary.md").read_text())
        self.assertTrue((self.tree.root / "out" / "coverage.json").is_file())


class FloorTest(ReportTestCase):
    def test_below_the_floor_fails_in_the_image(self):
        self.tree.floor.write_text("src/rmp/a.cpp 67\n")
        self.fails("src/rmp/a.cpp: 66.67% of its lines run, below its floor of 67%")

    def test_below_the_floor_is_a_note_outside_it_and_strict_fails_it(self):
        self.tree.floor.write_text("src/rmp/a.cpp 67\n")
        code, out = self.tree.run(image=False)
        self.assertEqual(code, 0, out)
        self.assertIn("note: src/rmp/a.cpp: 66.67% of its lines run, below its floor", out)
        self.fails("below its floor of 67%", "--strict", image=False)

    def test_two_points_over_the_floor_is_stale(self):
        self.tree.floor.write_text("src/rmp/a.cpp 64\n")  # 66.67 >= 64 + 2
        self.fails("src/rmp/a.cpp: 66.67% of its lines run is 2 points or more over its floor of 64%: "
                   "raise the line to `src/rmp/a.cpp 66`")

    def test_just_under_two_points_over_is_not(self):
        self.tree.source("src/rmp/a.cpp", SOURCE, run=21, of=30)  # 70.00
        self.tree.floor.write_text("src/rmp/a.cpp 69\n")  # 70 < 69 + 2
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.tree.floor.write_text("src/rmp/a.cpp 68\n")  # 70 >= 68 + 2: the edge is stale
        self.fails("is 2 points or more over its floor of 68%")

    def test_exactly_at_the_floor_passes(self):
        self.tree.source("src/rmp/a.cpp", SOURCE, run=21, of=30)  # 70.00 exactly
        self.tree.floor.write_text("src/rmp/a.cpp 70\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)

    def test_a_file_with_lines_and_no_floor_fails_everywhere(self):
        self.tree.source("src/rmp/b.cpp", SOURCE, run=3, of=4)
        for image in (True, False):
            with self.subTest(image=image):
                self.fails("src/rmp/b.cpp has 4 lines and no floor: add `src/rmp/b.cpp 75` "
                           "to tools/coverage_floor.txt", image=image)

    def test_a_floor_for_a_file_that_is_not_there_fails(self):
        self.tree.floor.write_text("src/rmp/a.cpp 66\nsrc/rmp/old.cpp 50\n")
        self.fails("src/rmp/old.cpp is not in the coverage report, and "
                   "tools/coverage_floor.txt has a line for it: remove the line", image=False)

    def test_a_malformed_floor_file_fails(self):
        for text, said in (("src/rmp/a.cpp 66\nsrc/rmp/a.cpp 66\n", "is listed twice"),
                           ("src/rmp/a.cpp sixty\n", "not understood: `src/rmp/a.cpp sixty`"),
                           ("src/rmp/a.cpp 101\n", "not understood"),
                           ("src/rmp/a.cpp 66 101\n", "not understood"),
                           ("src/rmp/a.cpp 66 half\n", "not understood"),
                           ("src/rmp/a.cpp 66 50 50\n", "not understood"),
                           ("tests/a.cpp 66\n", "not understood"),
                           ("src/rmp/a.cpp\n", "not understood")):
            with self.subTest(text=text):
                self.tree.floor.write_text(text)
                self.fails(said, image=False)

    def test_no_floor_file_fails(self):
        self.tree.floor.unlink()
        self.fails("does not exist: --update in the image writes it", image=False)


class ConditionsTest(ReportTestCase):
    """The second number of a floor: MC/DC, the conditions shown to decide."""

    def setUp(self):
        super().setUp()
        # Three of five conditions, in two decisions: 60 %.
        self.tree.decide("src/rmp/a.cpp", [True, False], [True, True, False])
        self.tree.floor.write_text("src/rmp/a.cpp 66 60\n")

    def test_the_good_tree_passes_and_says_both(self):
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.assertRegex(out, r"src/rmp/a\.cpp +20/30 +66\.67%  floor 66 +3/5 +60\.00%  floor 60")
        self.assertIn("TOTAL lines 20/30 66.67%, conditions 3/5 60.00%", out)
        self.assertIn("PASS: 66.67% of src/rmp's lines run, and 60.00% of its conditions are "
                      "shown to decide", out)
        self.assertIn("| `src/rmp/a.cpp` | 30 | 20 | 66.67 | 66 | 5 | 3 | 60.00 | 60 |  |",
                      (self.tree.root / "out" / "summary.md").read_text())
        got = json.loads((self.tree.root / "out" / "coverage.json").read_text())
        self.assertEqual({k: got["files"]["src/rmp/a.cpp"][k]
                          for k in ("floor", "mcdc_floor", "conditions", "shown", "mcdc")},
                         {"floor": 66, "mcdc_floor": 60, "conditions": 5, "shown": 3, "mcdc": 60.0})

    def test_below_the_floor_fails_in_the_image_and_is_a_note_outside(self):
        self.tree.floor.write_text("src/rmp/a.cpp 66 61\n")
        said = ("src/rmp/a.cpp: 60.00% of its conditions shown to decide (MC/DC), below its floor "
                "of 61%. build/coverage/mcdc.txt names each that is not")
        self.assertIn(f"FAIL: {said}", self.fails(said))
        code, out = self.tree.run(image=False)
        self.assertEqual(code, 0, out)
        self.assertIn(f"note: {said}", out)

    def test_two_points_over_is_stale_and_just_under_is_not(self):
        self.tree.floor.write_text("src/rmp/a.cpp 66 58\n")
        self.fails("src/rmp/a.cpp: 60.00% of its conditions shown to decide (MC/DC) is 2 points or "
                   "more over its floor of 58%: raise the line to `src/rmp/a.cpp 66 60`")
        self.tree.floor.write_text("src/rmp/a.cpp 66 59\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)

    def test_each_number_is_held_on_its_own(self):
        self.tree.floor.write_text("src/rmp/a.cpp 67 58\n")  # one below, one stale
        out = self.fails("of its lines run, below its floor of 67%")
        self.assertIn("is 2 points or more over its floor of 58%", out)
        self.assertIn("FAIL: 2 problem(s) above", out)

    def test_conditions_with_no_second_number_fail_everywhere(self):
        self.tree.floor.write_text("src/rmp/a.cpp 66\n")
        for image in (True, False):
            with self.subTest(image=image):
                self.fails("src/rmp/a.cpp has 5 conditions in its decisions, and no second number: "
                           "its line in tools/coverage_floor.txt is `src/rmp/a.cpp 66 60`",
                           image=image)

    def test_a_second_number_with_no_condition_fails_everywhere(self):
        self.tree.decisions.clear()
        for image in (True, False):
            with self.subTest(image=image):
                self.fails("src/rmp/a.cpp has 0 conditions in its decisions, and a second number: "
                           "its line in tools/coverage_floor.txt is `src/rmp/a.cpp 66`", image=image)

    def test_a_new_file_is_told_both_numbers(self):
        self.tree.source("src/rmp/b.cpp", SOURCE, run=3, of=4)
        self.tree.decide("src/rmp/b.cpp", [True, False])
        self.fails("add `src/rmp/b.cpp 75 50` to tools/coverage_floor.txt")

    def test_update_writes_both_and_lowers_neither(self):
        self.tree.floor.write_text("src/rmp/a.cpp 60 40\n")
        code, out = self.tree.run("--update")
        self.assertEqual(code, 0, out)
        self.assertIn("src/rmp/a.cpp                        66 60\n", self.tree.floor.read_text())
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.tree.floor.write_text("src/rmp/a.cpp 60 70\n")
        self.fails("nothing was written: --update raises floors and never lowers one", "--update")
        self.assertEqual(self.tree.floor.read_text(), "src/rmp/a.cpp 60 70\n")

    def test_a_template_is_one_decision_and_any_instantiation_shows_it(self):
        at = [2, 5, 2, 30, 0, 5]
        self.tree.decisions["src/rmp/a.cpp"] = [[*at, [True, False]], [*at, [False, False]],
                                                [*at, [False, True]]]
        self.tree.floor.write_text("src/rmp/a.cpp 66 100\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.assertRegex(out, r"  2/2 +100\.00%")

    def test_a_decision_between_the_markers_is_not_counted(self):
        text = "\n" * 3 + "// RMP_COVERAGE_OFF(needs a GPU)\n" + "\n" * 2 + \
            "// RMP_COVERAGE_ON\n" + "\n" * 25
        self.tree.source("src/rmp/a.cpp", text, run=20, of=0)
        self.tree.lines["src/rmp/a.cpp"] = {n: 1 for n in range(8, 28)}
        self.tree.decisions["src/rmp/a.cpp"] = [[6, 5, 6, 30, 0, 5, [False, False]],
                                                [9, 5, 9, 30, 0, 5, [True, True]]]
        self.tree.floor.write_text("src/rmp/a.cpp 100 100\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.assertRegex(out, r"  2/2 +100\.00%")

    def test_somebody_elses_decisions_are_not_ours(self):
        self.tree.decisions["thirdparty/clay/clay.h"] = [[1, 1, 1, 9, 0, 5, [False, False]]]
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.assertIn("conditions 3/5", out)

    def test_each_condition_nobody_showed_is_written_down(self):
        text = "bool f(bool a, int b) {\n    return a &&  // why\n           b > 1;\n}\n"
        self.tree.source("src/rmp/a.cpp", text, run=4, of=4)
        self.tree.decisions["src/rmp/a.cpp"] = [[2, 12, 3, 17, 0, 5, [True, False]]]
        self.tree.branches["src/rmp/a.cpp"] = [[3, 12, 3, 17, 1, 0, 0, 0, 4],
                                               [2, 12, 2, 13, 1, 1, 0, 0, 4]]
        self.tree.floor.write_text("src/rmp/a.cpp 100 50\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.assertEqual((self.tree.root / "out" / "mcdc.txt").read_text(),
                         "src/rmp/a.cpp:2:12: 1 of 2 shown: a && b > 1\n    not shown: b > 1\n")

    def test_a_decision_whose_runs_clang_lost_is_said_and_not_counted(self):
        """`a && b ? object : object`: clang 18 writes none of its runs down, and its own
        branches say that the last condition was true and was false."""
        text = "Text f(bool a, bool b) {\n    return a && b ? one : two;\n}\n"
        self.tree.source("src/rmp/a.cpp", text, run=3, of=3)
        at, first, last = [2, 12, 2, 18], [2, 12, 2, 13], [2, 17, 2, 18]

        def measured(shown, both, middle="&&"):
            self.tree.source("src/rmp/a.cpp", text.replace("&&", middle), run=3, of=3)
            self.tree.decisions["src/rmp/a.cpp"] = [[*at, 0, 5, shown]]
            self.tree.branches["src/rmp/a.cpp"] = [[*first, 3, 1, 0, 0, 4],
                                                   [*last, *both, 0, 0, 4]]
            self.tree.floor.write_text("src/rmp/a.cpp 100\n")
            return self.tree.run()

        for middle in ("&&", "||"):
            with self.subTest(middle=middle):
                code, out = measured([False, False], (2, 1), middle)
                self.assertEqual(code, 0, out)
                self.assertIn("== coverage: 1 decisions clang cannot measure ==\n"
                              "  src/rmp/a.cpp:2: clang 18 loses the runs", out)
        # Never both ways, or one of them shown: that is a measure, and it counts.
        for shown, both in (([False, False], (2, 0)), ([False, False], (0, 2)),
                            ([True, False], (2, 1))):
            with self.subTest(shown=shown, both=both):
                code, out = measured(shown, both)
                self.assertEqual(code, 1, out)
                self.assertIn("src/rmp/a.cpp has 2 conditions in its decisions", out)

    def test_what_clang_cannot_measure_is_said_by_name(self):
        (self.tree.root / "build.log").write_text(
            f"{self.tree.root}/src/rmp/a.cpp:9:8: warning: unsupported MC/DC boolean expression; "
            "number of conditions (7) exceeds max (6). Expression will not be covered\n"
            f"{self.tree.root}/thirdparty/clay/clay.h:3:8: warning: unsupported MC/DC boolean "
            "expression; number of conditions (7) exceeds max (6). Expression will not be covered\n")
        code, out = self.tree.run("--build-log", str(self.tree.root / "build.log"))
        self.assertEqual(code, 0, out)
        self.assertIn("== coverage: 1 decisions clang cannot measure ==\n  src/rmp/a.cpp:9: number "
                      "of conditions (7) exceeds max (6)\n", out)
        self.assertIn("- `src/rmp/a.cpp:9` -- number of conditions (7) exceeds max (6)",
                      (self.tree.root / "out" / "summary.md").read_text())


class ClangsOwnExportTest(unittest.TestCase):
    """The JSON written by hand above is what clang and llvm-cov write: asked of them, on a
    program whose tests show one condition of three to decide."""

    def test_a_program(self):
        measured, missing, lost = self.of(
            "static bool open(bool key, bool lit, bool ghost) {\n"
            "    return (key && lit) || ghost;\n}\n"
            "int main() { return open(true, true, false) && !open(false, true, "
            "false) ? 0 : 1; }\n")
        self.assertEqual(lost, [])
        self.assertEqual(str(measured.conditions), "20.00%")  # main's two too
        self.assertEqual(report.not_shown(missing),
                         "src/rmp/a.cpp:2:12: 1 of 3 shown: (key && lit) || ghost\n"
                         "    not shown: lit\n    not shown: ghost\n"
                         "src/rmp/a.cpp:4:21: 0 of 2 shown: open(true, true, false) && "
                         "!open(false, true, false)\n"
                         "    not shown: open(true, true, false)\n"
                         "    not shown: !open(false, true, false)\n")

    def test_the_runs_clang_loses(self):
        """Every combination is run, in an if and in a `? :` of objects. The day a clang
        writes the second down too, this says so, and lost() can go."""
        measured, missing, lost = self.of(
            "struct Two { int a[4]; };\nstatic Two x, y;\n"
            "static Two pick(bool a, bool b) { return a && b ? x : y; }\n"
            "static int ask(bool a, bool b) { if (a && b) return 1; return 0; }\n"
            "int main() {\n    for (int k = 0; k < 4; ++k) {\n"
            "        pick(k % 2 != 0, k > 1);\n        ask(k % 2 != 0, k > 1);\n    }\n}\n")
        self.assertEqual((measured.conditions.have, measured.conditions.of, missing), (2, 2, []))
        self.assertEqual(lost, [("src/rmp/a.cpp", 3, report.LOST)])

    def of(self, program: str):
        """(what is measured of it, what is not shown, what clang lost)."""
        tools_or_skip(self)
        major = subprocess.run(["clang++", "-dumpversion"], capture_output=True,
                               text=True).stdout.split(".")[0]
        tools = [shutil.which(f"{name}-{major}") or shutil.which(name)
                 for name in ("llvm-profdata", "llvm-cov")]
        if None in tools:
            self.skipTest("no llvm-profdata or llvm-cov")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "src" / "rmp" / "a.cpp"
            source.parent.mkdir(parents=True)
            source.write_text(program)
            for argv in (["clang++", "-fprofile-instr-generate", "-fcoverage-mapping",
                          "-fcoverage-mcdc", str(source), "-o", "a"], ["./a"],
                         [tools[0], "merge", "-sparse", "default.profraw", "-o", "a.profdata"]):
                got = subprocess.run(argv, cwd=root, capture_output=True, text=True)
                self.assertEqual(got.returncode, 0, got.stderr)
            got = subprocess.run([tools[1], "export", "-skip-functions", "-skip-expansions",
                                  "-instr-profile", "a.profdata", "a"], cwd=root,
                                 capture_output=True, text=True)
            self.assertEqual(got.returncode, 0, got.stderr)
            decisions = report.read_mcdc(got.stdout)
            lines = {str(source): {1: 1}}
            measured, missing, lost, problems = report.measure_files(root, lines, decisions)
            self.assertEqual(problems, [])
            return measured["src/rmp/a.cpp"], missing, lost


class MissingFileTest(ReportTestCase):
    def test_a_source_the_report_does_not_hold_fails(self):
        self.tree.source("src/rmp/ui/lost.cpp", "int lost() { return 1; }\n")
        for image in (True, False):
            with self.subTest(image=image):
                self.fails("src/rmp/ui/lost.cpp is not in the coverage report: no test binary "
                           "holds its code", image=image)

    def test_a_c_file_too(self):
        self.tree.source("src/rmp/lost.c", "/* c */\nint lost(void) { return 1; }\n")
        self.fails("src/rmp/lost.c is not in the coverage report")

    def test_a_vendored_implementation_has_no_code_of_its_own(self):
        """cjson_impl.c: comments, a #define and an #include. Its library's
        lines are in a system header, which clang does not map."""
        self.tree.source("src/rmp/vendor_impl.c",
                         "/* a block\n * comment */\n// a line\n#define LIMIT 64\n"
                         "#include <stdio.h>\n\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)

    def test_a_header_with_no_mapped_line_needs_nothing(self):
        self.tree.source("src/rmp/thing_internal.h", "#pragma once\nint thing();\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)


class MarkerTest(ReportTestCase):
    def marked(self, *middle: str) -> str:
        return "".join(f"int f{i}() {{ return {i}; }}\n" for i in range(10)) + \
            "".join(m + "\n" for m in middle)

    def test_marked_lines_are_counted_apart(self):
        # Line 11 OFF, 12-16 out, 17 ON: the 23 other mapped lines run, the 5 out do not.
        text = "\n" * 10 + "// RMP_COVERAGE_OFF(needs a GPU)\n" + "\n" * 5 + \
            "// RMP_COVERAGE_ON\n"
        self.tree.source("src/rmp/a.cpp", text, run=0, of=0)
        self.tree.lines["src/rmp/a.cpp"] = {n: (0 if 12 <= n <= 16 else 1) for n in range(1, 31)
                                            if n not in (11, 17)}
        self.tree.floor.write_text("src/rmp/a.cpp 100\n")
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.assertRegex(out, r"src/rmp/a\.cpp +23/23 +100\.00%  floor 100 \(5 marked out\)")
        self.assertIn("(5 lines marked out)", out)

    def test_a_marker_without_a_reason_fails(self):
        for spelt in ("// RMP_COVERAGE_OFF()", "// RMP_COVERAGE_OFF(   )"):
            with self.subTest(spelt=spelt):
                self.tree.source("src/rmp/a.cpp", self.marked(spelt, "// RMP_COVERAGE_ON"))
                self.fails("src/rmp/a.cpp:11: RMP_COVERAGE_OFF() without a reason", image=False)

    def test_an_off_never_closed_fails(self):
        self.tree.source("src/rmp/a.cpp", self.marked("// RMP_COVERAGE_OFF(a store)"))
        self.fails("src/rmp/a.cpp:11: RMP_COVERAGE_OFF is never closed", image=False)

    def test_an_on_with_no_off_fails(self):
        self.tree.source("src/rmp/a.cpp", self.marked("// RMP_COVERAGE_ON"))
        self.fails("src/rmp/a.cpp:11: RMP_COVERAGE_ON with no RMP_COVERAGE_OFF before it",
                   image=False)

    def test_an_off_inside_an_off_fails(self):
        self.tree.source("src/rmp/a.cpp", self.marked("// RMP_COVERAGE_OFF(one)",
                                                      "// RMP_COVERAGE_OFF(two)",
                                                      "// RMP_COVERAGE_ON"))
        self.fails("src/rmp/a.cpp:12: RMP_COVERAGE_OFF inside the one opened at line 11",
                   image=False)

    def test_a_marker_is_a_line_of_its_own(self):
        for spelt in ("int x; // RMP_COVERAGE_OFF(why)", "/* RMP_COVERAGE_OFF(why) */"):
            with self.subTest(spelt=spelt):
                self.tree.source("src/rmp/a.cpp", self.marked(spelt, "// RMP_COVERAGE_ON"))
                self.fails("src/rmp/a.cpp:11: a marker is a comment line of its own",
                           image=False)

    def test_the_markers_alone(self):
        """The parser without clang: where the lines are, and what it says."""
        text = "a\n// RMP_COVERAGE_OFF(the store)\nb\nc\n// RMP_COVERAGE_ON\nd\n"
        self.assertEqual(report.markers(text, "x.cpp"), ({3, 4}, []))
        self.assertEqual(report.markers("a\n", "x.cpp"), (set(), []))


class UntestedTest(ReportTestCase):
    def test_a_new_uncalled_function_fails(self):
        self.tree.calls["_ZN3rmp3Box3setEi"] = 0
        self.fails("rmp::Box::set(int) (")
        out = self.fails("is public and no test calls it: test it")
        self.assertNotIn("rmp::never(int) (", out)  # listed: not a failure

    def test_it_is_a_note_outside_the_image(self):
        self.tree.calls["_ZN3rmp3Box3setEi"] = 0
        code, out = self.tree.run(image=False)
        self.assertEqual(code, 0, out)
        self.assertIn("note: rmp::Box::set(int)", out)

    def test_a_listed_function_that_is_called_now_fails(self):
        self.tree.calls["_ZN3rmp5neverEi"] = 1
        self.fails("tools/untested_api.txt lists `rmp::never(int)`, and a test calls it now: "
                   "remove the line")

    def test_a_listed_function_that_is_gone_fails_everywhere(self):
        self.tree.untested.write_text("rmp::never(int)\nrmp::removed(float)\n")
        self.fails("tools/untested_api.txt lists `rmp::removed(float)`, and it is no public "
                   "function any more: remove the line", image=False)

    def test_a_function_never_emitted_is_uncalled(self):
        """An inline function no test referenced has no symbol at all."""
        del self.tree.calls["_ZN3rmp6calledEi"]
        self.fails("rmp::called(int) (")

    def test_a_template_is_called_by_any_instantiation(self):
        self.tree.calls["_ZN3rmp5twiceIiEET_S1_"] = 0
        self.tree.calls["_ZN3rmp5twiceIfEET_S1_"] = 1
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.tree.calls["_ZN3rmp5twiceIfEET_S1_"] = 0
        self.fails("rmp::twice [template] (")

    def test_either_constructor_symbol_calls_the_constructor(self):
        del self.tree.calls["_ZN3rmp3BoxC2Ev"]
        self.tree.calls["_ZN3rmp3BoxC1Ev"] = 1
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.tree.calls["_ZN3rmp3BoxC1Ev"] = 0
        self.fails("rmp::Box::Box() (")

    def test_a_local_symbol_with_its_file_counts(self):
        """llvm names a function with internal linkage `file.cpp:_Z...`."""
        del self.tree.calls["_ZN3rmp6calledEi"]
        self.tree.calls["a_test.cpp:_ZN3rmp6calledEi"] = 1
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)

    def test_a_list_line_twice_fails(self):
        self.tree.untested.write_text("rmp::never(int)\nrmp::never(int)\n")
        self.fails("`rmp::never(int)` is listed twice", image=False)


class UpdateTest(ReportTestCase):
    def test_it_raises_the_floor_and_shrinks_the_list(self):
        self.tree.floor.write_text("src/rmp/a.cpp 60\n")
        self.tree.untested.write_text("rmp::never(int)\nrmp::Box::set(int)\n")
        self.tree.calls["_ZN3rmp6calledEi"] = 0  # newly uncalled: never added
        code, out = self.tree.run("--update")
        self.assertEqual(code, 0, out)
        floors = [l for l in self.tree.floor.read_text().splitlines() if not l.startswith("#")]
        self.assertEqual(floors, ["src/rmp/a.cpp                        66"])
        listed = [l for l in self.tree.untested.read_text().splitlines()
                  if not l.startswith("#")]
        self.assertEqual(listed, ["rmp::never(int)"])

    def test_it_never_lowers_a_floor(self):
        self.tree.floor.write_text("src/rmp/a.cpp 80\n")
        out = self.fails("nothing was written: --update raises floors and never lowers one",
                         "--update")
        self.assertIn("FAIL: src/rmp/a.cpp: 66.67% of its lines run, below its floor", out)
        self.assertEqual(self.tree.floor.read_text(), "src/rmp/a.cpp 80\n")

    def test_it_writes_nothing_out_of_a_wrong_run(self):
        self.tree.source("src/rmp/lost.cpp", "int lost() { return 1; }\n")
        before = self.tree.floor.read_text()
        self.fails("nothing was written: the problems above make the numbers wrong", "--update")
        self.assertEqual(self.tree.floor.read_text(), before)

    def test_it_refuses_outside_the_image(self):
        before = self.tree.floor.read_text()
        self.fails("--update writes numbers measured in the pinned build image", "--update",
                   image=False)
        self.assertEqual(self.tree.floor.read_text(), before)

    def test_it_starts_the_files_that_do_not_exist(self):
        self.tree.floor.unlink()
        self.tree.untested.unlink()
        code, out = self.tree.run("--update")
        self.assertEqual(code, 0, out)
        self.assertIn("src/rmp/a.cpp                        66\n", self.tree.floor.read_text())
        self.assertIn("rmp::never(int)\n", self.tree.untested.read_text())
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)


class BadgesTest(ReportTestCase):
    """tools/badges.txt, which is what the README says of a run."""

    def setUp(self):
        super().setUp()
        # 2 of 3 conditions: 66.66 %.
        self.tree.decide("src/rmp/a.cpp", [True, True, False])
        self.tree.floor.write_text("src/rmp/a.cpp 66 66\n")
        self.tree.hold_badges = True
        self.functions = len(report.functions_of(self.tree.lcov().read_text(), self.tree.root,
                                                 "llvm-cxxfilt"))
        self.lines = 66  # 2 of 3 lines, too
        self.says(66)

    def says(self, mcdc: int, functions: int | None = None, lines: int | None = None):
        self.tree.badges.write_text(report.badges.written(
            {"lines": lines or self.lines, "mcdc": mcdc, "functions": functions or self.functions,
             "code": 12}))

    def test_what_was_measured_passes_and_is_said(self):
        code, out = self.tree.run()
        self.assertEqual(code, 0, out)
        self.assertIn(f", functions {self.functions}", out)

    def test_more_than_there_is_fails_by_one(self):
        self.says(67)
        self.fails("tools/badges.txt says 67 % of the conditions, and it is 66.67%: the README "
                   "would say more than there is")

    def test_the_lines_are_held_as_the_conditions_are(self):
        self.says(66, lines=67)
        self.fails("tools/badges.txt says 67 % of the lines, and it is 66.67%: the README would say "
                   "more than there is")
        self.says(66, lines=65)
        self.assertEqual(self.tree.run()[0], 0)
        self.says(66, lines=64)
        self.fails("tools/badges.txt says 64 % of the lines, and it is 66.67%")

    def test_two_points_less_is_stale_and_one_is_not(self):
        self.says(65)
        self.assertEqual(self.tree.run()[0], 0)
        self.says(64)
        self.fails("tools/badges.txt says 64 % of the conditions, and it is 66.67%")

    def test_two_points_to_the_dot_are_two(self):
        self.tree.decide("src/rmp/a.cpp", [True, True, False, False])
        self.tree.floor.write_text("src/rmp/a.cpp 66 50\n")
        self.says(49)
        self.assertEqual(self.tree.run()[0], 0)
        self.says(48)
        self.fails("tools/badges.txt says 48 % of the conditions, and it is 50.00%")

    def test_two_functions_in_a_hundred(self):
        for i in range(100 - self.functions):
            self.tree.calls[f"_ZN3rmp{len(f'more{i:02}')}more{i:02}Ev"] = 1
        self.says(66, 101)
        self.assertEqual(self.tree.run()[0], 0)
        for said in (98, 102):
            self.says(66, said)
            self.fails(f"tools/badges.txt says {said} functions, and there are 100")

    def test_it_gates_in_the_image_alone_and_a_file_that_is_not_one_everywhere(self):
        self.says(99)
        code, out = self.tree.run(image=False)
        self.assertEqual(code, 0, out)
        self.assertIn("note: tools/badges.txt says 99 %", out)
        self.tree.badges.write_text("lines 66\nmcdc 66\n")
        self.fails("tools/badges.txt has no `functions`", image=False)
        self.tree.badges.unlink()
        self.fails("does not exist: --update in the image writes it", image=False)

    def test_update_writes_it_and_it_may_go_down(self):
        self.says(99, 7000)
        code, out = self.tree.run("--update")
        self.assertEqual(code, 0, out)
        self.assertEqual(report.badges.read_numbers(self.tree.badges.read_text()),
                         ({"lines": self.lines, "mcdc": 66, "functions": self.functions,
                           "code": 12}, []))  # what this run knows nothing of stays
        self.assertEqual(self.tree.run()[0], 0)

    def test_a_function_is_a_name_once_a_file_and_a_lambda_is_none(self):
        lcov = "\n".join([
            f"SF:{self.tree.root}/src/rmp/a.cpp",
            "FN:1,_ZN3rmp3oneEi", "FN:2,_ZN3rmp3oneEf",          # rmp::one, for int and for float
            "FN:3,_ZN3rmp5twiceIiEET_S1_", "FN:3,_ZN3rmp5twiceIfEET_S1_",  # a template, twice
            "FN:4,a.cpp:_ZN3rmpL5localEv",                       # a static one, as llvm-cov has it
            "FN:5,_ZZN3rmp3oneEiENK3$_0clEv",                    # a lambda of rmp::one(int)
            "FN:6,_ZZN3rmp3oneEiENK3$_1clISt5arrayIiLm8EEEEDaRKT_",  # one that takes `auto`
            "FN:7,_ZN3rmp4withIZNS_3oneEiE3$_0EEvT_",            # a template, called with one
            "FN:8,_ZN3rmp5applyIiEEDcT_",                        # decltype(auto) rmp::apply<int>
            "end_of_record",
            f"SF:{self.tree.root}/include/rmp/api.h", "FN:1,_ZN3rmp3oneEi", "end_of_record",
            f"SF:{self.tree.root}/tests/a_test.cpp", "FN:1,_ZN3rmp4testEv", "end_of_record",
            "SF:/usr/include/c++/v1/vector", "FN:1,_ZNSt3one3twoEv", "end_of_record"])
        self.assertEqual(report.functions_of(lcov, self.tree.root, "llvm-cxxfilt"),
                         {("src/rmp/a.cpp", "rmp::one"), ("src/rmp/a.cpp", "rmp::twice"),
                          ("src/rmp/a.cpp", "rmp::local"), ("src/rmp/a.cpp", "rmp::with"),
                          ("src/rmp/a.cpp", "rmp::apply"), ("include/rmp/api.h", "rmp::one")})


class NamesTest(unittest.TestCase):
    """What a demangled instantiation is called, without its template
    arguments and its return type: what a template's name is matched on."""

    def test_plain_names(self):
        for demangled, name in (
                ("Player& rmp::Scene::spawn<Player>(int) const", "rmp::Scene::spawn"),
                ("(anonymous namespace)::Marker<1>& rmp::global<(anonymous namespace)::"
                 "Marker<1>>()", "rmp::global"),
                ("rmp::Handle<Player>::operator->() const", "rmp::Handle::operator->"),
                ("rmp::Callback<void (int)>::operator()(int)", "rmp::Callback::operator()"),
                ("bool rmp::operator==<int>(rmp::Handle<int> const&, rmp::Handle<int> const&)",
                 "rmp::operator=="),
                ("std::ostream& rmp::operator<<(std::ostream&, rmp::Value const&)",
                 "rmp::operator<<"),
                ("rmp::Handle<std::vector<std::vector<int>>>::~Handle()", "rmp::Handle::~Handle"),
                ("rmp::Ref<int>::operator bool() const", "rmp::Ref::operator bool"),
                ("rmp::container::FixedString<8ul>::operator std::basic_string_view<char, "
                 "std::char_traits<char> >() const",
                 "rmp::container::FixedString::operator basic_string_view"),
                ("rmp::Texture::operator Texture() const", "rmp::Texture::operator Texture"),
                ("rmp::Pool::operator new(unsigned long)", "rmp::Pool::operator new"),
                ("rmp::cooperate()", "rmp::cooperate"),
                ("std::__cxx11::basic_string<char> rmp::name[abi:cxx11]<int>()", "rmp::name")):
            with self.subTest(demangled=demangled):
                self.assertEqual(report.plain_name(demangled), name)

    def test_signatures(self):
        for spelt, sig in (("bool (std::string_view, const Options &) const noexcept",
                            "(std::string_view, const Options &) const"),
                           ("auto (int) -> int", "(int)"),
                           ("std::function<void (int)> (int &&) &&", "(int &&) &&"),
                           ("std::string_view () const [[clang::lifetimebound]]", "() const"),
                           ("Value::Ref (int) & [[clang::lifetimebound]]", "(int) &"),
                           ("void ()", "()")):
            with self.subTest(spelt=spelt):
                self.assertEqual(report.signature(spelt), sig)


class ProbeTest(unittest.TestCase):
    """tools/coverage_check.sh FAILS when it cannot measure, and never skips:
    a clang without the profile runtime (the image's before 2026-10 was one),
    and llvm tools of another release than clang's. Stand-ins first on PATH,
    so the real tools are never reached."""

    def probe(self, clang: str):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("clang", "clang++"):
                stub = Path(tmp) / name
                stub.write_text(clang)
                stub.chmod(0o755)
            got = subprocess.run(["bash", str(REPO / "tools" / "coverage_check.sh")],
                                 capture_output=True, text=True, stdin=subprocess.DEVNULL,
                                 env=dict(os.environ, PATH=f"{tmp}:{os.environ['PATH']}"))
        return got.returncode, got.stdout + got.stderr

    def test_a_clang_that_cannot_link_the_runtime_fails(self):
        major = "18"
        for tool in ("llvm-profdata", "llvm-cov", "llvm-cxxfilt"):
            if shutil.which(f"{tool}-{major}") is None:
                found = shutil.which(tool)
                if found is None:
                    self.skipTest(f"no {tool}: the probe stops before the link")
                ver = subprocess.run([found, "--version"], capture_output=True, text=True).stdout
                major = next((w.split(".")[0] for w in ver.split() if w[:1].isdigit()), major)
        code, out = self.probe(textwrap.dedent(f"""\
            #!/bin/sh
            case "$1" in
              -dumpversion) echo {major}.1.3 ;;
              --version) echo "clang version {major}.1.3" ;;
              *) echo "ld: cannot find libclang_rt.profile-x86_64.a" >&2; exit 1 ;;
            esac
            """))
        self.assertEqual(code, 1, out)
        self.assertIn("FAIL: clang++ cannot link a program with -fprofile-instr-generate", out)
        self.assertIn("ld: cannot find libclang_rt.profile-x86_64.a", out)
        self.assertIn("tools/dev_shell.sh bash tools/coverage_check.sh", out)
        self.assertNotIn("== coverage: build ==", out)

    def test_llvm_tools_of_another_release_fail(self):
        code, out = self.probe("#!/bin/sh\necho 99.0.0\n")
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"FAIL: (no llvm-profdata \(nor llvm-profdata-99\) for clang 99"
                              r"|llvm-profdata is LLVM \d+ and clang\+\+ is 99)")
        self.assertIn("tools/dev_shell.sh bash tools/coverage_check.sh", out)
        self.assertNotIn("== coverage: build ==", out)


if __name__ == "__main__":
    unittest.main()
