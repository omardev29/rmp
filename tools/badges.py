#!/usr/bin/env python3
"""The README's badges that say how much of the framework is tested and proved.

    python3 tools/badges.py check    what `rmp test badges` runs: the README says today's numbers
    python3 tools/badges.py write    writes them

Nobody writes a number of theirs by hand, and no service is asked for one. Each comes from what this
repository already holds:

  MC/DC   tools/badges.txt: how many of the conditions of src/rmp the tests have shown to decide.
          Only a run in the build image can measure it, so CI's coverage job does
          (tools/coverage_report.py), and fails when that file says more than there is.
  ESBMC   the functions named by the PROVES lines of tests/prove/, which `rmp test prove` proves.
  IKOS    the functions of tests/prove/ikos.txt, which `rmp test ikos` proves.

Those two are of all the functions there are, a number that tools/badges.txt has too, because only a
compiler can count them. Every percentage is rounded down.

Exit: 0 the README says them, 1 it does not or something is missing.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path
from urllib.parse import quote

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools import prove, prove_ikos  # noqa: E402

README = REPO / "README.md"
MEASURED = REPO / "tools" / "badges.txt"
BEGIN = "<!-- tools/badges.py writes these: `python3 tools/badges.py write` -->"
END = "<!-- the end of what it writes -->"
TESTING = "https://omardev29.github.io/rmp-docs/framework/testing.html"
KEYS = {"mcdc": "conditions", "functions": "functions"}

HEADER = """\
# What the README's badges say and only a run in the build image can measure (tools/badges.py).
# tools/coverage_check.sh writes it with --update, and CI's coverage job fails when the first is
# more than there is, or either is far from it. No floor: it goes down as well as up.
#
#   mcdc       of 100 conditions of src/rmp, how many the tests have shown to decide, rounded down
#   functions  the functions with code in src/rmp and include/rmp, as the proofs count them: each
#              name once a file, a template once, a lambda with the function it is in
"""


def read_measured(text: str) -> tuple[dict[str, int], list[str]]:
    """({"mcdc": n, "functions": n}, problems) of tools/badges.txt."""
    got: dict[str, int] = {}
    problems: list[str] = []
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        m = re.fullmatch(r"(\w+) +(\d+)", line.rstrip())
        if not m or m[1] not in KEYS or m[1] in got:
            problems.append(f"tools/badges.txt:{number}: not a line of it: `{line.strip()}`")
            continue
        got[m[1]] = int(m[2])
    for key in KEYS:
        if key not in got and not problems:
            problems.append(f"tools/badges.txt has no `{key}`")
    if not problems and (got["mcdc"] > 100 or not got["functions"]):
        problems.append("tools/badges.txt: `mcdc` is of 100, and `functions` is not none")
    return got, problems


def written(mcdc: int, functions: int) -> str:
    return HEADER + f"mcdc       {mcdc}\nfunctions  {functions}\n"


def proved() -> tuple[int, int, list[str]]:
    """How many functions ESBMC's proofs are about, how many IKOS goes through, and problems."""
    named: set[tuple[str, str]] = set()
    problems: list[str] = []
    for file in sorted(prove.PROOFS.glob("*.cpp")):
        proofs, wrong = prove.read_proofs(file)
        problems += wrong
        named |= {(path, name) for p in proofs for path, names in p.proves.items() for name in names}
    listed, wrong = prove_ikos.read_list(prove_ikos.LIST.read_text())
    problems += wrong
    return len(named), len({f for entry in listed.values() for f in entry.functions}), problems


def badge(alt: str, label: str, message: str, anchor: str) -> str:
    # shields.io reads - as the end of a part and _ as a space: each is doubled to be itself.
    part = [quote(text.replace("-", "--").replace("_", "__"), safe="") for text in (label, message)]
    return f"[![{alt}](https://img.shields.io/badge/{part[0]}-{part[1]}-blue)]({TESTING}#{anchor})"


def lines(mcdc: int, functions: int, esbmc: int, ikos: int) -> list[str]:
    def of_all(count: int) -> str:
        return f"{count * 100 // functions}% of the functions ({count})"
    return [
        badge(f"MC/DC: {mcdc} % of the conditions", "MC/DC", f"{mcdc}%", "mcdc"),
        badge(f"Proved by ESBMC: {esbmc} functions", "proved by ESBMC", of_all(esbmc), "proofs"),
        badge(f"Proved by IKOS: {ikos} functions", "proved by IKOS", of_all(ikos), "any-size"),
    ]


def between(text: str) -> tuple[int, int] | None:
    """Where in the README what is written begins and ends."""
    if text.count(BEGIN) != 1 or text.count(END) != 1:
        return None
    begin, end = text.index(BEGIN) + len(BEGIN) + 1, text.index(END)
    return (begin, end) if begin <= end else None


def main(argv: list[str]) -> int:
    if argv not in (["check"], ["write"]):
        print("usage: badges.py check | write", file=sys.stderr)
        return 1
    problems: list[str] = []
    measured: dict[str, int] = {}
    if MEASURED.is_file():
        measured, problems = read_measured(MEASURED.read_text())
    else:
        problems.append("there is no tools/badges.txt: bash tools/coverage_check.sh --update, in "
                        "the build image, writes it")
    esbmc, ikos, wrong = proved()
    problems += wrong
    text = README.read_text()
    place = between(text)
    if place is None:
        problems.append(f"README.md has not one `{BEGIN}` and, after it, one `{END}`")
    if not problems and max(esbmc, ikos) > measured["functions"]:
        problems.append(f"{max(esbmc, ikos)} functions are proved and tools/badges.txt says that "
                        f"there are {measured['functions']}")
    if problems:
        for problem in problems:
            print(f"  FAIL  {problem}")
        return 1

    want = "".join(f"{line}\n" for line in lines(measured["mcdc"], measured["functions"], esbmc, ikos))
    says = f"MC/DC {measured['mcdc']} %, and of {measured['functions']} functions {esbmc} proved by " \
           f"ESBMC and {ikos} by IKOS"
    if text[slice(*place)] == want:
        print(f"  ok    the README's badges: {says}")
        return 0
    if argv == ["check"]:
        print(f"  FAIL  the README's badges are not today's numbers: {says}\n"
              "        python3 tools/badges.py write")
        return 1
    README.write_text(text[:place[0]] + want + text[place[1]:])
    print(f"  wrote the README's badges: {says}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
