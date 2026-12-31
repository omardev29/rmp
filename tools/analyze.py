#!/usr/bin/env python3
"""A game's own code read for mistakes, without running it: clang-tidy's half of
`rmp analyze`. cppcheck's is tools/cppcheck_check.sh.

    python3 tools/analyze.py tidy    clang-tidy, with clang's static analyzer in it
    python3 tools/analyze.py csa     the static analyzer alone: what goes wrong along
                                     one path through a function

It is for a game and for nothing else: what it reads is src/, include/ and
tests/game/, and never src/rmp/, include/rmp/ or thirdparty/, which are the
framework's to check and which its CI has checked (is_the_games()). What it asks for
is .clang-tidy, at the top of the game, which is the game's to change.

The flags are the ones the game is built with, from the `lint` preset (build/lint,
configured and never built), less what only another compiler knows. A file is read
once, whichever programs it is in, and as many at a time as there are processors.

A finding is printed as clang-tidy says it, with the steps that lead there, and fails.
One that is not a mistake is said on its line: `// NOLINT(check): why`.

Exit: 0 nothing found, or no clang-tidy here, which it says --
RMP_REQUIRE_CLANG_TIDY=1, as CI sets it, makes that a failure; 1 a finding, or a file
that clang-tidy could not read.
"""

from __future__ import annotations

import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
DATABASE = REPO / "build/lint/compile_commands.json"

SAID = re.compile(r"^(?P<file>.+?):(?P<line>\d+):(?P<col>\d+): (?P<kind>warning|error|fatal error): "
                  r"(?P<message>.*?)(?: \[(?P<check>[\w.,-]+)\])?$")

# What gcc or a linker is told and clang refuses, as .clangd takes them out for the editor.
NOT_CLANGS = ("-fmodules-ts", "-fmodule-mapper=", "-fdeps-format=", "-fno-fat-lto-objects",
              "-flto", "-fconcepts-diagnostics-depth=", "-Werror")

# And what clang is told beside it, as .clangd does: that a warning it does not know is
# gcc's, and that Visual Studio's C++ library may be newer than the clang that reads it --
# "STL1000: Unexpected compiler version" on the first line of every file otherwise.
FOR_CLANG = ("-Wno-unknown-warning-option", "-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH")


def is_the_games(path: str) -> bool:
    """Whether a file, named from the top of the project, is the player's own code."""
    if path.startswith(("src/rmp/", "include/rmp/")):
        return False
    return path.startswith(("src/", "include/", "tests/game/"))


def relative(path: str, folder: str = "") -> str:
    full = os.path.normpath(os.path.join(REPO, folder, path))
    try:
        return Path(full).relative_to(REPO).as_posix()
    except ValueError:
        return Path(full).as_posix()


# Clang's lifetime analysis, by the version that is
# asked, as CMakeLists.txt does for a build: an ordinary warning from 23, experimental
# and behind two flags in 22, and nothing before, where a flag it does not know would be
# refused. The one part left out is 23's warning about a container that changed under a
# view of it: experimental, and wrong each of the 26 times it spoke about the framework.
def lifetime_flags(major: int) -> list[str]:
    if major >= 23:
        return ["-Wlifetime-safety", "-Wno-lifetime-safety-invalidation"]
    if major == 22:
        return ["-Xclang", "-fexperimental-lifetime-safety", "-Wexperimental-lifetime-safety"]
    return []


def tidy_version() -> str:
    got = subprocess.run(["clang-tidy", "--version"], capture_output=True, text=True)
    found = re.search(r"version (\d+(?:\.\d+)*)", got.stdout)
    return found[1] if found else ""


def commands(database: str) -> dict[str, dict]:
    """{file: its compile command} for the game's own files, each once, without the
    flags clang does not know."""
    kept: dict[str, dict] = {}
    for entry in json.loads(database):
        name = relative(entry["file"], entry.get("directory", ""))
        if name in kept or not is_the_games(name):
            continue
        argv = entry.get("arguments") or shlex.split(entry["command"], posix=os.name != "nt")
        argv = [a for a in argv if not a.startswith(NOT_CLANGS)]
        kept[name] = {"directory": entry.get("directory", str(REPO)), "file": entry["file"],
                      "arguments": argv}
    return kept


class Finding:
    """One thing clang-tidy says, whole: its line, the code under it and the notes."""

    def __init__(self, file: str, line: int, col: int, check: str, first: str):
        self.key = (file, line, col, check)
        self.lines = [first]


def findings(output: str) -> tuple[list[Finding], list[str]]:
    """(what is said about the game's code, why a file could not be read)."""
    found: list[Finding] = []
    unread: list[str] = []
    last: Finding | None = None
    for raw in output.splitlines():
        m = SAID.match(raw)
        if m is None:
            if last is not None:
                last.lines.append(raw.replace(f"{REPO}{os.sep}", ""))
            continue
        file = relative(m["file"])
        said = f"{file}:{m['line']}:{m['col']}: {m['message']}"
        last = None
        if m["kind"] != "warning" and m["check"] in (None, "clang-diagnostic-error"):
            unread.append(said)
        elif is_the_games(file):
            last = Finding(file, int(m["line"]), int(m["col"]), m["check"] or "clang-tidy",
                           f"{said} [{m['check'] or 'clang-tidy'}]")
            found.append(last)
    return found, unread


def analyzer_checks() -> list[str]:
    """The static analyzer's checks that .clang-tidy has on."""
    got = subprocess.run(["clang-tidy", "--list-checks"], cwd=REPO, capture_output=True, text=True)
    return re.findall(r"^\s+(clang-analyzer-[\w.-]+)$", got.stdout, re.M)


def main(argv: list[str]) -> int:
    if len(argv) != 1 or argv[0] not in ("tidy", "csa"):
        print("usage: analyze.py tidy | csa")
        return 2
    if shutil.which("clang-tidy") is None:
        if os.environ.get("RMP_REQUIRE_CLANG_TIDY") == "1":
            print("FAIL: clang-tidy is not on PATH, and this job requires it (RMP_REQUIRE_CLANG_TIDY=1)")
            return 1
        print("  skip  clang-tidy is not installed: `rmp doctor` says what gives it")
        return 0
    # Shown only when it fails, whatever they are written in: on Windows what CMake runs may use
    # the machine's code page, and a letter of it hid why there was no build.
    got = subprocess.run(["cmake", "--preset", "lint"], cwd=REPO, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    if got.returncode != 0:
        print(got.stdout.decode("utf-8", "replace"))
        print("FAIL: cmake --preset lint, which says how each file is compiled")
        return 1
    files = commands(DATABASE.read_text(encoding="utf-8"))
    if not files:
        print("FAIL: none of the files the game compiles is in src/ or tests/game/")
        return 1
    folder = DATABASE.parent / "analyze"
    folder.mkdir(exist_ok=True)
    (folder / "compile_commands.json").write_text(json.dumps(list(files.values())), encoding="utf-8")

    version = tidy_version()
    major = int(version.split(".")[0]) if version else 0
    flags = [*FOR_CLANG, *lifetime_flags(major)]
    base = ["clang-tidy", "-p", str(folder), "--quiet", "--header-filter=.*",
            *(f"--extra-arg={flag}" for flag in flags)]
    if argv[0] == "csa":
        checks = analyzer_checks()
        if not checks:
            print("  skip  .clang-tidy has every check of clang's static analyzer off")
            return 0
        base.append(f"--checks=-*,{','.join(checks)}")
    print(f"  read  {len(files)} file(s) of your game, and its headers, with clang-tidy {version}",
          flush=True)

    def read(name: str) -> tuple[str, str, int]:
        done = subprocess.run([*base, str(REPO / name)], cwd=REPO, capture_output=True, text=True,
                              errors="replace", stdin=subprocess.DEVNULL)
        return done.stdout, done.stderr, done.returncode

    said: dict[tuple, Finding] = {}
    problems: list[str] = []
    jobs = int(os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL") or os.cpu_count() or 2)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for name, (out, err, status) in zip(files, pool.map(read, files)):
            found, unread = findings(out)
            for f in found:
                said.setdefault(f.key, f)
            if unread or (status != 0 and not found):
                why = "\n".join(f"          {line}" for line in unread[:3] or err.strip().splitlines()[-3:])
                problems.append(f"  FAIL  clang-tidy could not read {name}:\n{why}")
    for f in sorted(said.values(), key=lambda f: f.key):
        print("\n" + "\n".join(f.lines))
    for problem in problems:
        print("\n" + problem)
    if said:
        where = len({f.key[0] for f in said.values()})
        print(f"\nFAIL: {len(said)} finding(s) in {where} file(s). When one is not a mistake, say so on "
              "its line:\n      // NOLINT(the-check): why")
    if said or problems:
        return 1
    print("  ok    nothing found")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
