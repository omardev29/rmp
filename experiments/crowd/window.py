#!/usr/bin/env python3
"""Does `rmp test perf bench` compare windows of two sizes?

The framework's window can be resized and plain raylib's cannot, so a tiling
window manager may stretch the first over the screen and leave the second at
1280x720: more pixels, and a slower frame that is not the framework's. Each
case here is played by plain raylib (ours, patched), by the framework as the
bench plays it today, and by the framework in a window nobody can resize.

    experiments/crowd/window.py              the GPU the desktop uses
    prime-run experiments/crowd/window.py    the other one
"""
import re
import statistics
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import perf_check as perf  # noqa: E402

CASES = ("static_1000", "static_10000", "orbit_10000", "ecs_bunnymark_10000",
         "ecs_bunnymark_100000", "ecs_grid_10000")
ROUNDS = 3


def main() -> int:
    build = ROOT / perf.GPU_BUILD
    subprocess.run([sys.executable, "tools/configure.py"], cwd=ROOT, check=True,
                   stdout=subprocess.DEVNULL)
    print("== building (a minute or so the first time)", flush=True)
    perf.build_programs(build, "Desktop")
    by_name = {c.name: c for c in perf.CASES}
    fixed = {**perf.GPU_ENV, "RMP_PROBE_FIXED_WINDOW": "1"}
    rows = []
    for name in CASES:
        c = by_name[name]
        frames = perf.frames_for(c)
        ways = [("perf_raylib", *c.raylib, perf.GPU_ENV), ("perf_rmp", c.play, c.n, perf.GPU_ENV),
                ("perf_rmp", c.play, c.n, fixed)]
        ms, size = [[] for _ in ways], ["?"] * len(ways)
        for _ in range(ROUNDS):
            for i, (program, play, n, extra) in enumerate(ways):
                env = {**perf._env(play, n, perf.WALL_WARM, frames, perf.GPU_WINDOW), **extra}
                out = perf._play(build / program, env)
                ms[i].append(perf._median_ms(out))
                size[i] = re.search(r"PERF_WINDOW (\S+)", out).group(1)
        rows.append([name, *(f"{statistics.median(m):.3f} ({s})" for m, s in zip(ms, size))])
        print(f"  ...  {name}", flush=True)
    info = perf._play(build / "perf_raylib",
                      {**perf._env("static", 1, 1, 2, perf.GPU_WINDOW), **perf.GPU_ENV,
                       "PERF_LOG_INFO": "1"})
    gpu = re.search(r"Renderer:\s*(.+)", info)
    print(f"\n{gpu.group(1) if gpu else 'renderer unknown'}: ms a frame (the window's size)\n")
    print("\n".join(perf.table(["case", "raylib in rmp", "rmp, as the bench plays it",
                                "rmp, window fixed"], rows, {1, 2, 3})))
    return 0


if __name__ == "__main__":
    sys.exit(main())
