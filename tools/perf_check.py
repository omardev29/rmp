#!/usr/bin/env python3
"""The performance suite: what the framework costs over plain raylib, held to
a budget like the size of a binary (Omar, 2026-12-17).

Every case is played twice -- by tests/perf/perf_rmp.cpp, the way a game
writes it, and by tests/perf/perf_raylib.c, the same thing in plain raylib --
in a release built for raylib's software renderer (PLATFORM=Memory): no GPU,
no window, the same run on every runner. Two measures, and both decide:

  instructions  callgrind counts the instructions of the measured frames:
                almost the same on any machine, so its line is held as
                tight as a binary's size -- within 1.5 % in silence, up to
                10 % with a warning, past that a failure, either way (a line
                that is too high hides the next growth).
  time          the framework's frame time over raylib's, played in turn on
                the same runner: the time each thread ran, not the wall
                clock, and the fastest of five medians (Omar, 2026-12-19),
                so a machine busy with somebody else adds to neither. A
                warning from 10 % over its line, a failure from 25 %; under
                it, a warning that the line is stale.

tools/perf_budget.txt holds a line per case. The cases are split into eight
groups that share nothing, one CI runner each:

  perf_check.py --list              the groups and their cases
  perf_check.py run [GROUP...]      build, measure, compare (every group)
  perf_check.py --check-file        the budget file against the cases
  perf_check.py --update FILE|-     the PERF_LINE lines of a run's log as the
                                    new budget (gh run view RUN --log | ... -)

`rmp test perf [GROUP...]` and `rmp ci perf GROUP` call `run`. The
instructions are gated only inside the pinned image, where the lines were
measured; elsewhere they are printed. Without valgrind they are not measured
at all, which CI refuses (RMP_REQUIRE_VALGRIND=1).
"""

from __future__ import annotations

import argparse
import dataclasses
import os
import re
import shutil
import subprocess
import sys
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
# same every run, so a few frames say it; a clock wants more.
CALLGRIND_WARM, CALLGRIND_FRAMES = 10, 20
WALL_WARM, WALL_FRAMES, WALL_REPEATS = 30, 240, 5
# A case of fewer objects than this plays more frames for the clock: a frame
# of a hundred squares is 0.06 ms, and 240 of them were too short a run for the
# machine's noise to even out -- moving_100 read 0.91x on one runner and 1.30x on
# another, both at the same instructions.
SMALL_CASE, SMALL_FRAMES = 1000, 1200

# The margins (Omar, 2026-12-17).
IR_QUIET, IR_FAIL = 1.5, 10.0
WALL_WARN, WALL_FAIL = 10.0, 25.0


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
    return out


CASES = _cases()


@dataclasses.dataclass
class Line:
    rmp_ir: int | None  # instructions a frame, perf_rmp; None for `?`
    raylib_ir: int | None
    ratio: float | None  # frame time (the thread's), perf_rmp over perf_raylib
    commit: str = ""
    # The medians behind the ratio, in milliseconds a frame: printed and put in
    # the summary, never in the budget (they are the runner's, not the code's).
    rmp_ms: float | None = dataclasses.field(default=None, compare=False)
    raylib_ms: float | None = dataclasses.field(default=None, compare=False)


LINE = re.compile(r"^(?P<name>[a-z0-9_]+)\s+(?P<rmp>\d+|\?)\s+(?P<raylib>\d+|\?)\s+"
                  r"(?P<ratio>\d+\.\d+|\?)(?:\s+#\s*measured at (?P<commit>\S+))?\s*$")


class Refused(Exception):
    """A sentence for the user, never a traceback."""


def read_budget(path: Path = BUDGET) -> dict[str, Line]:
    lines: dict[str, Line] = {}
    for number, text in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        if not text.strip() or text.lstrip().startswith("#"):
            continue
        m = LINE.match(text)
        if not m:
            raise Refused(f"{path.name}:{number}: not `case rmp_ir raylib_ir ratio  # measured "
                          f"at <commit>`: {text!r}")
        name = m["name"]
        if name in lines:
            raise Refused(f"{path.name}:{number}: {name} has a second line")

        def num(v, kind):
            return None if v == "?" else kind(v)

        lines[name] = Line(num(m["rmp"], int), num(m["raylib"], int), num(m["ratio"], float),
                           m["commit"] or "")
    return lines


def format_line(name: str, line: Line) -> str:
    def show(v, spec):
        return "?" if v is None else format(v, spec)

    text = (f"{name:<22} {show(line.rmp_ir, 'd'):>12} {show(line.raylib_ir, 'd'):>12} "
            f"{show(line.ratio, '.3f'):>7}")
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
            said.append(f"{case}: no time ratio on its line (`?`): write "
                        f"{new.ratio:.3f} there")
        else:
            change = 100.0 * (new.ratio - old.ratio) / old.ratio
            if change > WALL_FAIL:
                worse("fail")
                said.append(f"{case}: the framework takes {new.ratio:.3f}x raylib's time, "
                            f"against a line of {old.ratio:.3f}x ({change:+.1f} %, past "
                            f"{WALL_FAIL:g} %)")
            elif change > WALL_WARN:
                worse("warn")
                said.append(f"{case}: {new.ratio:.3f}x raylib's time against {old.ratio:.3f}x "
                            f"({change:+.1f} %)")
            elif change < -WALL_WARN:
                worse("warn")
                said.append(f"{case}: {new.ratio:.3f}x raylib's time against {old.ratio:.3f}x "
                            f"({change:+.1f} %): the line may be stale")
    return worst, said


# --- measuring -------------------------------------------------------------

def _env(case_name: str, n: int, warm: int, frames: int) -> dict[str, str]:
    env = dict(os.environ)
    env.update({"PERF_CASE": case_name, "PERF_N": str(n), "PERF_WARM": str(warm),
                "PERF_FRAMES": str(frames), "PERF_WIDTH": str(WINDOW[0]),
                "PERF_HEIGHT": str(WINDOW[1]),
                # The smoke test's fixed 1/60 s step and its window size: the
                # same run every time.
                "RAY_TEST_MAX_FRAMES": str(warm + frames + 1000),
                "RAY_TEST_WINDOW": f"{WINDOW[0]}x{WINDOW[1]}"})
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
    # The fastest of the five, each program's own (Omar, 2026-12-19): a
    # neighbour on the machine only ever adds time, and the median of five
    # kept a run that two slow rounds had set -- the same instructions
    # measured 1.18 times raylib's frame on one runner and 1.60 on another.
    base = min(raylib_times)
    ratio = min(rmp_times) / base if base > 0 else None
    return Line(rmp_ir, raylib_ir, round(ratio, 3) if ratio is not None else None,
                rmp_ms=min(rmp_times), raylib_ms=base)


def build_programs(build: Path) -> None:
    configure = ["cmake", "-S", str(ROOT), "-B", str(build), "-G", "Ninja",
                 "-DCMAKE_BUILD_TYPE=Release", "-DPRODUCTION_BUILD=ON", "-DPLATFORM=Memory",
                 "-DRMP_PERF=ON"]
    if shutil.which("ninja") is None:
        configure = [a for a in configure if a not in ("-G", "Ninja")]
    for argv in (configure, ["cmake", "--build", str(build), "--target", "perf_rmp",
                             "perf_raylib"]):
        got = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True, errors="replace",
                             check=False)
        if got.returncode != 0:
            tail = "\n".join((got.stdout + got.stderr).splitlines()[-25:])
            raise Refused(f"`{' '.join(argv)}` failed:\n{tail}")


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
    """The processor this run measured on, for the log: the time ratio was
    not the same from one hosted runner to the next (2026-12-19: one case
    1.18 on a runner and 1.60 on another, with the same instructions), so a
    red ratio names the machine that gave it. "unknown" where there is no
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
        print("note: no valgrind here: the time only; the instructions are measured where "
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
        new = measure(case, build, with_ir)
        new.commit = sha
        old = budget[case.name]
        judged = new if gate_ir else Line(None, None, new.ratio)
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
           "| case | rmp instructions/frame | line | raylib | rmp ms | raylib ms | time ratio "
           "| line | |",
           "|---|---:|---:|---:|---:|---:|---:|---:|---|"]
    for case, old, new, level in rows:
        def show(v, spec):
            return "?" if v is None else format(v, spec)
        out.append(f"| {case.name} | {show(new.rmp_ir, ',d')} | {show(old.rmp_ir, ',d')} | "
                   f"{show(new.raylib_ir, ',d')} | {show(new.rmp_ms, '.3f')} | "
                   f"{show(new.raylib_ms, '.3f')} | {show(new.ratio, '.3f')} | "
                   f"{show(old.ratio, '.3f')} | {level} |")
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
        if args.command != "run":
            raise Refused("say `run [GROUP...]`, `--list`, `--check-file` or `--update FILE|-`")
        summary = Path(args.summary) if args.summary else (
            Path(os.environ["GITHUB_STEP_SUMMARY"]) if os.environ.get("GITHUB_STEP_SUMMARY")
            else None)
        return run(parse_groups(args.groups), ROOT / args.build, args.no_build, summary)
    except Refused as e:
        print(f"FAIL: {e}")
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
