"""tools/perf_check.py, the performance suite's judge: its cases and groups,
its budget file, its margins and its update from a CI log -- each seen red on
what it is for. The cases themselves are measured by the perf job."""

from __future__ import annotations

import io
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from tools import perf_check  # noqa: E402  (the name mutmut records hits under)

try:
    import yaml
except ImportError:  # the image has it; a laptop may not
    yaml = None


def line(rmp=1000, raylib=900, ratio=1.2):
    return perf_check.Line(rmp, raylib, ratio, "abc1234")


class CasesTest(unittest.TestCase):
    def test_every_case_is_in_one_group_and_every_group_plays(self):
        names = [c.name for c in perf_check.CASES]
        self.assertEqual(len(names), len(set(names)))
        for c in perf_check.CASES:
            self.assertIn(c.group, range(perf_check.GROUPS), c.name)
        for g in range(perf_check.GROUPS):
            self.assertTrue([c for c in perf_check.CASES if c.group == g], f"group {g}")

    def test_every_case_is_one_the_programs_play(self):
        # A case perf_rmp.cpp does not know plays an empty scene and measures
        # nothing; one perf_raylib.c does not know is no comparison.
        rmp = (ROOT / "tests/perf/perf_rmp.cpp").read_text(encoding="utf-8")
        raylib = (ROOT / "tests/perf/perf_raylib.c").read_text(encoding="utf-8")
        for c in perf_check.CASES:
            self.assertIn(f'_case == "{c.play}"', rmp, c.name)
            self.assertRegex(raylib, rf'strcmp\(which, "{c.raylib[0]}"\) == 0', c.name)

    def test_the_committed_budget_names_every_case(self):
        self.assertEqual(perf_check.check_file(), [])


class BudgetFileTest(unittest.TestCase):
    def write(self, text):
        d = tempfile.mkdtemp()
        path = Path(d) / "perf_budget.txt"
        path.write_text(text, encoding="utf-8")
        return path

    def all_lines(self, skip=None, extra=""):
        rows = [perf_check.format_line(c.name, line()) for c in perf_check.CASES
                if c.name != skip]
        return "# a comment\n\n" + "\n".join(rows) + "\n" + extra

    def test_a_good_file_reads_back(self):
        path = self.write(self.all_lines())
        self.assertEqual(perf_check.check_file(path), [])
        read = perf_check.read_budget(path)
        self.assertEqual(read["static_1"], line())

    def test_unmeasured_reads_as_none(self):
        path = self.write("static_1 ? ? ?\n")
        self.assertEqual(perf_check.read_budget(path)["static_1"],
                         perf_check.Line(None, None, None, ""))

    def test_a_missing_case_fails(self):
        problems = perf_check.check_file(self.write(self.all_lines(skip="orbit_1000")))
        self.assertTrue(any("orbit_1000 has no line" in p for p in problems), problems)

    def test_a_line_for_no_case_fails(self):
        problems = perf_check.check_file(self.write(self.all_lines(extra="ghost_1 1 1 1.000\n")))
        self.assertTrue(any("ghost_1" in p for p in problems), problems)

    def test_a_malformed_line_fails_with_its_number(self):
        problems = perf_check.check_file(self.write("# x\nstatic_1 12 1.0\n"))
        self.assertTrue(problems and ":2:" in problems[0], problems)

    def test_a_second_line_for_one_case_fails(self):
        path = self.write("static_1 1 1 1.000\nstatic_1 2 2 1.000\n")
        problems = perf_check.check_file(path)
        self.assertTrue(any("second line" in p for p in problems), problems)


class VerdictTest(unittest.TestCase):
    def judge(self, old, new):
        return perf_check.verdict("case", old, new)

    def test_instructions_within_one_and_a_half_percent_pass_in_silence(self):
        self.assertEqual(self.judge(line(rmp=1000), line(rmp=1015)), ("pass", []))
        self.assertEqual(self.judge(line(rmp=1000), line(rmp=985))[0], "pass")

    def test_instructions_past_one_and_a_half_percent_warn(self):
        level, said = self.judge(line(rmp=1000), line(rmp=1050))
        self.assertEqual(level, "warn")
        self.assertIn("+5.0 %", said[0])

    def test_instructions_past_ten_percent_fail_either_way(self):
        self.assertEqual(self.judge(line(rmp=1000), line(rmp=1101))[0], "fail")
        level, said = self.judge(line(rmp=1000), line(rmp=899))
        self.assertEqual(level, "fail")
        self.assertIn("stale", said[0])

    def test_raylib_moving_is_a_warning_never_a_failure(self):
        level, said = self.judge(line(raylib=1000), line(raylib=2000))
        self.assertEqual(level, "warn")
        self.assertIn("raylib", said[0])

    def test_time_ratio_warns_from_ten_and_fails_from_twenty_five_percent(self):
        self.assertEqual(self.judge(line(ratio=1.0), line(ratio=1.09))[0], "pass")
        self.assertEqual(self.judge(line(ratio=1.0), line(ratio=1.11))[0], "warn")
        self.assertEqual(self.judge(line(ratio=1.0), line(ratio=1.24))[0], "warn")
        self.assertEqual(self.judge(line(ratio=1.0), line(ratio=1.26))[0], "fail")

    def test_time_ratio_that_falls_says_the_line_is_stale_and_passes(self):
        level, said = self.judge(line(ratio=1.0), line(ratio=0.8))
        self.assertEqual(level, "warn")
        self.assertIn("stale", said[0])

    def test_an_unmeasured_line_fails(self):
        unmeasured = perf_check.Line(None, None, None)
        self.assertEqual(self.judge(unmeasured, line())[0], "fail")

    def test_outside_the_image_the_instructions_are_not_judged(self):
        # run() hands verdict() a line without them there: only the ratio.
        self.assertEqual(self.judge(line(rmp=1000), perf_check.Line(None, None, 1.2))[0],
                         "pass")


class UpdateTest(unittest.TestCase):
    def test_a_ci_log_rewrites_its_lines_and_keeps_the_rest(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "perf_budget.txt"
            path.write_text("# head\nstatic_1 ? ? ?\nstatic_100 1 1 1.000\n", encoding="utf-8")
            log = ("perf (0)\tUNKNOWN STEP\t2026-12-17T10:00:00.0Z PERF_LINE static_1"
                   "      313634   303285   1.022  # measured at ff544a4\n"
                   "noise\n")
            src = Path(d) / "log.txt"
            src.write_text(log, encoding="utf-8")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(perf_check.update(str(src), path), 0)
            text = path.read_text(encoding="utf-8")
            self.assertIn("# head", text)
            self.assertRegex(text, r"(?m)^static_1\s+313634\s+303285\s+1\.022")
            self.assertIn("static_100 1 1 1.000", text)

    def test_a_log_with_no_line_changes_nothing_and_fails(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "perf_budget.txt"
            path.write_text("static_1 ? ? ?\n", encoding="utf-8")
            src = Path(d) / "log.txt"
            src.write_text("nothing here\n", encoding="utf-8")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(perf_check.update(str(src), path), 1)
            self.assertEqual(path.read_text(encoding="utf-8"), "static_1 ? ? ?\n")


class GroupsTest(unittest.TestCase):
    def test_no_group_is_every_group(self):
        self.assertEqual(perf_check.parse_groups([]), list(range(perf_check.GROUPS)))

    def test_a_group_out_of_range_or_not_a_number_is_refused_with_its_position(self):
        for words, position in ((["9"], 1), (["0", "x"], 2), (["-1"], 1), (["1.5"], 1)):
            with self.assertRaises(perf_check.Refused) as said:
                perf_check.parse_groups(words)
            self.assertIn(f"group {position} is", str(said.exception))

    def test_a_group_named_twice_is_refused(self):
        with self.assertRaises(perf_check.Refused):
            perf_check.parse_groups(["2", "2"])


class RunTest(unittest.TestCase):
    def test_ci_refuses_to_run_without_valgrind(self):
        out = io.StringIO()
        with mock.patch.object(perf_check.shutil, "which", return_value=None), \
                mock.patch.dict(perf_check.os.environ, {"RMP_REQUIRE_VALGRIND": "1"}), \
                redirect_stdout(out):
            self.assertEqual(perf_check.run([0], ROOT / "build" / "perf", True, None), 1)
        self.assertIn("valgrind", out.getvalue())


class MeasureTest(unittest.TestCase):
    """The time ratio: the thread's clock and the fastest of five medians
    (Omar, 2026-12-19)."""

    def test_the_ratio_is_the_fastest_round_of_each_program(self):
        # Two slow rounds of the framework's five, as a neighbour on a shared
        # runner gives them: the median of five read 3.0, the fastest 1.0.
        rmp = iter([1.0, 3.0, 1.0, 3.0, 3.0])
        raylib = iter([1.0, 1.0, 2.0, 1.0, 1.0])

        def median_ms(out):
            return next(rmp) if out == "perf_rmp" else next(raylib)

        case = next(c for c in perf_check.CASES if c.name == "moving_1000")
        with mock.patch.object(perf_check, "WALL_REPEATS", 5), \
                mock.patch.object(perf_check, "_play", side_effect=lambda program, env: program.name), \
                mock.patch.object(perf_check, "_median_ms", side_effect=median_ms):
            got = perf_check.measure(case, Path("build/perf"), with_ir=False)
        self.assertEqual(got.ratio, 1.0)
        self.assertEqual((got.rmp_ms, got.raylib_ms), (1.0, 1.0))

    def test_both_programs_time_a_frame_by_the_thread_that_ran_it(self):
        # A frame timed by the wall clock in either one brings back what the
        # decision took out: the time the machine gave to somebody else.
        for name in ("perf_rmp.cpp", "perf_raylib.c"):
            src = (ROOT / "tests" / "perf" / name).read_text(encoding="utf-8")
            self.assertIn("clock_gettime(CLOCK_THREAD_CPUTIME_ID", src, name)
            for wall in ("steady_clock", "CLOCK_MONOTONIC", "GetTime()"):
                self.assertNotIn(wall, src, f"{name}: {wall}")


class MachineTest(unittest.TestCase):
    def write(self, text):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        f = Path(d.name) / "cpuinfo"
        f.write_text(text, encoding="utf-8")
        return f

    def test_the_model_and_the_count_of_processors(self):
        f = self.write("processor\t: 0\nmodel name\t: AMD EPYC 7763 64-Core Processor\n\n"
                       "processor\t: 1\nmodel name\t: AMD EPYC 7763 64-Core Processor\n")
        self.assertEqual(perf_check.machine(f), "AMD EPYC 7763 64-Core Processor, 2 processors")

    def test_no_file_or_no_model_is_unknown(self):
        self.assertEqual(perf_check.machine(Path("/nonexistent/cpuinfo")), "unknown")
        self.assertEqual(perf_check.machine(self.write("processor\t: 0\nmodel\t\t: 1\n")),
                         "unknown")
        self.assertEqual(perf_check.machine(self.write("model name\t:\n")), "unknown")

    def test_a_run_says_the_machine_before_its_first_case(self):
        budget = perf_check.read_budget()
        out = io.StringIO()
        with mock.patch.object(perf_check, "machine", return_value="Model X, 4 processors"), \
                mock.patch.object(perf_check.shutil, "which", return_value="/usr/bin/valgrind"), \
                mock.patch.object(perf_check, "measure", side_effect=lambda case, *_: perf_check.Line(
                    budget[case.name].rmp_ir, budget[case.name].raylib_ir, budget[case.name].ratio,
                    rmp_ms=1.0, raylib_ms=1.0)), \
                redirect_stdout(out):
            self.assertEqual(perf_check.run([0], ROOT / "build" / "perf", True, None), 0)
        log = out.getvalue()
        self.assertIn("PERF_MACHINE Model X, 4 processors\n", log)
        self.assertLess(log.index("PERF_MACHINE"), log.index("PERF_LINE"))


class CiJobTest(unittest.TestCase):
    def test_the_perf_job_plays_every_group_once(self):
        text = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        if yaml is None:
            self.skipTest("PyYAML is not installed (the image has it)")
        job = yaml.safe_load(text)["jobs"]["perf"]
        self.assertEqual(job["strategy"]["matrix"]["group"], list(range(perf_check.GROUPS)))
        self.assertIn("--init", job["container"]["options"])
        run = " ".join(step.get("run", "") for step in job["steps"])
        self.assertIn("./rmp ci perf ${{ matrix.group }}", run)

    def test_the_job_script_requires_valgrind_and_a_group(self):
        text = (ROOT / "tools/ci/perf.sh").read_text(encoding="utf-8")
        self.assertIn("RMP_REQUIRE_VALGRIND=1", text)
        self.assertRegex(text, r'\[ -n "\$GROUP" \] \|\| ci_fail')


if __name__ == "__main__":
    unittest.main()
