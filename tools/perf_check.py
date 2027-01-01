#!/usr/bin/env python3
"""The performance suite: what the framework costs over plain raylib, held to
a budget like the size of a binary.

Every case is played twice -- by tests/perf/perf_rmp.cpp, the way a game
writes it, and by tests/perf/perf_raylib.c, the same thing in plain raylib --
in a release built for raylib's software renderer (PLATFORM=Memory): no GPU,
no window, the same run on every runner. Two measures, and both decide:

  instructions  callgrind counts the instructions of the measured frames:
                almost the same on any machine, so its line is held as
                tight as a binary's size -- within 1.5 % in silence, up to
                10 % with a warning, past that a failure, either way (a line
                that is too high hides the next growth).
  wall time     the framework's frame time over raylib's, played in turn on
                the same runner, the median of five. It warns, from 10 %
                over its line or under it, and never fails:
                on a shared runner a process starts fast or
                about 1.6 times slower, on either clock, without ASLR and on
                one core, so the same instructions measured 1.18 and 1.60.

tools/perf_budget.txt holds a line per case. The cases are split into eight
groups that share nothing, one CI runner each:

  perf_check.py --list              the groups and their cases
  perf_check.py run [GROUP...]      build, measure, compare (every group)
  perf_check.py report [GROUP...]   this machine's frame times, on its GPU
                                    when it has one: a report, no budget
  perf_check.py report bench        the same beside raylib 6.2 as released
  perf_check.py --check-file        the budget file against the cases
  perf_check.py --update FILE|-     the PERF_LINE lines of a run's log as the
                                    new budget (gh run view RUN --log | ... -)

`rmp ci perf GROUP` calls `run`, and only it holds the budget:
`rmp test perf [GROUP...|bench]`, in the framework and in a
game, calls `report`, which says what this machine does and decides nothing.
The
instructions are gated only inside the pinned image, where the lines were
measured; elsewhere they are printed. Without valgrind they are not measured
at all, which CI refuses (RMP_REQUIRE_VALGRIND=1).
"""

from __future__ import annotations

import argparse
import dataclasses
import hashlib
import os
import re
import shutil
import statistics
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUDGET = ROOT / "tools" / "perf_budget.txt"
BUILD = "build/perf"
IMAGE_MANIFEST = Path("/etc/rmp-image-build.json")
GROUPS = 8

# The window both programs open: small, so the software renderer's pixels are
# a small part of a frame and what is measured is the work per object.
WINDOW = (320, 180)
# Frames before the measurement and frames measured: callgrind's count is the
# same every run, so a few frames say it; the wall clock wants more.
CALLGRIND_WARM, CALLGRIND_FRAMES = 10, 20
WALL_WARM, WALL_FRAMES, WALL_REPEATS = 30, 240, 5
# A case of fewer objects than this plays more frames for the wall clock: a frame
# of a hundred squares is 0.06 ms, and 240 of them were too short a run for the
# machine's noise to even out -- moving_100 read 0.91x on one runner and 1.30x on
# another, both at the same instructions.
SMALL_CASE, SMALL_FRAMES = 1000, 1200

# The margins. The wall time only warns.
IR_QUIET, IR_FAIL = 1.5, 10.0
WALL_WARN = 10.0


# The cases that stand still: a frame of one is the one before it, and asks for no memory.
STILL = ("ui_menu", "ui_texts", "map", "static")


@dataclasses.dataclass(frozen=True)
class Case:
    name: str  # the budget's name for it
    play: str  # PERF_CASE of perf_rmp
    n: int  # PERF_N
    raylib: tuple[str, int]  # PERF_CASE and PERF_N of perf_raylib it is measured against
    group: int  # the CI runner it is played on


def _cases() -> list[Case]:
    out = []

    def add(name, play, n, raylib, group):
        out.append(Case(name, play, n, raylib, group))

    # Groups balanced by cost: each case of ten thousand objects is a runner's
    # longest, so they go one a group, and the small cases fill around them.
    add("static_1", "static", 1, ("static", 1), 0)
    add("static_100", "static", 100, ("static", 100), 1)
    add("static_1000", "static", 1000, ("static", 1000), 2)
    add("static_10000", "static", 10000, ("static", 10000), 0)
    add("moving_100", "moving", 100, ("moving", 100), 3)
    add("moving_1000", "moving", 1000, ("moving", 1000), 4)
    add("moving_10000", "moving", 10000, ("moving", 10000), 1)
    add("orbit_100", "orbit", 100, ("orbit", 100), 5)
    add("orbit_1000", "orbit", 1000, ("orbit", 1000), 6)
    add("orbit_10000", "orbit", 10000, ("orbit", 10000), 2)
    # With collisions: every square collides with every other, the scene's
    # worst case, against the same squares in raylib with no collisions at all.
    add("orbit_collide_100", "orbit_collide", 100, ("orbit", 100), 7)
    add("orbit_collide_1000", "orbit_collide", 1000, ("orbit", 1000), 7)
    add("orbit_collide_5000", "orbit_collide", 5000, ("orbit", 5000), 6)
    # Three behaviors an object, against raylib's one loop.
    add("behaviors3_1000", "behaviors3", 1000, ("orbit", 1000), 7)
    add("behaviors3_10000", "behaviors3", 10000, ("orbit", 10000), 3)
    add("bunnymark_100", "bunnymark", 100, ("bunnymark", 100), 5)
    add("bunnymark_1000", "bunnymark", 1000, ("bunnymark", 1000), 7)
    add("bunnymark_10000", "bunnymark", 10000, ("bunnymark", 10000), 4)
    # Scenes on a stack, a thousand squares between them, all running.
    add("scenes_2", "scenes", 2, ("moving", 1000), 0)
    add("scenes_8", "scenes", 8, ("moving", 1000), 1)
    # A sixtieth of the objects made and destroyed every frame.
    add("churn_1000", "churn", 1000, ("churn", 1000), 2)
    add("churn_10000", "churn", 10000, ("churn", 10000), 5)
    # rmp::ecs, outside the object model: bunnies in arrays drawn by one
    # SpriteBatch against raylib's bunnymark, and squares in arrays paired by
    # rmp::ecs::Grid against raylib's moving squares, which pair nothing. On
    # the software renderer the batch draws one by one; on a GPU,
    # `rmp test perf` shows the one draw call.
    add("ecs_bunnymark_10000", "ecs_bunnymark", 10000, ("bunnymark", 10000), 6)
    add("ecs_bunnymark_100000", "ecs_bunnymark", 100000, ("bunnymark", 100000), 3)
    add("ecs_grid_10000", "ecs_grid", 10000, ("moving", 10000), 7)
    # What stands still on most screens: a menu of rmp::ui against the same boxes
    # and texts drawn by hand, and a map's layer against a loop over its tiles.
    add("ui_menu_4", "ui_menu", 4, ("ui_menu", 4), 5)
    add("ui_menu_40", "ui_menu", 40, ("ui_menu", 40), 2)
    add("ui_texts_10", "ui_texts", 10, ("ui_texts", 10), 0)
    add("map_100", "map", 100, ("map", 100), 7)
    return out


CASES = _cases()


@dataclasses.dataclass
class Line:
    rmp_ir: int | None  # instructions a frame, perf_rmp; None for `?`
    raylib_ir: int | None
    ratio: float | None  # wall time, perf_rmp over perf_raylib
    allocs: int | None  # times CALLGRIND_FRAMES frames of perf_rmp asked for memory
    commit: str = ""
    # The medians behind the ratio, in milliseconds a frame: printed and put in
    # the summary, never in the budget (they are the runner's, not the code's).
    rmp_ms: float | None = dataclasses.field(default=None, compare=False)
    raylib_ms: float | None = dataclasses.field(default=None, compare=False)


LINE = re.compile(r"^(?P<name>[a-z0-9_]+)\s+(?P<rmp>\d+|\?)\s+(?P<raylib>\d+|\?)\s+"
                  r"(?P<ratio>\d+\.\d+|\?)\s+(?P<allocs>\d+|\?)(?:\s+#\s*measured at (?P<commit>\S+))?\s*$")


class Refused(Exception):
    """A sentence for the user, never a traceback."""


def read_budget(path: Path = BUDGET) -> dict[str, Line]:
    lines: dict[str, Line] = {}
    for number, text in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        if not text.strip() or text.lstrip().startswith("#"):
            continue
        m = LINE.match(text)
        if not m:
            raise Refused(f"{path.name}:{number}: not `case rmp_ir raylib_ir ratio allocs  # measured "
                          f"at <commit>`: {text!r}")
        name = m["name"]
        if name in lines:
            raise Refused(f"{path.name}:{number}: {name} has a second line")

        def num(v, kind):
            return None if v == "?" else kind(v)

        lines[name] = Line(num(m["rmp"], int), num(m["raylib"], int), num(m["ratio"], float),
                           num(m["allocs"], int), m["commit"] or "")
    return lines


def format_line(name: str, line: Line) -> str:
    def show(v, spec):
        return "?" if v is None else format(v, spec)

    text = (f"{name:<22} {show(line.rmp_ir, 'd'):>12} {show(line.raylib_ir, 'd'):>12} "
            f"{show(line.ratio, '.3f'):>7} {show(line.allocs, 'd'):>7}")
    return text + (f"  # measured at {line.commit}" if line.commit else "")


def check_file(path: Path = BUDGET) -> list[str]:
    """What is wrong with the budget file against the cases: every case a
    line, no other line, every group 0..GROUPS-1 played by some case."""
    problems = []
    try:
        lines = read_budget(path)
    except Refused as e:
        return [str(e)]
    names = [c.name for c in CASES]
    if len(set(names)) != len(names):
        problems.append("two cases share a name")
    for c in CASES:
        if c.name not in lines:
            problems.append(f"{c.name} has no line in {path.name}")
        if not 0 <= c.group < GROUPS:
            problems.append(f"{c.name} is in group {c.group}, and the groups are 0..{GROUPS - 1}")
        elif c.play in STILL and lines[c.name].allocs != 0:
            problems.append(f"{c.name} stands still, and its line lets it ask for memory: 0")
    for name in lines:
        if name not in names:
            problems.append(f"{path.name} has a line for {name}, which is no case")
    for g in range(GROUPS):
        if not any(c.group == g for c in CASES):
            problems.append(f"group {g} plays no case: its runner would measure nothing")
    return problems


def verdict(case: str, old: Line, new: Line) -> tuple[str, list[str]]:
    """'pass', 'warn' or 'fail', and what to say, for one case's new numbers
    against its line."""
    said: list[str] = []
    worst = "pass"

    def worse(level):
        nonlocal worst
        order = {"pass": 0, "warn": 1, "fail": 2}
        if order[level] > order[worst]:
            worst = level

    if new.rmp_ir is not None:
        if old.rmp_ir is None:
            worse("fail")
            said.append(f"{case}: no instructions measured on its line (`?`): write "
                        f"{new.rmp_ir} there")
        else:
            change = 100.0 * (new.rmp_ir - old.rmp_ir) / old.rmp_ir
            if abs(change) > IR_FAIL:
                worse("fail")
                said.append(f"{case}: {new.rmp_ir} instructions a frame against a line of "
                            f"{old.rmp_ir} ({change:+.1f} %, past {IR_FAIL:g} %): "
                            + ("the framework got slower -- find why, or write the new "
                               "line with its reason" if change > 0 else
                               "the line is stale: write the new one, so it does not hide "
                               "the next growth"))
            elif abs(change) > IR_QUIET:
                worse("warn")
                said.append(f"{case}: {new.rmp_ir} instructions a frame against {old.rmp_ir} "
                            f"({change:+.1f} %)")
    if new.raylib_ir is not None and old.raylib_ir is not None:
        change = 100.0 * (new.raylib_ir - old.raylib_ir) / old.raylib_ir
        if abs(change) > IR_QUIET:
            worse("warn")
            said.append(f"{case}: raylib's own case is {change:+.1f} % from its line: the "
                        f"comparison moved under the framework (raylib, the compiler, the "
                        f"image)")
    if new.ratio is not None:
        if old.ratio is None:
            worse("fail")
            said.append(f"{case}: no wall-time ratio on its line (`?`): write "
                        f"{new.ratio:.3f} there")
        else:
            # A warning however far it goes: the
            # instructions decide. A process on a shared runner starts fast
            # or about 1.6 times slower, so the ratio moves by more than any
            # margin a regression could be told apart by.
            change = 100.0 * (new.ratio - old.ratio) / old.ratio
            if change > WALL_WARN:
                worse("warn")
                said.append(f"{case}: {new.ratio:.3f}x raylib's time against {old.ratio:.3f}x "
                            f"({change:+.1f} %)")
            elif change < -WALL_WARN:
                worse("warn")
                said.append(f"{case}: {new.ratio:.3f}x raylib's time against {old.ratio:.3f}x "
                            f"({change:+.1f} %): the line may be stale")
    if new.allocs is not None:
        if old.allocs is None:
            worse("fail")
            said.append(f"{case}: no allocations measured on its line (`?`): write {new.allocs} there")
        elif new.allocs > old.allocs:
            worse("fail")
            said.append(f"{case}: {CALLGRIND_FRAMES} frames asked for memory {new.allocs} times, and "
                        f"its line says {old.allocs}: keep the memory from one frame to the next, or "
                        "a rmp::container that has its own")
        elif new.allocs < old.allocs:
            worse("fail")
            said.append(f"{case}: {CALLGRIND_FRAMES} frames asked for memory {new.allocs} times, and "
                        f"its line says {old.allocs}: write the new one, so that it only goes down")
    return worst, said


# --- measuring -------------------------------------------------------------

def _env(case_name: str, n: int, warm: int, frames: int,
         window: tuple[int, int] = WINDOW) -> dict[str, str]:
    env = dict(os.environ)
    env.update({"PERF_CASE": case_name, "PERF_N": str(n), "PERF_WARM": str(warm),
                "PERF_FRAMES": str(frames), "PERF_WIDTH": str(window[0]),
                "PERF_HEIGHT": str(window[1]),
                # The smoke test's fixed 1/60 s step and its window size: the
                # same run every time.
                "RAY_TEST_MAX_FRAMES": str(warm + frames + 1000),
                "RAY_TEST_WINDOW": f"{window[0]}x{window[1]}"})
    return env


def _play(program: Path, env: dict[str, str], wrap: list[str] | None = None) -> str:
    argv = [*(wrap or []), str(program)]
    got = subprocess.run(argv, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                         text=True, errors="replace", check=False, cwd=ROOT)
    out = got.stdout + got.stderr
    if got.returncode != 0 or "PERF_DONE" not in out:
        tail = "\n".join(out.splitlines()[-15:])
        raise Refused(f"{program.name} {env['PERF_CASE']} {env['PERF_N']} ended with status "
                      f"{got.returncode} and no PERF_DONE:\n{tail}")
    return out


def _median_ms(out: str) -> float:
    m = re.search(r"PERF_DONE .*median_ms=(\d+\.\d+)", out)
    if not m:
        raise Refused(f"no median in: {out[-300:]}")
    return float(m.group(1))


def _window(out: str) -> str:
    """The size of the window the program drew in, as it was at the end."""
    m = re.search(r"PERF_DONE .*window=(\d+x\d+)", out)
    if not m:
        raise Refused(f"no window in: {out[-300:]}")
    return m.group(1)


def allocations(case: Case, build: Path) -> int:
    """How many times the measured frames of the framework's program asked for memory."""
    out = _play(build / "perf_rmp", _env(case.play, case.n, WALL_WARM, CALLGRIND_FRAMES))
    m = re.search(r"^PERF_ALLOCS (\d+)$", out, re.M)
    if not m:
        raise Refused(f"perf_rmp {case.play} does not say what it allocates: {out[-300:]}")
    return int(m.group(1))


def _instructions(program: Path, case_name: str, n: int, out_file: Path) -> int:
    env = _env(case_name, n, CALLGRIND_WARM, CALLGRIND_FRAMES)
    _play(program, env, ["valgrind", "--tool=callgrind", "--collect-atstart=no",
                         f"--callgrind-out-file={out_file}"])
    m = re.search(r"^totals:\s+(\d+)", out_file.read_text(encoding="utf-8", errors="replace"),
                  re.M)
    if not m:
        raise Refused(f"callgrind wrote no totals for {program.name} {case_name} {n}")
    return int(m.group(1)) // CALLGRIND_FRAMES


def measure(case: Case, build: Path, with_ir: bool) -> Line:
    rmp, raylib = build / "perf_rmp", build / "perf_raylib"
    work = build / "callgrind"
    work.mkdir(parents=True, exist_ok=True)
    rmp_ir = raylib_ir = None
    if with_ir:
        rmp_ir = _instructions(rmp, case.play, case.n, work / f"{case.name}.rmp.out")
        raylib_ir = _instructions(raylib, case.raylib[0], case.raylib[1],
                                  work / f"{case.name}.raylib.out")
    frames = SMALL_FRAMES if case.n < SMALL_CASE and case.play != "scenes" else WALL_FRAMES
    rmp_times, raylib_times = [], []
    for _ in range(WALL_REPEATS):
        # In turn, so a busy moment of the machine falls on both.
        rmp_times.append(_median_ms(_play(rmp, _env(case.play, case.n, WALL_WARM, frames))))
        raylib_times.append(_median_ms(_play(raylib, _env(case.raylib[0], case.raylib[1],
                                                          WALL_WARM, frames))))
    base = statistics.median(raylib_times)
    ratio = statistics.median(rmp_times) / base if base > 0 else None
    return Line(rmp_ir, raylib_ir, round(ratio, 3) if ratio is not None else None,
                allocations(case, build),
                rmp_ms=statistics.median(rmp_times), raylib_ms=base)


def build_programs(build: Path, platform: str = "Memory") -> None:
    """The two programs, a release: for raylib's software renderer (Memory),
    the budget's and CI's, or for the desktop's OpenGL (Desktop), the
    report's on a machine with a GPU."""
    configure = ["cmake", "-S", str(ROOT), "-B", str(build), "-G", "Ninja",
                 "-DCMAKE_BUILD_TYPE=Release", "-DPRODUCTION_BUILD=ON",
                 f"-DPLATFORM={platform}", "-DRMP_PERF=ON"]
    if shutil.which("ninja") is None:
        configure = [a for a in configure if a not in ("-G", "Ninja")]
    for argv in (configure, ["cmake", "--build", str(build), "--target", "perf_rmp",
                             "perf_raylib"]):
        got = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True, errors="replace",
                             check=False)
        if got.returncode != 0:
            tail = "\n".join((got.stdout + got.stderr).splitlines()[-25:])
            raise Refused(f"`{' '.join(argv)}` failed:\n{tail}")


# --- the report: `rmp test perf` ---------------------------------------------
#
# What the suite's cases take on THIS machine, in a table: the framework's
# frame beside plain raylib's, on its GPU when it has one and on raylib's
# software renderer when it has not. A report, never a gate -- the budget is
# CI's (`rmp ci perf N`, which calls `run` above, always on the software
# renderer) -- and a game's as much as the framework's.

GPU_BUILD = "build/perf-gpu"
# A window a game opens, on a GPU, where the pixels cost next to nothing.
GPU_WINDOW = (1280, 720)
# Nothing waits for the screen: not the driver (Mesa reads vblank_mode,
# NVIDIA's __GL_SYNC_TO_VBLANK) and not the framework, whose [window] vsync
# and fps perf_rmp turns off when PERF_VSYNC_OFF says so.
GPU_ENV = {"vblank_mode": "0", "__GL_SYNC_TO_VBLANK": "0", "PERF_VSYNC_OFF": "1"}
# An OpenGL that draws on the processor: no GPU to measure, so the report
# plays raylib's own software renderer instead, the one CI measures.
SOFTWARE_GL = re.compile(r"llvmpipe|softpipe|swrast|swiftshader|lavapipe|software|"
                         r"basic render|gdi generic", re.I)
RLSW = "raylib's software renderer (rlsw)"
REPORT_ROUNDS = 5

# What each case plays, `{n}` its count and `{s}` the plural's s.
WHAT = {"static": "{n} square{s} that do{es} not move",
        "moving": "{n} square{s} that move{one} and bounce{one}",
        "orbit": "{n} square{s} circling a point, an Orbit each",
        "orbit_collide": "{n} squares circling and colliding (raylib checks none)",
        "behaviors3": "{n} squares, an Orbit, a counter and a turn each",
        "bunnymark": "{n} sprites that fall and bounce",
        "scenes": "1 000 squares over {n} scenes",
        "churn": "{n} squares, a sixtieth made and destroyed a frame",
        "ecs_bunnymark": "{n} sprites in arrays, one SpriteBatch",
        "ecs_grid": "{n} squares in arrays, paired by a Grid",
        "ui_menu": "a menu: a title and {n} button{s}",
        "ui_texts": "a menu of {n} line{s} of text",
        "map": "a map's layer of {n} x {n} tiles, one screen of it"}


@dataclasses.dataclass(frozen=True)
class Renderer:
    gpu: bool
    name: str  # the GPU's, as OpenGL says it, or RLSW
    why: str = ""  # why not a GPU, when it is not


def renderer_of(log: str) -> str | None:
    """The renderer raylib names when its window opens: `> Renderer: X`."""
    m = re.search(r"> Renderer:\s*(.+?)\s*$", log, re.M)
    return m.group(1) if m else None


def display_here(env=None, system: str = sys.platform) -> bool:
    """A window can open: always on Windows and macOS; on the rest, when
    there is an X or a Wayland display to open it on."""
    env = os.environ if env is None else env
    if system.startswith(("win", "darwin", "cygwin", "msys")):
        return True
    return bool(env.get("DISPLAY") or env.get("WAYLAND_DISPLAY"))


def detect_renderer(build: Path, skip_build: bool) -> Renderer:
    """The GPU when a desktop build opens a window on one; else raylib's
    software renderer, and why. RMP_PERF_RENDERER=software asks for the
    latter, =gpu for the desktop's OpenGL whatever draws it."""
    asked = os.environ.get("RMP_PERF_RENDERER", "")
    if asked not in ("", "auto", "gpu", "software"):
        raise Refused(f"RMP_PERF_RENDERER={asked!r}: say auto, gpu or software")
    if asked == "software":
        return Renderer(False, RLSW, "RMP_PERF_RENDERER=software")
    if not display_here():
        return Renderer(False, RLSW, "no display here: DISPLAY and WAYLAND_DISPLAY are empty")
    if not skip_build:
        try:
            build_programs(build, "Desktop")
        except Refused as e:
            return Renderer(False, RLSW, "the desktop build failed: "
                            + str(e).splitlines()[0])
    try:
        log = _play(build / "perf_raylib", {**_env("static", 1, 1, 2, GPU_WINDOW), **GPU_ENV,
                                            "PERF_LOG_INFO": "1"})
    except Refused:
        return Renderer(False, RLSW, "a window did not open")
    name = renderer_of(log)
    if name is None:
        return Renderer(False, RLSW, "raylib named no OpenGL renderer")
    if SOFTWARE_GL.search(name) and asked != "gpu":
        return Renderer(False, RLSW, f"the only OpenGL here is {name}, which draws on the "
                        "processor")
    return Renderer(True, name)


@dataclasses.dataclass(frozen=True)
class Run:
    ms: float  # the median frame
    window: str  # WxH, the one it drew in


def _wall(program: Path, case_name: str, n: int, frames: int,
          window: tuple[int, int], extra: dict[str, str]) -> Run:
    out = _play(program, {**_env(case_name, n, WALL_WARM, frames, window), **extra})
    return Run(_median_ms(out), _window(out))


def _ms(runs: list[Run]) -> float:
    return statistics.median(r.ms for r in runs)


def two_windows(case: str, runs: dict[str, list[Run]]) -> str | None:
    """Why the programs' times cannot be compared, when they drew in windows
    of more than one size: more pixels is a slower frame that is nobody's
    fault. The framework's window could be resized and raylib's not, and
    under a tiling window manager (i3) the first had twice the pixels."""
    sizes = {name: sorted({r.window for r in played}) for name, played in runs.items()}
    if len({size for of in sizes.values() for size in of}) == 1:
        return None
    return f"{case}: " + ", ".join(f"{name} at {' and '.join(of)}" for name, of in sizes.items())


def _said_two_windows(said: list[str]) -> None:
    if not said:
        return
    print("\n  WARNING: not the same window, so not the same pixels, and these times do not "
          "compare:")
    for line in said:
        print(f"    {line}")


def frames_for(case: Case) -> int:
    return SMALL_FRAMES if case.n < SMALL_CASE and case.play != "scenes" else WALL_FRAMES


def fps(ms: float) -> float:
    return 1000.0 / ms if ms > 0 else 0.0


def versus(ms: float, base: float) -> str:
    """How the framework's frame compares with another's: so much faster or
    slower, or the same within half a percent."""
    if base <= 0 or ms <= 0:
        return "-"
    change = 100.0 * (ms / base - 1)
    if abs(change) < 0.5:
        return "the same"
    return f"{abs(change):.1f} % {'slower' if change > 0 else 'faster'}"


def number(value: float) -> str:
    """1234567.8 as `1 234 568`: a space between thousands, as the docs write them."""
    return f"{value:,.0f}".replace(",", " ")


def ms_text(ms: float) -> str:
    return f"{ms:.3f}" if ms < 10 else f"{ms:.2f}"


def what(case: Case) -> str:
    one = case.n == 1
    return WHAT[case.play].format(n=number(case.n), s="" if one else "s",
                                  es="es" if one else "", one="s" if one else "")


def table(header: list[str], rows: list[list[str]], right: set[int]) -> list[str]:
    widths = [max(len(r[i]) for r in [header, *rows]) for i in range(len(header))]

    def line(cells):
        return "  " + "  ".join(c.rjust(w) if i in right else c.ljust(w)
                                for i, (c, w) in enumerate(zip(cells, widths))).rstrip()
    return [line(header), "  " + "  ".join("-" * w for w in widths), *map(line, rows)]


def _where(r: Renderer, window: tuple[int, int]) -> list[str]:
    if r.gpu:
        return [f"  renderer  the GPU: {r.name}", f"  window    {window[0]}x{window[1]}, "
                "vsync off, no frame cap"]
    return [f"  renderer  {RLSW}: {r.why}", f"  window    {window[0]}x{window[1]}"]


def _setting(skip_build: bool) -> tuple[Renderer, Path, tuple[int, int], dict[str, str]]:
    r = detect_renderer(ROOT / GPU_BUILD, skip_build)
    if r.gpu:
        return r, ROOT / GPU_BUILD, GPU_WINDOW, GPU_ENV
    if not skip_build:
        print(f"== building {BUILD} (release, PLATFORM=Memory)")
        build_programs(ROOT / BUILD)
    return r, ROOT / BUILD, WINDOW, {}


def report(groups: list[int], skip_build: bool) -> int:
    r, build, window, extra = _setting(skip_build)
    chosen = [c for c in CASES if c.group in groups]
    print("\n".join(["", "  The suite on this machine: the framework's frame beside plain "
                     "raylib's, each case", f"  played {REPORT_ROUNDS} times in turn, the "
                     "median frame of each run, the median of those.", *_where(r, window), ""]))
    rows, apart = [], []
    for case in chosen:
        mine, theirs = [], []
        for _ in range(REPORT_ROUNDS):
            mine.append(_wall(build / "perf_rmp", case.play, case.n, frames_for(case), window,
                              extra))
            theirs.append(_wall(build / "perf_raylib", case.raylib[0], case.raylib[1],
                                frames_for(case), window, extra))
        rmp_ms, raylib_ms = _ms(mine), _ms(theirs)
        apart.append(two_windows(case.name, {"rmp": mine, "raylib": theirs}))
        rows.append([case.name, what(case), ms_text(rmp_ms), number(fps(rmp_ms)),
                     ms_text(raylib_ms), number(fps(raylib_ms)), versus(rmp_ms, raylib_ms)])
        print(f"  ...       {case.name}", flush=True)
    print("")
    print("\n".join(table(["case", "what", "rmp ms", "FPS", "raylib ms", "FPS",
                           "rmp against raylib"], rows, {2, 3, 4, 5})))
    _said_two_windows([a for a in apart if a])
    print("\n  A report, not a check: the budget is CI's (`rmp ci perf N`, the software "
          "renderer).")
    return 0


# --- the comparison: `rmp test perf bench` -----------------------------------
#
# raylib 6.2 as released, raylib as the framework ships it (its patches for
# speed), and the framework -- its objects and rmp::ecs -- on the same machine
# and renderer, each with and without collisions. raylib 6.2 is downloaded once, pinned by sha256, into
# build/perf-upstream/, and built by its own CMake (a release, with link-time
# optimisation); RMP_PERF_UPSTREAM names a copy already on this machine.

BENCH = ("static_1000", "static_10000", "orbit_10000", "orbit_collide_1000",
         "orbit_collide_5000", "bunnymark_10000", "ecs_bunnymark_10000",
         "ecs_bunnymark_100000", "ecs_grid_10000")
UPSTREAM_VERSION = "6.2"
UPSTREAM_URL = f"https://github.com/raysan5/raylib/archive/refs/tags/{UPSTREAM_VERSION}.tar.gz"
# The tarball's sha256, read on 2026-12-20 (`curl -sL UPSTREAM_URL |
# sha256sum`). A download that is not it is never extracted or built.
UPSTREAM_SHA256 = "df7a13129b1bec9e73a6962efff170beba310ee6eab8f94cd000b7316b4db5ee"
UPSTREAM_BUILD = "build/perf-upstream"

UPSTREAM_CMAKE = """\
# Written by tools/perf_check.py: raylib {version} as released, and the suite's
# plain raylib program built against it.
cmake_minimum_required(VERSION 3.25)
project(perf_upstream C)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("{tree}" raylib)
add_executable(perf_raylib "{perf}/perf_raylib.c")
target_link_libraries(perf_raylib PRIVATE raylib)
if(NOT MSVC)
  target_link_libraries(perf_raylib PRIVATE m)
endif()
target_compile_definitions(perf_raylib PRIVATE RMP_PERF_RESOURCES="{perf}/resources/")
"""


def _safe_members(archive: tarfile.TarFile):
    """Every file under the archive's one top folder, that folder taken off;
    a path that climbs out, or a link, refuses the whole archive."""
    for m in archive.getmembers():
        parts = Path(m.name).parts
        if m.name.startswith("/") or ".." in parts or m.islnk() or m.issym():
            raise Refused(f"the raylib {UPSTREAM_VERSION} archive holds {m.name!r}: not extracted")
        if len(parts) < 2:
            continue
        m.name = str(Path(*parts[1:]))
        yield m


def fetch_upstream(work: Path, url: str = UPSTREAM_URL, sha256: str = UPSTREAM_SHA256,
                   opener=urllib.request.urlopen) -> Path:
    """raylib 6.2's sources, downloaded once and checked: the tarball's
    sha256 against the pin, before anything in it is read."""
    tree = work / f"raylib-{UPSTREAM_VERSION}"
    stamp = tree / ".rmp-sha256"
    if sha256 and stamp.is_file() and stamp.read_text(encoding="utf-8").strip() == sha256:
        return tree
    if not sha256:
        raise Refused(f"no sha256 is pinned for raylib {UPSTREAM_VERSION} (UPSTREAM_SHA256 in "
                      "tools/perf_check.py), so nothing is downloaded; RMP_PERF_UPSTREAM can "
                      "name a copy already on this machine")
    work.mkdir(parents=True, exist_ok=True)
    archive = work / f"raylib-{UPSTREAM_VERSION}.tar.gz"
    print(f"== downloading raylib {UPSTREAM_VERSION} ({url})")
    digest = hashlib.sha256()
    try:
        with opener(url, timeout=120) as got, archive.open("wb") as out:
            while chunk := got.read(1 << 16):
                digest.update(chunk)
                out.write(chunk)
    except OSError as e:
        archive.unlink(missing_ok=True)
        raise Refused(f"could not download raylib {UPSTREAM_VERSION} ({url}): {e}")
    if digest.hexdigest() != sha256:
        archive.unlink(missing_ok=True)
        raise Refused(f"the raylib {UPSTREAM_VERSION} download's sha256 is {digest.hexdigest()},"
                      f" not the pinned {sha256}: it was not extracted, built or run")
    shutil.rmtree(tree, ignore_errors=True)
    with tarfile.open(archive) as tar:
        tar.extractall(tree, members=list(_safe_members(tar)))
    stamp.write_text(sha256 + "\n", encoding="utf-8")
    return tree


def upstream_source() -> Path:
    named = os.environ.get("RMP_PERF_UPSTREAM", "")
    if named:
        tree = Path(named).expanduser().resolve()
        if not (tree / "src" / "raylib.h").is_file() or not (tree / "CMakeLists.txt").is_file():
            raise Refused(f"RMP_PERF_UPSTREAM={named}: not raylib's sources (no src/raylib.h "
                          "beside a CMakeLists.txt)")
        return tree
    return fetch_upstream(ROOT / UPSTREAM_BUILD)


def build_upstream(tree: Path, platform: str) -> Path:
    work = ROOT / UPSTREAM_BUILD / platform.lower()
    project = work / "project"
    project.mkdir(parents=True, exist_ok=True)
    (project / "CMakeLists.txt").write_text(UPSTREAM_CMAKE.format(
        version=UPSTREAM_VERSION, tree=tree.as_posix(),
        perf=(ROOT / "tests" / "perf").as_posix()), encoding="utf-8")
    out = work / "out"
    configure = ["cmake", "-S", str(project), "-B", str(out), "-G", "Ninja",
                 "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON",
                 f"-DPLATFORM={platform}", "-DBUILD_EXAMPLES=OFF", "-DGLFW_BUILD_WAYLAND=OFF"]
    if shutil.which("ninja") is None:
        configure = [a for a in configure if a not in ("-G", "Ninja")]
    for argv in (configure, ["cmake", "--build", str(out), "--target", "perf_raylib"]):
        got = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True, errors="replace",
                             check=False)
        if got.returncode != 0:
            tail = "\n".join((got.stdout + got.stderr).splitlines()[-25:])
            raise Refused(f"raylib {UPSTREAM_VERSION}: `{' '.join(argv)}` failed:\n{tail}")
    exe = out / ("perf_raylib.exe" if os.name == "nt" else "perf_raylib")
    if not exe.is_file():
        raise Refused(f"raylib {UPSTREAM_VERSION}'s build made no {exe}")
    return exe


def bench(skip_build: bool) -> int:
    r, build, window, extra = _setting(skip_build)
    tree = upstream_source()
    platform = "Desktop" if r.gpu else "Memory"
    if skip_build:
        upstream = ROOT / UPSTREAM_BUILD / platform.lower() / "out" / "perf_raylib"
    else:
        print(f"== building raylib {UPSTREAM_VERSION} ({tree}, PLATFORM={platform})")
        upstream = build_upstream(tree, platform)
    print("\n".join(["", f"  raylib {UPSTREAM_VERSION} as released, raylib as the framework "
                     "ships it, and the framework,", f"  each case played {REPORT_ROUNDS} times "
                     "in turn, the median frame of each run, the median of those.",
                     *_where(r, window), ""]))
    by_name = {c.name: c for c in CASES}
    rows, apart = [], []
    for name in BENCH:
        case = by_name[name]
        released, ours, mine = [], [], []
        for _ in range(REPORT_ROUNDS):
            released.append(_wall(upstream, case.raylib[0], case.raylib[1], frames_for(case),
                                  window, extra))
            ours.append(_wall(build / "perf_raylib", case.raylib[0], case.raylib[1],
                              frames_for(case), window, extra))
            mine.append(_wall(build / "perf_rmp", case.play, case.n, frames_for(case), window,
                              extra))
        up, our, rmp_ms = _ms(released), _ms(ours), _ms(mine)
        apart.append(two_windows(name, {f"raylib {UPSTREAM_VERSION}": released,
                                        "raylib in rmp": ours, "rmp": mine}))
        rows.append([name, what(case), ms_text(up), ms_text(our), ms_text(rmp_ms),
                     number(fps(rmp_ms)), versus(rmp_ms, up), versus(rmp_ms, our)])
        print(f"  ...       {name}", flush=True)
    print("")
    print("\n".join(table(["case", "what", f"raylib {UPSTREAM_VERSION} ms", "raylib in rmp ms",
                           "rmp ms", "rmp FPS", f"rmp against {UPSTREAM_VERSION}",
                           "rmp against raylib in rmp"], rows, {2, 3, 4, 5})))
    _said_two_windows([a for a in apart if a])
    print(f"\n  raylib {UPSTREAM_VERSION}: {tree}")
    return 0


def commit() -> str:
    """The commit measured: git's, or the CI's own word for it where git cannot
    read the checkout (a container's user is not its owner: "dubious
    ownership")."""
    got = subprocess.run(["git", "rev-parse", "--short=7", "HEAD"], cwd=ROOT,
                         capture_output=True, text=True, check=False)
    sha = got.stdout.strip() or os.environ.get("GITHUB_SHA", "")[:7] or \
        os.environ.get("CI_COMMIT_SHORT_SHA", "")
    return sha or "unknown"


def machine(cpuinfo: Path = Path("/proc/cpuinfo")) -> str:
    """The processor this run measured on, for the log: the wall ratio is not
    the same on every model a hosted runner can be (2026-12-19: one case 1.18
    on a runner and 1.60 on another, with the same instructions), so a red
    ratio names the machine that gave it. "unknown" where there is no
    /proc/cpuinfo or it names no model (macOS, the BSDs)."""
    try:
        text = cpuinfo.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return "unknown"
    models = [ln.split(":", 1)[1].strip() for ln in text.splitlines()
              if ln.split(":", 1)[0].strip() == "model name" and ":" in ln]
    if not models or not models[0]:
        return "unknown"
    return f"{models[0]}, {len(models)} processors"


def same_picture(case: Case, build: Path, work: Path | None = None) -> str | None:
    """Why the framework's frame of an rmp::ecs case is not the one plain
    raylib's program draws, or None when it is, byte for byte. Those cases
    draw what perf_raylib.c draws, so that the two count the same pixels: one
    drawn in the scene's screen space showed a corner of the world at two and
    a half times the size, and its instructions (frames 10 to 30) and its time
    (frames 30 to 270) were two other pictures than raylib's -- 1.40 times
    raylib's instructions and 0.79 times its time. The last measured frame of
    both, read as raw RGBA (PERF_PICTURE)."""
    with tempfile.TemporaryDirectory() as tmp:
        place = Path(work or tmp)
        shots = []
        for program, name, n in ((build / "perf_raylib", case.raylib[0], case.raylib[1]),
                                 (build / "perf_rmp", case.play, case.n)):
            shot = place / f"{program.name}-{name}.raw"
            _play(program, {**_env(name, n, CALLGRIND_WARM, CALLGRIND_FRAMES),
                            "PERF_PICTURE": str(shot)})
            if not shot.is_file():
                return f"{program.name} {name} wrote no picture (PERF_PICTURE)"
            shots.append(shot.read_bytes())
    raylib, ours = shots
    if len(raylib) != len(ours):
        return f"the pictures are {len(raylib)} and {len(ours)} bytes"
    differ = sum(1 for i in range(0, len(ours), 4) if raylib[i:i + 4] != ours[i:i + 4])
    if differ:
        return (f"{differ} of {len(ours) // 4} pixels differ from plain raylib's "
                f"{case.raylib[0]} {case.raylib[1]}: the two count other pixels")
    return None


def run(groups: list[int], build: Path, skip_build: bool, summary: Path | None) -> int:
    problems = check_file()
    if problems:
        for p in problems:
            print(f"FAIL: {p}")
        return 1
    with_ir = shutil.which("valgrind") is not None
    if not with_ir:
        if os.environ.get("RMP_REQUIRE_VALGRIND") == "1":
            print("FAIL: valgrind is not on PATH, and RMP_REQUIRE_VALGRIND=1: the instructions "
                  "cannot be counted (the pinned image has it)")
            return 1
        print("note: no valgrind here: the wall time only; the instructions are measured where "
              "valgrind is (the pinned image)")
    gate_ir = IMAGE_MANIFEST.is_file() or os.environ.get("RMP_PERF_STRICT") == "1"
    if with_ir and not gate_ir:
        print("note: not the pinned image: the instructions are printed, not held to their "
              "lines (they were measured there)")
    if not skip_build:
        print(f"== building {BUILD} (release, PLATFORM=Memory)")
        build_programs(build)
    print(f"PERF_MACHINE {machine()}")
    budget = read_budget()
    chosen = [c for c in CASES if c.group in groups]
    sha = commit()
    rows, failed = [], False
    for case in chosen:
        if case.play.startswith("ecs_"):
            differs = same_picture(case, build)
            print(f"PERF_PICTURE {case.name} " + (differs or "the same as plain raylib's"))
            if differs is not None:
                print(f"FAIL: {case.name}: {differs}")
                failed = True
        new = measure(case, build, with_ir)
        new.commit = sha
        old = budget[case.name]
        judged = new if gate_ir else Line(None, None, new.ratio, None)
        level, said = verdict(case.name, old, judged)
        print(f"PERF_LINE {format_line(case.name, new)}")
        print(f"PERF_TIME {case.name} rmp_ms={new.rmp_ms:.4f} raylib_ms={new.raylib_ms:.4f}")
        for s in said:
            print(f"{'FAIL' if level == 'fail' else 'WARNING'}: {s}")
            if level == "warn" and os.environ.get("GITHUB_ACTIONS") == "true":
                print(f"::warning title=perf::{s}")
        failed |= level == "fail"
        rows.append((case, old, new, level))
    text = summary_markdown(rows, groups)
    if summary is not None:
        with summary.open("a", encoding="utf-8") as f:
            f.write(text)
    print("PASS" if not failed else "FAIL: a case went past its line (above)")
    return 1 if failed else 0


def summary_markdown(rows, groups) -> str:
    out = [f"### Performance, group{'s' if len(groups) > 1 else ''} "
           f"{', '.join(map(str, groups))}", "",
           "| case | rmp instructions/frame | line | raylib | rmp ms | raylib ms | wall ratio "
           "| line | allocations | line | |",
           "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|"]
    for case, old, new, level in rows:
        def show(v, spec):
            return "?" if v is None else format(v, spec)
        out.append(f"| {case.name} | {show(new.rmp_ir, ',d')} | {show(old.rmp_ir, ',d')} | "
                   f"{show(new.raylib_ir, ',d')} | {show(new.rmp_ms, '.3f')} | "
                   f"{show(new.raylib_ms, '.3f')} | {show(new.ratio, '.3f')} | "
                   f"{show(old.ratio, '.3f')} | {show(new.allocs, 'd')} | "
                   f"{show(old.allocs, 'd')} | {level} |")
    return "\n".join(out) + "\n\n"


def update(source: str, path: Path = BUDGET) -> int:
    text = sys.stdin.read() if source == "-" else Path(source).read_text(encoding="utf-8")
    found: dict[str, str] = {}
    for raw in text.splitlines():
        # A log line may carry the runner's timestamp before it.
        m = re.search(r"PERF_LINE (\S.*)$", raw)
        if m and LINE.match(m.group(1)):
            found[m.group(1).split()[0]] = m.group(1).rstrip()
    if not found:
        print("FAIL: no PERF_LINE in what was given: hand it a perf run's log")
        return 1
    lines = path.read_text(encoding="utf-8").splitlines()
    names = {c.name for c in CASES}
    out, seen = [], set()
    for text_line in lines:
        name = text_line.split()[0] if text_line.strip() and not text_line.startswith("#") else ""
        if name in found:
            out.append(found[name])
            seen.add(name)
        else:
            out.append(text_line)
    for name, text_line in found.items():
        if name not in seen and name in names:
            out.append(text_line)
    path.write_text("\n".join(out) + "\n", encoding="utf-8")
    print(f"updated {len(found)} line(s) of {path.name}")
    return 0


def list_groups() -> None:
    for g in range(GROUPS):
        names = [c.name for c in CASES if c.group == g]
        print(f"{g}: {' '.join(names)}")


def parse_groups(words: list[str]) -> list[int]:
    if not words:
        return list(range(GROUPS))
    groups = []
    for position, word in enumerate(words, start=1):
        if not word.isdigit() or not 0 <= int(word) < GROUPS:
            raise Refused(f"group {position} is {word!r}: a group is a number from 0 to "
                          f"{GROUPS - 1} (`rmp test perf --list` says which cases each has)")
        if int(word) in groups:
            raise Refused(f"group {word} is named twice")
        groups.append(int(word))
    return groups


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--check-file", action="store_true")
    parser.add_argument("--update", metavar="FILE")
    parser.add_argument("--build", default=BUILD)
    parser.add_argument("--no-build", action="store_true")
    parser.add_argument("--summary", metavar="FILE")
    parser.add_argument("command", nargs="?")
    parser.add_argument("groups", nargs="*")
    args = parser.parse_args(argv)
    try:
        if args.list:
            list_groups()
            return 0
        if args.check_file:
            problems = check_file()
            for p in problems:
                print(f"FAIL: {p}")
            if not problems:
                print(f"ok    {len(CASES)} cases in {GROUPS} groups, a line each")
            return 1 if problems else 0
        if args.update:
            return update(args.update)
        if args.command == "report":
            if args.groups == ["bench"]:
                return bench(args.no_build)
            if "bench" in args.groups:
                raise Refused("`report bench` takes no group: it plays its own cases")
            return report(parse_groups(args.groups), args.no_build)
        if args.command != "run":
            raise Refused("say `run [GROUP...]`, `report [GROUP...|bench]`, `--list`, "
                          "`--check-file` or `--update FILE|-`")
        summary = Path(args.summary) if args.summary else (
            Path(os.environ["GITHUB_STEP_SUMMARY"]) if os.environ.get("GITHUB_STEP_SUMMARY")
            else None)
        return run(parse_groups(args.groups), ROOT / args.build, args.no_build, summary)
    except Refused as e:
        print(f"FAIL: {e}")
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
