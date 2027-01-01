#!/usr/bin/env python3
"""What the tests run of the framework, in the two files SonarQube Cloud reads it from.

    python3 tools/sonar_coverage.py cxx       build/coverage/coverage.lcov -> build/sast/coverage-cxx.xml
    python3 tools/sonar_coverage.py python    the suites of tests/ -> build/sast/coverage-python.xml

SonarQube runs nothing: of the coverage it knows what it is told, and for it a line nobody told
it of is a line no test runs. Its gate asks 80 % of the new lines, so with no report every pull
request of some size failed it.

`cxx` is src/rmp/ and include/rmp/, out of what tools/coverage_check.sh measured: the unit tests,
the layout test and the program that plays a scene, built with clang's coverage. Each line that
can run, whether it did, and how many of its branches did. The lines between RMP_COVERAGE_OFF and
RMP_COVERAGE_ON, which no test can run, are left out, as they are of our own floors.

`python` is tools/*.py: it runs their suites under coverage.py, a clean clone each and one a
processor, with the programs they start measured too. The properties are left out: they are
minutes of random inputs over the same lines.

The numbers here gate nothing of ours. tools/coverage_floor.txt does, in CI's coverage job.

Exit: 0 written, 1 it could not be, 2 a usage error.
"""

from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from xml.sax.saxutils import quoteattr

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools.coverage_report import markers, read_lcov, relative  # noqa: E402

OURS = ("src/rmp/", "include/rmp/")
GENERATED = "include/rmp/generated/"  # what configure.py writes, which SonarQube is not sent
# Where each is, from the root. sonar-project.properties names the two it reads.
LCOV = "build/coverage/coverage.lcov"
CXX = "build/sast/coverage-cxx.xml"
PYTHON = "build/sast/coverage-python.xml"


def read_branches(text: str) -> dict[str, dict[int, dict[tuple[str, str], bool]]]:
    """{path: {line: {branch: whether it ran}}} out of llvm-cov's LCOV."""
    out: dict[str, dict[int, dict[tuple[str, str], bool]]] = {}
    current: dict[int, dict[tuple[str, str], bool]] = {}
    for raw in text.splitlines():
        tag, _, value = raw.partition(":")
        if tag == "SF":
            current = out.setdefault(value, {})
        elif tag == "BRDA":
            line, block, branch, taken = value.split(",")
            of = current.setdefault(int(line), {})
            of[block, branch] = of.get((block, branch), False) or taken not in ("-", "0")
    return out


def promises(text: str) -> set[int]:
    """The lines of every RMP_INVARIANT(...): asked in Debug alone, and off in the build that
    measures (src/rmp/invariant.h), so nothing of them can run there, nor should a test be
    written to make one false."""
    out: set[int] = set()
    for found in re.finditer(r'\bRMP_INVARIANT\(.*?"\s*\);', text, re.S):  # the sentence is its end
        first = text.count("\n", 0, found.start()) + 1
        out.update(range(first, first + found[0].count("\n") + 1))
    return out


def generic(lcov: str, root: Path) -> tuple[str, int, int]:
    """SonarQube's own XML of a coverage, and how many lines it has and how many ran."""
    lines, _functions = read_lcov(lcov)
    branches = read_branches(lcov)
    files: dict[str, tuple[dict[int, int], dict[int, dict[tuple[str, str], bool]]]] = {}
    for path, counts in lines.items():
        name = relative(path, root)
        if name is not None and name.startswith(OURS) and not name.startswith(GENERATED):
            files[name] = (counts, branches.get(path, {}))
    out = ['<coverage version="1">']
    total = ran = 0
    for name, (counts, forks) in sorted(files.items()):
        text = (root / name).read_text(encoding="utf-8")
        left_out, _problems = markers(text, name)
        unasked = promises(text)
        out.append(f"  <file path={quoteattr(name)}>")
        for line, count in sorted(counts.items()):
            if line in left_out or line in unasked:
                continue
            total += 1
            ran += count > 0
            of = forks.get(line, {})
            fork = (f' branchesToCover="{len(of)}" coveredBranches="{sum(of.values()) if count else 0}"'
                    if of else "")
            out.append(f'    <lineToCover lineNumber="{line}" covered="{"true" if count else "false"}"{fork}/>')
        out.append("  </file>")
    out.append("</coverage>")
    return "\n".join(out) + "\n", total, ran


def suites(root: Path) -> list[str]:
    """The suites of the tools, the ones that take longest first."""
    found = [p for p in (root / "tests").glob("*_test.py") if not p.name.endswith("_property_test.py")]
    return [p.name for p in sorted(found, key=lambda p: (-p.stat().st_size, p.name))]


CONFIG = """[run]
source = {clone}/tools
branch = True
parallel = True
data_file = {data}/.coverage
patch = subprocess
sigterm = True
"""

COMBINED = """[run]
relative_files = True
data_file = {data}/.coverage
[paths]
tools =
    tools
    */clones/*/tools
"""


def measure(suite: str, root: Path, folder: Path) -> str:
    """Runs one suite under coverage.py in a clone of its own; what went wrong, or nothing."""
    clone = folder / "clones" / suite.removesuffix(".py")
    config = folder / f"{clone.name}.rc"
    config.write_text(CONFIG.format(clone=clone, data=folder / "data"), encoding="utf-8")
    for argv, where in ((["git", "clone", "--quiet", str(root), str(clone)], root),
                        ([sys.executable, "tools/configure.py"], clone),
                        ([sys.executable, "-m", "coverage", "run", f"--rcfile={config}", "-m", "unittest",
                          "discover", "-s", "tests", "-p", suite], clone)):
        ran = subprocess.run(argv, cwd=where, capture_output=True, text=True, errors="replace",
                             stdin=subprocess.DEVNULL)
        if ran.returncode:
            return f"{suite}: `{' '.join(argv[:4])}` ended with {ran.returncode}\n" + (
                ran.stdout + ran.stderr)[-3000:]
    return ""


def python(names: list[str], root: Path) -> int:
    """Runs the suites, one a processor, and writes what they ran together."""
    with tempfile.TemporaryDirectory(prefix="rmp-sonar-") as tmp:
        folder = Path(tmp).resolve()
        for name in ("clones", "data"):
            (folder / name).mkdir()
        wrong = []
        with ThreadPoolExecutor(os.cpu_count() or 1) as pool:
            for suite, said in zip(names, pool.map(lambda s: measure(s, root, folder), names)):
                print(f"  {'FAIL' if said else 'ok  '}  {said or suite}", flush=True)
                wrong += [suite] if said else []
        if wrong:
            print(f"FAIL: {len(wrong)} suite(s) did not pass, and what they run is not known: {' '.join(wrong)}")
            return 1
        config = folder / "combined.rc"
        config.write_text(COMBINED.format(data=folder / "data"), encoding="utf-8")
        for argv in (["combine", "--quiet"], ["xml", "--quiet", "-o", PYTHON],
                     ["report", "--format=total"]):
            ran = subprocess.run([sys.executable, "-m", "coverage", argv[0], f"--rcfile={config}", *argv[1:]],
                                 cwd=root, capture_output=True, text=True)
            if ran.returncode:
                print(f"FAIL: coverage {argv[0]}\n{ran.stdout}{ran.stderr}")
                return 1
        print(f"  {ran.stdout.strip()} % of tools/*.py, lines and branches, in {PYTHON}")
    return 0


def cxx(root: Path) -> int:
    text, total, ran = generic((root / LCOV).read_text(encoding="utf-8"), root)
    if not total:
        print(f"FAIL: {LCOV} has no line of {' or '.join(OURS)}")
        return 1
    (root / CXX).write_text(text, encoding="utf-8")
    print(f"  {ran} of {total} lines of the framework run, in {CXX}")
    return 0


def main(argv: list[str]) -> int:
    if argv not in (["cxx"], ["python"]):
        print("usage: sonar_coverage.py cxx | python", file=sys.stderr)
        return 2
    (REPO / CXX).parent.mkdir(parents=True, exist_ok=True)
    return cxx(REPO) if argv == ["cxx"] else python(suites(REPO), REPO)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
