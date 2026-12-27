#!/usr/bin/env python3
"""The numbers of the README's badges: how much of the framework there is, is tested and is proved.

    python3 tools/badges.py check    what `rmp test badges` runs: the README says today's numbers
    python3 tools/badges.py write    writes them, there and in tools/badges.txt

Nobody writes a number of theirs by hand, and no service is asked for one, nor for the picture: each
is drawn here, in .github/img/badges/, and its name does not change with its number. A page on GitHub
fetches a picture of somebody else's through a proxy that gives up in four seconds, and then shows a
line of text. Each number comes from what this repository already holds:

  measured, by the coverage job in the build image (tools/coverage_report.py), in tools/badges.txt:
    lines, MC/DC   of src/rmp, how many lines the tests run and conditions they have shown to decide
    functions      how many there are, which only a compiler can say: the proofs are a part of them
  counted here, in tools/badges.txt too:
    tests          the tests of what goes into a game: every TEST_CASE of tests/, the properties
                   among them, every proof, every game played from a script, every fuzz target.
                   The layout and the render tests are programs of their own, and are not in it,
                   and neither are the ones of the Python that builds and checks it
    lines of code  of src/rmp and include/rmp, with something on them that is no comment
  read as they are:
    ESBMC          the functions named by the PROVES lines of tests/prove/, proved by `rmp test prove`
    IKOS           the functions of tests/prove/ikos.txt, proved by `rmp test ikos`
    demo game      the packed size of the Linux x64 release, from tools/size_budget.txt
    examples       the folders of examples/
    the analyzers  the ones of tools/analyzers.py, which are the ones CI runs: whether the last run went
                   well where one has a workflow of its own, and what it waits for until then

What is in tools/badges.txt may be up to 2 % behind, or a test in one pull request would touch the
same line of the README as a test in every other. It is never more than there is: the README does not
say what is no longer there. Every percentage and size is rounded down.

Exit: 0 the README says them, 1 it does not or something is missing.
"""

from __future__ import annotations

import re
import sys
from html import escape
from pathlib import Path
from typing import NamedTuple

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools import analyzers, cpp_text, prove, prove_ikos, size_check  # noqa: E402

README = REPO / "README.md"
MEASURED = REPO / "tools" / "badges.txt"
PICTURES = REPO / ".github" / "img" / "badges"
BEGIN = "<!-- tools/badges.py writes these: `python3 tools/badges.py write` -->"
END = "<!-- the end of what it writes -->"
SITE = "https://omardev29.github.io/rmp-docs/"
TESTING = SITE + "framework/testing.html"
SECURITY = SITE + "framework/security.html"
REPOSITORY = "https://github.com/omardev29/rmp"
IN_COVERAGE = ("lines", "mcdc", "functions")  # what only a run in the build image can measure
IN_THE_TREE = ("tests", "code")
FAR = 2  # per cent: how far behind a number of tools/badges.txt may be
DEMO = "linux-x64-glibc"

HEADER = """\
# What the README's badges say that is measured or counted, and not only read (tools/badges.py).
# tools/coverage_check.sh writes the first three with --update, and CI's coverage job holds them;
# `python3 tools/badges.py write` writes the other two, and `rmp test badges` holds those. No floor:
# each goes down as well as up. None says more than there is, nor is 2 % behind.
#
#   lines            of 100 lines of src/rmp, how many the tests run, rounded down
#   mcdc             of 100 conditions of src/rmp, how many they have shown to decide, rounded down
#   functions        the functions with code in src/rmp and include/rmp, as the proofs count them:
#                    each name once a file, a template once, a lambda with the function it is in
#   tests            the tests of what goes into a game, and not the ones of the tools
#   code             the lines of code of src/rmp and include/rmp, no comment and no empty line
"""


def read_numbers(text: str) -> tuple[dict[str, int], list[str]]:
    """What tools/badges.txt has, and the lines of it that are not one."""
    got: dict[str, int] = {}
    problems: list[str] = []
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        m = re.fullmatch(r"(\w+) +(\d+)", line.rstrip())
        if not m or m[1] not in IN_COVERAGE + IN_THE_TREE or m[1] in got:
            problems.append(f"tools/badges.txt:{number}: not a line of it: `{line.strip()}`")
            continue
        got[m[1]] = int(m[2])
    for key in ("lines", "mcdc"):
        if got.get(key, 0) > 100:
            problems.append(f"tools/badges.txt: `{key}` is of 100")
    if got.get("functions") == 0:
        problems.append("tools/badges.txt: `functions` is not none")
    return got, problems


def missing(got: dict[str, int], keys: tuple[str, ...]) -> list[str]:
    return [f"tools/badges.txt has no `{key}`" for key in keys if key not in got]


def written(numbers: dict[str, int]) -> str:
    return HEADER + "".join(f"{key:<16} {numbers[key]}\n" for key in IN_COVERAGE + IN_THE_TREE
                            if key in numbers)


def off(key: str, said: int, now: int, there_are: str) -> list[str]:
    """What is wrong with a number of tools/badges.txt, now that there are so many."""
    if key != "code" and said > now:
        return [f"tools/badges.txt says {there_are.format(said)}, and there are {now}: the README "
                "would say more than there is"]
    if abs(now - said) * 100 >= FAR * now:
        return [f"tools/badges.txt says {there_are.format(said)}, and there are {now}"]
    return []


def files(folder: str, *names: str) -> list[Path]:
    return sorted(p for name in names for p in (REPO / folder).rglob(name))


def tests() -> int:
    cases = sum(len(re.findall(r"^\s*TEST_CASE(?:_FIXTURE)?\(", p.read_text(encoding="utf-8"), re.M))
                for p in files("tests", "*.cpp", "*.h")
                if "fixtures" not in p.relative_to(REPO).parts)
    proofs = sum(len(prove.read_proofs(p)[0]) for p in sorted(prove.PROOFS.glob("*.cpp")))
    fuzzed = [p for p in (REPO / "tests" / "fuzz").glob("*.cpp") if p.name != "replay_main.cpp"]
    return cases + proofs + len(files("tests/e2e", "*.e2e")) + len(fuzzed)


def code_lines(text: str) -> int:
    """The lines with something on them that is not a comment."""
    left = list(text)
    for what, start, end in cpp_text.pieces(text):
        if what == "comment":
            left[start:end] = ["\n" if c == "\n" else " " for c in text[start:end]]
    return sum(bool(line.strip()) for line in "".join(left).split("\n"))


def code() -> int:
    return sum(code_lines(p.read_text(encoding="utf-8")) for folder in ("src/rmp", "include/rmp")
               for p in files(folder, "*.cpp", "*.c", "*.h")
               if "generated" not in p.relative_to(REPO).parts)


COUNT = {"tests": tests, "code": code}
SAYS = {"tests": "{} tests of the framework", "code": "{} lines of code"}


def examples() -> int:
    return len({p.parent.parent for p in files("examples", "main.cpp", "main.c")
                if p.parent.name == "src"})


def demo_size() -> tuple[int, list[str]]:
    """The packed bytes of the demo game's release, and what is wrong with the budget."""
    budget = REPO / "tools" / "size_budget.txt"
    try:
        line = size_check.parse(budget.read_text(encoding="utf-8")).get(DEMO)
    except (OSError, size_check.BudgetError) as error:
        return 0, [f"tools/size_budget.txt cannot be read: {error}"]
    if line is None or not isinstance(line.packed, int):
        return 0, [f"tools/size_budget.txt has no packed size of {DEMO}"]
    return line.packed, []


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


# How wide a letter of 11 pixels is, in Verdana and in DejaVu Sans, to half a pixel. The rest are 7.
WIDTHS = {width: letters for width, letters in (
    (3.0, "'IJijl"), (3.5, " ,./:;\\|"), (4.0, "-f"), (4.5, "!()[]rt"), (5.5, "*_`s"), (6.0, "?Lcz"),
    (6.5, "FPTYakovxy"), (7.5, "ABCRVXZ"), (8.0, "NU"), (8.5, "&DGHOQ"), (9.0, "#+<=>^w~"), (9.5, "M"),
    (10.5, "%m"), (11.0, "@W"))}
COLOURS = {"blue": "#007ec6", "lightgrey": "#9f9f9f"}


def width(text: str) -> int:
    """How many pixels a text takes. The picture says it too, and any other font is fitted to it."""
    return round(sum(next((w for w, letters in WIDTHS.items() if c in letters), 7.0) for c in text))


class Badge(NamedTuple):
    alt: str
    label: str
    message: str
    url: str
    colour: str = "blue"

    @property
    def file(self) -> str:
        """The label's, so that the address of a picture stays when its number moves."""
        return re.sub(r"[^a-z0-9]+", "-", self.label.lower()).strip("-") + ".svg"

    def markdown(self) -> str:
        return f"[![{self.alt}](.github/img/badges/{self.file})]({self.url})"

    def svg(self) -> str:
        left, right = width(self.label) + 10, width(self.message) + 10
        said = escape(f"{self.label}: {self.message}")

        def text(what: str, middle: float, long: int) -> str:
            return "".join(f'<text x="{middle}" y="{y}" fill="{fill}" textLength="{long}">'
                           f"{escape(what)}</text>"
                           for y, fill in ((15, '#010101" fill-opacity=".3'), (14, "#fff")))
        return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{left + right}" height="20" role="img" '
                f'aria-label="{said}"><title>{said}</title>\n'
                f'<clipPath id="r"><rect width="{left + right}" height="20" rx="3"/></clipPath>\n'
                f'<g clip-path="url(#r)"><rect width="{left}" height="20" fill="#555"/>'
                f'<rect x="{left}" width="{right}" height="20" fill="{COLOURS[self.colour]}"/></g>\n'
                '<g text-anchor="middle" font-family="Verdana,DejaVu Sans,sans-serif" font-size="11">'
                f"{text(self.label, left / 2, left - 10)}{text(self.message, left + right / 2, right - 10)}"
                "</g></svg>\n")


# The README's own line of it is in its first row, which is not written here.
LICENCE = Badge("Licence: MIT", "licence", "MIT", "LICENSE")


def analysis() -> list[Badge | str]:
    """The analyzers whose badge is no number of functions, and the ones that run the program."""
    out = [Badge("clang-tidy, with clang's Static Analyzer, on every push", "clang-tidy", "every push",
                 f"{SECURITY}#analysis"),
           Badge("cppcheck, on every push", "cppcheck", "every push", f"{SECURITY}#analysis")]
    for name, workflow in (("PVS-Studio", "pvs-studio.yml"), ("SonarQube", "sonarqube.yml")):
        page = f"{REPOSITORY}/actions/workflows/{workflow}?query=branch%3Amain"
        if name in analyzers.NOT_YET:
            out.append(Badge(f"{name} waits for {analyzers.NOT_YET[name]}", name,
                             f"waits for {analyzers.NOT_YET[name]}", page, "lightgrey"))
        else:
            # GitHub's own, with the workflow's name. shields.io asks GitHub each time, and a page on
            # GitHub gives up on a picture that takes four seconds.
            out.append(f"[![{name}]({REPOSITORY}/actions/workflows/{workflow}/badge.svg?branch=main)]"
                       f"({page})")
    short = {"AddressSanitizer": "ASan", "UndefinedBehaviorSanitizer": "UBSan",
             "ThreadSanitizer": "TSan"}
    names = [a.name for a in analyzers.ANALYZERS if a.section == analyzers.DYNAMIC]
    out.append(Badge("Dynamic analysis: " + ", ".join(names), "dynamic analysis",
                     ", ".join(short.get(name, name) for name in names), f"{SECURITY}#sanitizers"))
    return out


def lines(n: dict[str, int], esbmc: int, ikos: int, size: int, shown: int) -> list[Badge | str]:
    """What goes in the README: a line a badge, and an empty one between what is tested, what analyses
    it and what there is."""
    def of_all(count: int) -> str:
        return f"{count * 100 // n['functions']}% of the functions ({count})"

    def many(label: str, count: int, url: str) -> Badge:
        return Badge(f"{count} {label}", label, f"{count:,}", url)
    thousands = f"{n['code'] // 100 / 10}k"
    return [
        many("framework tests", n["tests"], f"{TESTING}#at-a-glance"),
        Badge(f"Lines the tests run: {n['lines']} %", "line coverage", f"{n['lines']}%",
              f"{TESTING}#coverage"),
        Badge(f"MC/DC: {n['mcdc']} % of the conditions", "MC/DC", f"{n['mcdc']}%",
              f"{TESTING}#mcdc"),
        "",
        *analysis(),
        Badge(f"Proved by ESBMC: {esbmc} functions", "proved by ESBMC", of_all(esbmc),
              f"{TESTING}#proofs"),
        Badge(f"Proved by IKOS: {ikos} functions", "proved by IKOS", of_all(ikos),
              f"{TESTING}#any-size"),
        "",
        Badge(f"{thousands} lines of code, with no comment and no empty line", "lines of code",
              thousands, "src/rmp"),
        Badge(f"The demo game packed for Linux x64: {size // 1000} KB", "demo game, Linux x64",
              f"{size // 1000} KB", f"{SECURITY}#sizes"),
        many("examples", shown, f"{SITE}examples/index.html"),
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
    numbers: dict[str, int] = {}
    problems: list[str] = []
    if MEASURED.is_file():
        numbers, problems = read_numbers(MEASURED.read_text())
        problems += [] if problems else missing(numbers, IN_COVERAGE)
    else:
        problems.append("there is no tools/badges.txt: bash tools/coverage_check.sh --update, in "
                        "the build image, writes it")
    now = {key: count() for key, count in COUNT.items()}
    stale: list[str] = []
    if argv == ["write"]:
        numbers.update(now)
    elif not problems:
        stale = missing(numbers, IN_THE_TREE)
        for key in [] if stale else IN_THE_TREE:
            stale += off(key, numbers[key], now[key], SAYS[key])
    esbmc, ikos, wrong = proved()
    size, unread = demo_size()
    problems += wrong + unread
    text = README.read_text(encoding="utf-8")
    place = between(text)
    if place is None:
        problems.append(f"README.md has not one `{BEGIN}` and, after it, one `{END}`")
    if not problems and max(esbmc, ikos) > numbers["functions"]:
        problems.append(f"{max(esbmc, ikos)} functions are proved and tools/badges.txt says that "
                        f"there are {numbers['functions']}")
    if problems or stale:
        for problem in problems + stale:
            print(f"  FAIL  {problem}")
        if not problems:
            print("        python3 tools/badges.py write")
        return 1

    badges = lines(numbers, esbmc, ikos, size, examples())
    want = "".join(f"{b.markdown() if isinstance(b, Badge) else b}\n" for b in badges)
    drawn = {b.file: b.svg() for b in [LICENCE, *badges] if isinstance(b, Badge)}
    there = {p.name: p.read_text(encoding="utf-8") for p in PICTURES.glob("*")}
    same = text[slice(*place)] == want and there == drawn
    if argv == ["check"] and not same:
        print("  FAIL  the README's badges are not today's numbers\n"
              "        python3 tools/badges.py write")
        return 1
    if argv == ["write"]:
        MEASURED.write_text(written(numbers))
        if not same:
            README.write_text(text[:place[0]] + want + text[place[1]:], encoding="utf-8")
            PICTURES.mkdir(parents=True, exist_ok=True)
            for name in there.keys() - drawn.keys():
                (PICTURES / name).unlink()
            for name, picture in drawn.items():
                (PICTURES / name).write_text(picture, encoding="utf-8")
    print(f"  {'ok   ' if same else 'wrote'} the README's badges")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
