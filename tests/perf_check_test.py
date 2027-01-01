"""tools/perf_check.py, the performance suite's judge: its cases and groups,
its budget file, its margins and its update from a CI log -- each seen red on
what it is for. The cases themselves are measured by the perf job."""

from __future__ import annotations

import contextlib
import io
import re
import subprocess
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


def line(rmp=1000, raylib=900, ratio=1.2, allocs=0):
    return perf_check.Line(rmp, raylib, ratio, allocs, "abc1234")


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

    def test_the_bench_plays_both_models_with_and_without_collisions(self):
        # `rmp test perf bench` sets the objects and rmp::ecs beside raylib,
        # each with collisions and without: a name that is no case stops it
        # half-way, and a half it leaves out is a comparison nobody sees.
        by_name = {c.name: c for c in perf_check.CASES}
        for name in perf_check.BENCH:
            self.assertIn(name, by_name)
        plays = {by_name[name].play for name in perf_check.BENCH}
        colliding = {"orbit_collide", "ecs_grid"}
        objects = {p for p in plays if not p.startswith("ecs_")}
        for model in (objects, plays - objects):
            self.assertTrue(model & colliding, f"{sorted(model)}: none with collisions")
            self.assertTrue(model - colliding, f"{sorted(model)}: none without")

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
        path = self.write("static_1 ? ? ? ?\n")
        self.assertEqual(perf_check.read_budget(path)["static_1"],
                         perf_check.Line(None, None, None, None, ""))

    def test_a_missing_case_fails(self):
        problems = perf_check.check_file(self.write(self.all_lines(skip="orbit_1000")))
        self.assertTrue(any("orbit_1000 has no line" in p for p in problems), problems)

    def test_a_line_for_no_case_fails(self):
        problems = perf_check.check_file(self.write(self.all_lines(extra="ghost_1 1 1 1.000 0\n")))
        self.assertTrue(any("ghost_1" in p for p in problems), problems)

    def test_a_malformed_line_fails_with_its_number(self):
        problems = perf_check.check_file(self.write("# x\nstatic_1 12 1.0\n"))
        self.assertTrue(problems and ":2:" in problems[0], problems)

    def test_a_second_line_for_one_case_fails(self):
        path = self.write("static_1 1 1 1.000 0\nstatic_1 2 2 1.000 0\n")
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

    def test_wall_ratio_warns_from_ten_percent_and_never_fails(self):
        # The instructions decide; the wall time warns.
        self.assertEqual(self.judge(line(ratio=1.0), line(ratio=1.09))[0], "pass")
        self.assertEqual(self.judge(line(ratio=1.0), line(ratio=1.11))[0], "warn")
        self.assertEqual(self.judge(line(ratio=1.0), line(ratio=1.26))[0], "warn")
        level, said = self.judge(line(ratio=1.0), line(ratio=3.0))
        self.assertEqual(level, "warn")
        self.assertIn("+200.0 %", said[0])
        # The instructions still fail on their own.
        self.assertEqual(self.judge(line(ratio=1.0), line(rmp=2000, ratio=3.0))[0], "fail")

    def test_wall_ratio_that_falls_says_the_line_is_stale_and_passes(self):
        level, said = self.judge(line(ratio=1.0), line(ratio=0.8))
        self.assertEqual(level, "warn")
        self.assertIn("stale", said[0])

    def test_one_allocation_more_fails_and_so_does_one_less(self):
        self.assertEqual(self.judge(line(allocs=5), line(allocs=5)), ("pass", []))
        level, said = self.judge(line(allocs=5), line(allocs=6))
        self.assertEqual(level, "fail")
        self.assertIn("asked for memory 6 times, and its line says 5: keep the memory", said[0])
        level, said = self.judge(line(allocs=5), line(allocs=4))
        self.assertEqual(level, "fail")
        self.assertIn("only goes down", said[0])
        self.assertEqual(self.judge(perf_check.Line(1000, 900, 1.2, None), line())[0], "fail")

    def test_what_stands_still_has_a_line_of_none(self):
        text = "\n".join(perf_check.format_line(c.name, line(allocs=1)) for c in perf_check.CASES)
        path = Path(tempfile.mkdtemp()) / "perf_budget.txt"
        path.write_text(text, encoding="utf-8")
        problems = perf_check.check_file(path)
        still = [c.name for c in perf_check.CASES if c.play in perf_check.STILL]
        self.assertGreaterEqual(len(still), 8)
        self.assertEqual([p.split()[0] for p in problems], still)

    def test_an_unmeasured_line_fails(self):
        unmeasured = perf_check.Line(None, None, None, None)
        self.assertEqual(self.judge(unmeasured, line())[0], "fail")

    def test_outside_the_image_the_instructions_are_not_judged(self):
        # run() hands verdict() a line without them there: only the ratio.
        self.assertEqual(self.judge(line(rmp=1000), perf_check.Line(None, None, 1.2, None))[0],
                         "pass")


class UpdateTest(unittest.TestCase):
    def test_a_ci_log_rewrites_its_lines_and_keeps_the_rest(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "perf_budget.txt"
            path.write_text("# head\nstatic_1 ? ? ? ?\nstatic_100 1 1 1.000 0\n", encoding="utf-8")
            log = ("perf (0)\tUNKNOWN STEP\t2026-12-17T10:00:00.0Z PERF_LINE static_1"
                   "      313634   303285   1.022   7  # measured at ff544a4\n"
                   "noise\n")
            src = Path(d) / "log.txt"
            src.write_text(log, encoding="utf-8")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(perf_check.update(str(src), path), 0)
            text = path.read_text(encoding="utf-8")
            self.assertIn("# head", text)
            self.assertRegex(text, r"(?m)^static_1\s+313634\s+303285\s+1\.022\s+7\b")
            self.assertIn("static_100 1 1 1.000 0", text)

    def test_a_log_with_no_line_changes_nothing_and_fails(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "perf_budget.txt"
            path.write_text("static_1 ? ? ? ?\n", encoding="utf-8")
            src = Path(d) / "log.txt"
            src.write_text("nothing here\n", encoding="utf-8")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(perf_check.update(str(src), path), 1)
            self.assertEqual(path.read_text(encoding="utf-8"), "static_1 ? ? ? ?\n")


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


class StillTest(unittest.TestCase):
    """What stands still asks for no memory: a menu made it 11 times a frame, 28 in a longer one."""

    def play(self, asked):
        """Group 0 in the pinned image, where the frames of every case ask for memory `asked` times."""
        budget = perf_check.read_budget()
        out = io.StringIO()
        with mock.patch.object(perf_check.shutil, "which", return_value="/usr/bin/valgrind"), \
                mock.patch.dict(perf_check.os.environ, {"RMP_PERF_STRICT": "1"}), \
                mock.patch.object(perf_check, "_instructions", side_effect=self.instructions(budget)), \
                mock.patch.object(perf_check, "_play", return_value=f"PERF_ALLOCS {asked}\n"
                                  "PERF_DONE median_ms=1.0 mean_ms=1.0\n"), \
                redirect_stdout(out):
            code = perf_check.run([0], ROOT / "build" / "perf", True, None)
        return code, out.getvalue(), [c for c in perf_check.CASES if c.group == 0]

    def instructions(self, budget):
        of_rmp = {(c.play, c.n): budget[c.name].rmp_ir for c in perf_check.CASES}
        of_raylib = {c.raylib: budget[c.name].raylib_ir for c in perf_check.CASES}
        return lambda program, play, n, _: (of_rmp if program.name == "perf_rmp" else of_raylib)[(play, n)]

    def test_one_allocation_fails_every_case_that_has_none(self):
        code, log, cases = self.play(1)
        self.assertEqual(code, 1)
        self.assertGreaterEqual(len(cases), 4)
        for case in cases:
            self.assertRegex(log, rf"FAIL: {case.name}: .* asked for memory 1 times, and its line says 0")

    def test_none_passes(self):
        code, log, cases = self.play(0)
        self.assertEqual(code, 0, log)
        for case in cases:
            self.assertRegex(log, rf"PERF_LINE {case.name} .* 0  # measured at")

    def test_a_program_that_does_not_say_is_refused(self):
        with mock.patch.object(perf_check, "_play", return_value="PERF_DONE\n"), \
                self.assertRaises(perf_check.Refused):
            perf_check.allocations(perf_check.CASES[0], ROOT)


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
                    budget[case.name].allocs, rmp_ms=1.0, raylib_ms=1.0)), \
                redirect_stdout(out):
            self.assertEqual(perf_check.run([0], ROOT / "build" / "perf", True, None), 0)
        log = out.getvalue()
        self.assertIn("PERF_MACHINE Model X, 4 processors\n", log)
        self.assertLess(log.index("PERF_MACHINE"), log.index("PERF_LINE"))


class RendererTest(unittest.TestCase):
    """`rmp test perf` plays the GPU when there is one, and raylib's software
    renderer when there is not, saying why."""

    NVIDIA = "INFO: GL: OpenGL device information:\nINFO:     > Vendor:   NVIDIA\n" \
             "INFO:     > Renderer: NVIDIA GeForce RTX 3060/PCIe/SSE2\n"
    LLVMPIPE = "INFO:     > Renderer: llvmpipe (LLVM 19.1.7, 256 bits)\n"

    def detect(self, log=None, env=None, display=True, built=True, opened=True):
        def play(program, env_):
            self.played = env_
            if not opened:
                raise perf_check.Refused("no window")
            return log or ""

        def build(build_dir, platform):
            self.platform = platform
            if not built:
                raise perf_check.Refused("`cmake` failed:\nno compiler")

        environ = {k: v for k, v in perf_check.os.environ.items() if k != "RMP_PERF_RENDERER"}
        with mock.patch.dict(perf_check.os.environ, {**environ, **(env or {})}, clear=True), \
                mock.patch.object(perf_check, "display_here", return_value=display), \
                mock.patch.object(perf_check, "build_programs", side_effect=build), \
                mock.patch.object(perf_check, "_play", side_effect=play):
            return perf_check.detect_renderer(Path("build/perf-gpu"), False)

    def test_a_gpu_is_named_as_opengl_names_it(self):
        r = self.detect(self.NVIDIA)
        self.assertTrue(r.gpu)
        self.assertEqual(r.name, "NVIDIA GeForce RTX 3060/PCIe/SSE2")
        self.assertEqual(self.platform, "Desktop")
        # The probe asks raylib for the INFO line, and nothing waits for vsync.
        self.assertEqual(self.played["PERF_LOG_INFO"], "1")
        self.assertEqual(self.played["vblank_mode"], "0")

    def test_an_opengl_that_draws_on_the_processor_is_not_a_gpu(self):
        for renderer in ("llvmpipe (LLVM 19.1.7, 256 bits)", "softpipe", "SwiftShader Device",
                         "Microsoft Basic Render Driver", "GDI Generic"):
            with self.subTest(renderer=renderer):
                r = self.detect(f"INFO:     > Renderer: {renderer}\n")
                self.assertFalse(r.gpu)
                self.assertEqual(r.name, perf_check.RLSW)
                self.assertIn(renderer, r.why)

    def test_asked_for_the_gpu_it_takes_whatever_draws_opengl(self):
        r = self.detect(self.LLVMPIPE, env={"RMP_PERF_RENDERER": "gpu"})
        self.assertTrue(r.gpu)
        self.assertIn("llvmpipe", r.name)

    def test_each_way_to_no_gpu_says_why(self):
        self.assertIn("RMP_PERF_RENDERER=software",
                      self.detect(self.NVIDIA, env={"RMP_PERF_RENDERER": "software"}).why)
        self.assertIn("no display", self.detect(self.NVIDIA, display=False).why)
        self.assertIn("the desktop build failed", self.detect(self.NVIDIA, built=False).why)
        self.assertIn("a window did not open", self.detect(self.NVIDIA, opened=False).why)
        self.assertIn("named no OpenGL renderer", self.detect("INFO: nothing\n").why)
        for r in (self.detect(self.NVIDIA, display=False), self.detect("x")):
            self.assertFalse(r.gpu)

    def test_a_renderer_asked_for_by_another_name_is_refused(self):
        with self.assertRaises(perf_check.Refused):
            self.detect(self.NVIDIA, env={"RMP_PERF_RENDERER": "vulkan"})

    def test_a_display_is_there_on_windows_and_macos_and_named_elsewhere(self):
        self.assertTrue(perf_check.display_here({}, "win32"))
        self.assertTrue(perf_check.display_here({}, "darwin"))
        self.assertFalse(perf_check.display_here({}, "linux"))
        self.assertTrue(perf_check.display_here({"DISPLAY": ":0"}, "linux"))
        self.assertTrue(perf_check.display_here({"WAYLAND_DISPLAY": "wayland-0"}, "freebsd14"))
        self.assertFalse(perf_check.display_here({"DISPLAY": ""}, "linux"))

    def test_the_renderer_line_is_read_from_raylibs_log(self):
        self.assertEqual(perf_check.renderer_of(self.NVIDIA), "NVIDIA GeForce RTX 3060/PCIe/SSE2")
        self.assertIsNone(perf_check.renderer_of("INFO: GL: no renderer here\n"))


class ReportTest(unittest.TestCase):
    def test_numbers_read_like_the_docs_write_them(self):
        self.assertEqual(perf_check.number(1234567.8), "1 234 568")
        self.assertEqual(perf_check.fps(4.0), 250.0)
        self.assertEqual(perf_check.fps(0), 0.0)
        self.assertEqual(perf_check.versus(1.2, 1.0), "20.0 % slower")
        self.assertEqual(perf_check.versus(0.8, 1.0), "20.0 % faster")
        self.assertEqual(perf_check.versus(1.004, 1.0), "the same")
        self.assertEqual(perf_check.versus(1.0, 0), "-")

    def test_every_case_says_what_it_plays(self):
        said = {c.name: perf_check.what(c) for c in perf_check.CASES}
        self.assertEqual(said["static_1"], "1 square that does not move")
        self.assertEqual(said["static_10000"], "10 000 squares that do not move")
        self.assertEqual(said["scenes_8"], "1 000 squares over 8 scenes")
        self.assertIn("raylib checks none", said["orbit_collide_5000"])
        self.assertEqual(len(set(said.values())), len(said))

    def test_the_table_lines_its_columns_up(self):
        lines = perf_check.table(["case", "ms"], [["a", "1.5"], ["longer", "12.25"]], {1})
        self.assertEqual(lines, ["  case       ms", "  ------  -----", "  a         1.5",
                                 "  longer  12.25"])

    def run_report(self, gpu, stretched=False):
        renderer = perf_check.Renderer(True, "NVIDIA X") if gpu else \
            perf_check.Renderer(False, perf_check.RLSW, "no display here")
        built, played = [], []

        def wall(program, case_name, n, frames, window, extra):
            played.append((program.name, case_name, n, window, extra))
            ours = program.name == "perf_rmp"
            return perf_check.Run(2.0 if ours else 1.6, "1916x1008" if ours and stretched
                                  else f"{window[0]}x{window[1]}")

        out = io.StringIO()
        with mock.patch.object(perf_check, "detect_renderer", return_value=renderer), \
                mock.patch.object(perf_check, "build_programs",
                                  side_effect=lambda b, *a: built.append(b)), \
                mock.patch.object(perf_check, "_wall", side_effect=wall), redirect_stdout(out):
            self.assertEqual(perf_check.report([0], False), 0)
        return out.getvalue(), built, played

    def test_on_a_gpu_the_report_names_it_and_plays_the_desktop_build(self):
        out, built, played = self.run_report(gpu=True)
        self.assertIn("renderer  the GPU: NVIDIA X", out)
        self.assertIn("1280x720, vsync off", out)
        self.assertEqual(built, [])  # the probe built it
        self.assertTrue(all(w == perf_check.GPU_WINDOW and e == perf_check.GPU_ENV
                            for _, _, _, w, e in played))
        self.assertIn("25.0 % slower", out)
        self.assertIn("static_1 ", out)
        self.assertIn("A report, not a check", out)

    def test_two_windows_are_said_and_one_is_not(self):
        out, _, _ = self.run_report(gpu=True)
        self.assertNotIn("WARNING", out)
        out, _, _ = self.run_report(gpu=True, stretched=True)
        self.assertIn("WARNING: not the same window", out)
        self.assertIn("static_1: rmp at 1916x1008, raylib at 1280x720\n", out)

    def test_without_one_it_plays_the_software_renderer_and_says_why(self):
        out, built, played = self.run_report(gpu=False)
        self.assertIn("raylib's software renderer (rlsw): no display here", out)
        self.assertEqual(built, [perf_check.ROOT / perf_check.BUILD])
        self.assertTrue(all(w == perf_check.WINDOW and e == {} for _, _, _, w, e in played))
        # Every case of the group, each program five times.
        cases = [c for c in perf_check.CASES if c.group == 0]
        self.assertEqual(len(played), 2 * perf_check.REPORT_ROUNDS * len(cases))

    def test_bench_takes_no_group(self):
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(perf_check.main(["report", "bench", "0"]), 1)
        self.assertIn("takes no group", out.getvalue())


class SameWindowTest(unittest.TestCase):
    """`rmp test perf` compares frames of one size, or says it did not. The
    framework's window could be resized and plain raylib's could not, so a
    tiling window manager stretched one of the two: the framework's frames
    were of twice the pixels and its times nobody's fault."""

    def test_each_run_says_the_window_it_drew_in(self):
        out = "x\nPERF_DONE case=static n=1 frames=9 median_ms=1.50000 mean_ms=1.6 window=640x360\n"
        with mock.patch.object(perf_check, "_play", return_value=out):
            got = perf_check._wall(Path("perf_rmp"), "static", 1, 9, (640, 360), {})
        self.assertEqual(got, perf_check.Run(1.5, "640x360"))
        with self.assertRaises(perf_check.Refused):
            perf_check._window("PERF_DONE case=static median_ms=1.50000 mean_ms=1.6")

    def test_one_size_everywhere_compares(self):
        run = perf_check.Run
        self.assertIsNone(perf_check.two_windows(
            "c", {"rmp": [run(1, "8x4"), run(2, "8x4")], "raylib": [run(1, "8x4")]}))
        # A screen smaller than the window asked for: both alike, so they do.
        self.assertIsNone(perf_check.two_windows("c", {"rmp": [run(1, "7x4")],
                                                       "raylib": [run(1, "7x4")]}))

    def test_another_size_in_one_run_of_one_program_is_said(self):
        run = perf_check.Run
        self.assertEqual(perf_check.two_windows(
            "c", {"rmp": [run(1, "8x4"), run(1, "9x4")], "raylib": [run(1, "8x4")]}),
            "c: rmp at 8x4 and 9x4, raylib at 8x4")

    def test_both_programs_say_the_window_as_it_is(self):
        for name in ("perf_rmp.cpp", "perf_raylib.c"):
            source = (ROOT / "tests" / "perf" / name).read_text()
            with self.subTest(program=name):
                self.assertRegex(source, r"window=%dx%d\\n")
                self.assertIn("GetRenderWidth(), GetRenderHeight());", source)


class SamePictureTest(unittest.TestCase):
    """An rmp::ecs case draws, byte for byte, the frame plain raylib's program
    draws, or the perf job fails: one drawn in another space counted other
    pixels, and its instructions and its time measured two other pictures."""

    def play(self, pictures: dict):
        def fake(program, env, wrap=None):
            data = pictures.get(env["PERF_CASE"])
            if data is not None:
                Path(env["PERF_PICTURE"]).write_bytes(data)
            return "PERF_DONE"
        return mock.patch.object(perf_check, "_play", side_effect=fake)

    def case(self, name="ecs_bunnymark_10000"):
        return next(c for c in perf_check.CASES if c.name == name)

    def test_the_same_frame_passes(self):
        frame = bytes(range(256)) * 4
        with self.play({"bunnymark": frame, "ecs_bunnymark": frame}) as played:
            self.assertIsNone(perf_check.same_picture(self.case(), Path("build/perf")))
        envs = [call.args[1] for call in played.call_args_list]
        self.assertEqual([(e["PERF_CASE"], e["PERF_N"]) for e in envs],
                         [("bunnymark", "10000"), ("ecs_bunnymark", "10000")])
        self.assertTrue(all(e["PERF_WARM"] == str(perf_check.CALLGRIND_WARM) and
                            e["PERF_FRAMES"] == str(perf_check.CALLGRIND_FRAMES) for e in envs))

    def test_a_pixel_that_differs_is_said(self):
        frame = bytes(1024)
        other = bytearray(frame)
        other[4 * 7 + 1] = 9
        with self.play({"moving": frame, "ecs_grid": bytes(other)}):
            said = perf_check.same_picture(self.case("ecs_grid_10000"), Path("build/perf"))
        self.assertIn("1 of 256 pixels differ from plain raylib's moving 10000", said)

    def test_no_picture_or_another_size_is_said(self):
        with self.play({"bunnymark": bytes(16)}):
            self.assertIn("perf_rmp ecs_bunnymark wrote no picture",
                          perf_check.same_picture(self.case(), Path("build/perf")))
        with self.play({"bunnymark": bytes(16), "ecs_bunnymark": bytes(8)}):
            self.assertIn("16 and 8 bytes", perf_check.same_picture(self.case(), Path("build/perf")))

    def test_every_ecs_case_is_held_to_it_and_no_other(self):
        # The objects draw through the scene, at fractions of a pixel: only
        # the arrays are written to draw raylib's picture exactly.
        source = (ROOT / "tools" / "perf_check.py").read_text()
        self.assertIn('if case.play.startswith("ecs_"):\n            differs = same_picture(case, build)',
                      source)
        self.assertTrue([c for c in perf_check.CASES if c.play.startswith("ecs_")])


class UpstreamTest(unittest.TestCase):
    """raylib 6.2 for `rmp test perf bench`: downloaded once, and nothing in
    it read before its sha256 is the pinned one."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.work = Path(d.name)
        self.tarball = self.make({"raylib-6.2/CMakeLists.txt": "project(raylib)\n",
                                  "raylib-6.2/src/raylib.h": "/* raylib */\n"})
        self.sha = perf_check.hashlib.sha256(self.tarball).hexdigest()
        self.opened = 0

    @staticmethod
    def make(files: dict, link: str | None = None) -> bytes:
        buf = io.BytesIO()
        with perf_check.tarfile.open(fileobj=buf, mode="w:gz") as tar:
            for name, text in files.items():
                data = text.encode()
                info = perf_check.tarfile.TarInfo(name)
                info.size = len(data)
                tar.addfile(info, io.BytesIO(data))
            if link:
                info = perf_check.tarfile.TarInfo(link)
                info.type = perf_check.tarfile.SYMTYPE
                info.linkname = "/etc/passwd"
                tar.addfile(info)
        return buf.getvalue()

    def opener(self, body):
        def opened(url, timeout):
            self.opened += 1
            return io.BytesIO(body)
        return opened

    def fetch(self, body=None, sha=None):
        out = io.StringIO()
        with redirect_stdout(out):
            return perf_check.fetch_upstream(self.work, "https://example.invalid/6.2.tar.gz",
                                             self.sha if sha is None else sha,
                                             self.opener(self.tarball if body is None else body))

    def test_the_pinned_tarball_is_extracted_without_its_top_folder_and_kept(self):
        tree = self.fetch()
        self.assertEqual((tree / "src" / "raylib.h").read_text(), "/* raylib */\n")
        self.assertTrue((tree / "CMakeLists.txt").is_file())
        self.assertEqual(self.opened, 1)
        self.assertEqual(self.fetch(), tree)
        self.assertEqual(self.opened, 1)  # the second time it is already here

    def test_a_download_that_is_not_the_pin_is_never_extracted(self):
        with self.assertRaises(perf_check.Refused) as caught:
            self.fetch(body=self.make({"raylib-6.2/src/raylib.h": "evil\n"}))
        self.assertIn("not the pinned", str(caught.exception))
        self.assertFalse((self.work / "raylib-6.2").exists())
        self.assertFalse((self.work / "raylib-6.2.tar.gz").exists())

    def test_raylib_6_2_is_pinned_by_a_sha256(self):
        self.assertRegex(perf_check.UPSTREAM_SHA256, r"\A[0-9a-f]{64}\Z")
        self.assertIn(f"/tags/{perf_check.UPSTREAM_VERSION}.tar.gz", perf_check.UPSTREAM_URL)

    def test_no_pin_downloads_nothing(self):
        with self.assertRaises(perf_check.Refused) as caught:
            self.fetch(sha="")
        self.assertIn("RMP_PERF_UPSTREAM", str(caught.exception))
        self.assertEqual(self.opened, 0)

    def test_an_archive_that_climbs_out_or_links_is_refused(self):
        for body in (self.make({"raylib-6.2/../../outside": "x"}),
                     self.make({"raylib-6.2/src/raylib.h": "x"}, link="raylib-6.2/src/l")):
            with self.subTest():
                sha = perf_check.hashlib.sha256(body).hexdigest()
                with self.assertRaises(perf_check.Refused):
                    self.fetch(body=body, sha=sha)
        self.assertFalse((self.work.parent / "outside").exists())

    def test_a_copy_already_here_is_named_by_rmp_perf_upstream(self):
        tree = self.work / "mine"
        (tree / "src").mkdir(parents=True)
        with mock.patch.dict(perf_check.os.environ, {"RMP_PERF_UPSTREAM": str(tree)}):
            with self.assertRaises(perf_check.Refused):
                perf_check.upstream_source()  # no raylib.h yet
            (tree / "src" / "raylib.h").write_text("")
            (tree / "CMakeLists.txt").write_text("")
            self.assertEqual(perf_check.upstream_source(), tree.resolve())

    def test_it_is_built_by_its_own_cmake_with_the_suites_program(self):
        ran = []

        def run(argv, **_):
            ran.append(argv)
            if "--build" in argv:
                exe = Path(argv[argv.index("--build") + 1]) / "perf_raylib"
                exe.parent.mkdir(parents=True, exist_ok=True)
                exe.write_text("")
            return subprocess.CompletedProcess(argv, 0, "", "")

        with mock.patch.object(perf_check, "ROOT", self.work), \
                mock.patch.object(perf_check.subprocess, "run", side_effect=run):
            exe = perf_check.build_upstream(Path("/src/raylib-6.2"), "Memory")
        cmake = (self.work / perf_check.UPSTREAM_BUILD / "memory" / "project" /
                 "CMakeLists.txt").read_text()
        self.assertIn('add_subdirectory("/src/raylib-6.2" raylib)', cmake)
        self.assertIn("tests/perf/perf_raylib.c", cmake)
        self.assertIn("-DPLATFORM=Memory", ran[0])
        self.assertIn("-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON", ran[0])
        self.assertTrue(exe.name.startswith("perf_raylib"))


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
