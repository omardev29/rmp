#!/usr/bin/env python3
"""A view, a reference or a span kept longer than what it points into is seen by
the compiler, and nothing correct is (Omar, 2026-12-22).

    python3 tools/lifetime_check.py            both samples, both compilers
    python3 tools/lifetime_check.py --include DIR
                                               the framework's headers from DIR (the tests')

rmp/config.h's RMP_LIFETIMEBOUND and the attributes beside it say what each
function of the framework hands back a view of. An attribute left off, or on the
wrong thing, compiles, runs and warns about nothing: what shows that they work is
a mistake somebody could write, reported on its line.

  tests/fixtures/lifetimes/mistakes.cpp  one mistake a function. `// SEEN n` is
      on the line that has to be reported, and n is the first Clang that does;
      `// UNSEEN why` is one that nobody reports.
  tests/fixtures/lifetimes/right.cpp     correct uses of the same functions: a
      warning anywhere in it fails.

Both are read by the clang++ on PATH -- the compiler that builds a game -- and by
the clang-tidy on PATH, which has a newer Clang inside in the build image, each
with the flags its version takes (lint_debt.lifetime_args). A mistake a Clang is
too old for is counted, not asked for; one that is reported though its line says
otherwise fails too, so that the file stays true. A file that does not compile
fails: an error leaves part of the analysis out, and a check that read nothing
passed nothing.

Whether an attribute is missing or false in the framework's own code is not
looked at here: clang-tidy asks clang for both in `rmp lint` (lint_debt.py).

Exit: 0 clean, or no clang++ to read with, which it says -- RMP_REQUIRE_CLANG=1,
as CI sets it, makes that a failure, and a missing clang-tidy with it; 1 a
mistake that was not seen, a false alarm, or a sample that did not compile.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SAMPLES = REPO / "tests" / "fixtures" / "lifetimes"

sys.path.insert(0, str(REPO / "tools"))
import lint_debt  # noqa: E402  (the flags by version are its own)
import pointer_check  # noqa: E402  (the include paths of a header read alone)

MARK = re.compile(r"// (?:SEEN (?P<since>\d+)|UNSEEN \S.*)$")
SAID = re.compile(r"^(?P<file>.+?):(?P<line>\d+):\d+: (?P<kind>warning|error|fatal error): "
                  r"(?P<message>.*)$")

# Every check .clang-tidy has for this, and one that never fires here: with only
# the compiler's own warnings enabled, clang-tidy says there is nothing to run.
TIDY_CHECKS = ("-*,clang-diagnostic-dangling*,clang-diagnostic-return-stack-address,"
               "clang-diagnostic-lifetime-safety*,clang-diagnostic-experimental-lifetime-safety*,"
               "misc-definitions-in-headers")


def marks(text: str) -> tuple[dict[int, int | None], list[str]]:
    """({line: the first Clang that sees it, or None}, [problems])."""
    found: dict[int, int | None] = {}
    problems = []
    for number, line in enumerate(text.splitlines(), 1):
        if line.lstrip().startswith("//") or "SEEN" not in line:
            continue
        m = MARK.search(line)
        if m:
            found[number] = int(m["since"]) if m["since"] else None
        else:
            problems.append(f"mistakes.cpp:{number}: a mark that is neither `// SEEN n` nor "
                            "`// UNSEEN why`")
    return found, problems


def compile_flags(include: Path) -> list[str]:
    dirs = [include, *(REPO / d for d in pointer_check.INCLUDES[1:])]
    return ["-std=c++20", "-DRMP_PRODUCTION_BUILD=0", '-DRMP_RESOURCES_PATH="./resources/"',
            f"-I{dirs[0]}", *(f"-isystem{d}" for d in dirs[1:])]


def read(argv: list[str], file: Path) -> tuple[dict[int, str], list[str], str]:
    """({line: message} of the warnings in `file`, [errors], everything said)."""
    got = subprocess.run(argv, capture_output=True, text=True, stdin=subprocess.DEVNULL)
    output = got.stdout + got.stderr
    warnings: dict[int, str] = {}
    errors = []
    for raw in output.splitlines():
        m = SAID.match(raw)
        if not m:
            continue
        if m["kind"] != "warning":
            errors.append(raw)
        elif Path(m["file"]).resolve() == file.resolve():
            warnings.setdefault(int(m["line"]), m["message"])
    if got.returncode != 0 and not errors:
        errors.append(f"exit status {got.returncode}: {output.strip()[-300:]}")
    return warnings, errors, output


def judge(name: str, major: int, argv, include: Path) -> list[str]:
    """What is wrong with what one compiler says about the two samples."""
    mistakes, right = SAMPLES / "mistakes.cpp", SAMPLES / "right.cpp"
    wanted, failures = marks(mistakes.read_text())
    if not wanted:
        failures.append("mistakes.cpp has no mark, so nothing was asked for")
    seen, errors, _ = read(argv(mistakes, include), mistakes)
    false, more, _ = read(argv(right, include), right)
    for error in (errors + more)[:6]:
        failures.append(f"a sample does not compile, so it was not analysed: {error}")
    if errors or more:
        return [f"{name}: {f}" for f in failures]
    asked = {line for line, since in wanted.items() if since is not None and since <= major}
    for line in sorted(asked - set(seen)):
        failures.append(f"mistakes.cpp:{line}: not reported, and Clang {wanted[line]} is the "
                        "first that does -- an attribute is missing from what it calls, or "
                        "is on the wrong thing")
    for line in sorted(set(seen) - asked):
        failures.append(f"mistakes.cpp:{line}: reported, and its mark says it is not "
                        f"({seen[line]}): the mark is to be corrected")
    for line, message in sorted(false.items()):
        failures.append(f"right.cpp:{line}: a false alarm, {message}")
    if not failures:
        later = len(wanted) - len(asked)
        print(f"  ok    {name}: {len(asked)} mistake(s) reported, each on its line, and nothing "
              f"in the right ones ({later} more that it cannot see)")
    return [f"{name}: {f}" for f in failures]


def clang_major(clang: str) -> int:
    got = subprocess.run([clang, "-dumpversion"], capture_output=True, text=True)
    found = re.match(r"(\d+)\.", got.stdout)
    return int(found[1]) if found else 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--include", type=Path, default=REPO / "include")
    include = parser.parse_args(argv).include
    required = os.environ.get("RMP_REQUIRE_CLANG") == "1"
    clang = os.environ.get("CLANG", "clang++")
    failures = []
    if shutil.which(clang) is None:
        said = f"no {clang} to read the samples with"
        if required:
            print(f"  FAIL  {said}, and RMP_REQUIRE_CLANG=1")
            return 1
        print(f"  skip  {said}: the build image has one, and CI runs this")
        return 0

    if include.resolve() == (REPO / "include").resolve():
        pointer_check.write_the_config()

    # The compiler's flags are the warnings alone: -Wall would add others.
    def compiler(file: Path, headers: Path, major=clang_major(clang)) -> list[str]:
        return [clang, "-fsyntax-only", "-Wno-everything", "-Wdangling",
                *lint_debt.lifetime_flags(major), *compile_flags(headers), str(file)]

    failures += judge(f"clang++ {clang_major(clang)}", clang_major(clang), compiler, include)

    tidy = shutil.which("clang-tidy")
    if tidy is None and required:
        failures.append("no clang-tidy, and RMP_REQUIRE_CLANG=1")
    if tidy is not None:
        major = lint_debt.tidy_major()

        def through_tidy(file: Path, headers: Path) -> list[str]:
            return [tidy, "--quiet", f"--checks={TIDY_CHECKS}", "--config={}",
                    *lint_debt.lifetime_args(major), str(file), "--", *compile_flags(headers)]

        failures += judge(f"clang-tidy {major}", major, through_tidy, include)
    for failure in failures:
        print(f"  FAIL  {failure}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
