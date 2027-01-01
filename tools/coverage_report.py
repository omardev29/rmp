#!/usr/bin/env python3
"""What the tests run of the framework, held by two ratchets.

    python3 tools/coverage_report.py --lcov build/coverage/coverage.lcov \\
            --mcdc build/coverage/mcdc.json \\
            --compile-commands build/coverage/compile_commands.json --out build/coverage
    ... --update      raise the floors to this run and drop what is called now

tools/coverage_check.sh builds the unit tests, the UI layout test and
tests/input_play.cpp with clang's source-based coverage, runs them, and hands
llvm-cov's per-line export (LCOV) and its export of decisions (JSON) to this.
Three things are read out of them.

LINES, per file of src/rmp/, against tools/coverage_floor.txt: `path percent`,
the line coverage measured inside the pinned build image, rounded down. The
floor only rises. A file below its line fails; a file two points or more above
it fails too, asking for the line to be raised -- a ratchet that nobody has to
remember to turn is one that does not stall. A src/rmp file with lines and no
floor fails, and so does a line for a file that has none. A source file the
report does not hold at all fails, unless it has no code of its own
(cjson_impl.c: a #define and an #include of a vendored library, whose headers
clang never maps). Code that cannot run under a test -- a GPU, a store -- goes
between two markers, each a line of its own:

    // RMP_COVERAGE_OFF(<why>)
    ...
    // RMP_COVERAGE_ON

and is counted apart instead of against the file. A marker with no reason, or
an OFF with no ON, fails.

CONDITIONS, per file too: MC/DC, modified condition/decision coverage, the
second number of the file's line. A decision is an `a && b || c`, and one of its
conditions counts when the tests have shown that it decides: two runs that
differ in the outcome, and of the conditions asked in both, in that one alone.
A line can run, and both its branches too, with nobody having asked what `b` is
there for. The same floor: it only rises, and two points over it is stale. It is
no goal of 100: what is not shown is in mcdc.txt, a line each, for whoever wants
to write a test. A decision clang cannot measure is said by its name and counted
nowhere: more conditions than it takes, one inside another (both out of
--build-log), and that of an `a && b ? object : object`, whose runs clang 18
forgets to write down (lost()).

FUNCTIONS: every public function of include/rmp/ -- in namespace rmp, outside
every `detail`, not private or protected, not implicit, defaulted or deleted --
that no test calls, against tools/untested_api.txt, which only shrinks. clang
reads the headers (their AST, with a src/rmp file's flags from the compile
database) and llvm-cxxfilt demangles both sides, so a constructor's two
symbols are one name; a template is called when any instantiation of it is. A
public function no test calls and the list does not name fails: test it. A
listed function a test calls now, or that is gone, fails: remove the line.

THE README'S BADGES, against tools/badges.txt: the lines and the MC/DC of all of
src/rmp, and how many functions there are, which is what the proofs are a part of
(tools/badges.py). It is no floor. It fails when the file says more of either than there
is, or two points less, and when its functions are two in a hundred off; --update writes
the three.

WHERE IT GATES. Which lines a compiler maps, and which tests a machine can run
(the audio device, the test locales), differ between machines, and the numbers
were written inside the pinned image. There the floors and the list are gates;
anywhere else they are printed, and --strict makes them gates. What is the
same on every machine fails everywhere: a marker, a missing file, a missing or
stale floor line, a malformed file.

--update (image only, or --strict) rewrites the floors from this run and drops
from the list what is called now or gone. It never lowers a floor and never
adds a function: a floor that has to come down, or a function that may stay
untested, is a line somebody writes by hand and a reviewer reads.

Standard library only. Exit: 0 pass, 1 a gate failed, 2 a usage error.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import badges  # noqa: E402  -- what the README says of this run
from pointer_check import Walker, documents  # noqa: E402  -- the AST reader it shares

REPO = Path(__file__).resolve().parent.parent
FLOOR = REPO / "tools" / "coverage_floor.txt"
UNTESTED = REPO / "tools" / "untested_api.txt"
IMAGE_MANIFEST = Path("/etc/rmp-image-build.json")
STALE = 2  # points over the floor that make it stale

SOURCES = (".c", ".cc", ".cpp")
MARKER = re.compile(r"RMP_COVERAGE_(OFF|ON)\b")
MARKER_OFF = re.compile(r"^\s*//\s*RMP_COVERAGE_OFF\((.*)\)\s*$")
MARKER_ON = re.compile(r"^\s*//\s*RMP_COVERAGE_ON\s*$")
FLOOR_LINE = re.compile(r"^(\S+)\s+(\d{1,3})(?:\s+(\d{1,3}))?$")
UNMEASURED = re.compile(r"^(.+?):(\d+):\d+: warning: unsupported MC/DC boolean expression; ([^.]+)")

FUNCTIONS = {"FunctionDecl", "CXXMethodDecl", "CXXConstructorDecl", "CXXConversionDecl",
             "CXXDestructorDecl"}
RECORDS = {"CXXRecordDecl", "ClassTemplatePartialSpecializationDecl"}
TEMPLATE = " [template]"


# ---------------------------------------------------------------------------
# The report
# ---------------------------------------------------------------------------

def read_lcov(text: str):
    """({path: {line: count}}, {function symbol: count}) out of llvm-cov's LCOV."""
    lines: dict[str, dict[int, int]] = {}
    functions: dict[str, int] = {}
    current = None
    for raw in text.splitlines():
        tag, _, value = raw.partition(":")
        if tag == "SF":
            current = lines.setdefault(value, {})
        elif tag == "DA" and current is not None:
            number, count = value.split(",")[:2]
            current[int(number)] = max(current.get(int(number), 0), int(count))
        elif tag == "FNDA":
            count, name = value.split(",", 1)
            functions[name] = max(functions.get(name, 0), int(count))
        elif tag == "end_of_record":
            current = None
    return lines, functions


@dataclass
class Condition:
    at: tuple[int, int, int, int]
    both: bool = False  # it was asked, and was true, and was false


@dataclass
class Decision:
    shown: list[bool]  # a condition each, in the order they are written
    conditions: list[Condition]  # the same, or none when clang does not say where they are


def read_mcdc(text: str) -> dict[str, dict[tuple[int, int, int, int], Decision]]:
    """{path: {where the decision is: Decision}} out of llvm-cov's JSON. A template's
    instantiations are one decision, and what any of them has shown is shown."""
    files: dict[str, dict[tuple[int, int, int, int], Decision]] = {}
    for unit in json.loads(text)["data"]:
        for file in unit["files"]:
            found = files.setdefault(file["filename"], {})
            branches: dict[tuple[int, int, int, int], bool] = {}
            for branch in file.get("branches", []):
                at, both = tuple(branch[:4]), branch[4] > 0 and branch[5] > 0
                branches[at] = branches.get(at, False) or both
            for record in file.get("mcdc_records", []):
                at = tuple(record[:4])
                shown = next(part for part in record if isinstance(part, list))
                if at in found:
                    found[at].shown = [a or b for a, b in zip(found[at].shown, shown)]
                    continue
                inside = [Condition(b, both) for b, both in sorted(branches.items())
                          if at[:2] <= b[:2] and b[2:] <= at[2:]]
                found[at] = Decision(list(shown), inside if len(inside) == len(shown) else [])
    return files


COMMENTS = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def text_at(source: list[str], at: tuple[int, int, int, int]) -> str:
    """The source between two places, on one line."""
    first, start, last, end = at
    lines = source[first - 1:last]
    if not lines:
        return ""
    lines[-1] = lines[-1].encode()[:end - 1].decode(errors="replace")
    lines[0] = lines[0].encode()[start - 1:].decode(errors="replace")
    return " ".join(" ".join(COMMENTS.sub("", "\n".join(lines)).split()).split())


def lost(decision: Decision, text: str) -> bool:
    """Whether clang forgot to write down what this decision's runs were. In a chain of
    && alone, or of || alone, the last condition is only asked when every one before it
    said the same, so a last one that was true and was false has shown that it decides:
    a report that says none has is one that lost them."""
    return (not any(decision.shown) and bool(decision.conditions)
            and decision.conditions[-1].both and ("&&" in text) != ("||" in text))


LOST = "clang 18 loses the runs of an `a && b ? object : object`"


def unmeasured(log: str, root: Path) -> list[tuple[str, int, str]]:
    """(file of src/rmp, line, why) of each decision clang said it cannot measure."""
    out = set()
    for line in log.splitlines():
        m = UNMEASURED.match(line)
        rel = relative(m.group(1), root) if m else None
        if rel is not None and rel.startswith("src/rmp/"):
            out.add((rel, int(m.group(2)), m.group(3)))
    return sorted(out)


def relative(path: str, root: Path) -> str | None:
    """`path` from `root`, with forward slashes, or None when it is elsewhere."""
    p = Path(path)
    if not p.is_absolute():
        p = root / p
    try:
        return Path(os.path.realpath(p)).relative_to(Path(os.path.realpath(root))).as_posix()
    except ValueError:
        return None


# ---------------------------------------------------------------------------
# Markers, and the files with no code of their own
# ---------------------------------------------------------------------------

def markers(text: str, name: str):
    """(the line numbers between OFF and ON, the problems)."""
    excluded: set[int] = set()
    problems: list[str] = []
    opened = None
    for number, line in enumerate(text.splitlines(), 1):
        found = MARKER.search(line)
        if not found:
            if opened is not None:
                excluded.add(number)
            continue
        if found.group(1) == "OFF":
            m = MARKER_OFF.match(line)
            if m is None:
                problems.append(f"{name}:{number}: a marker is a comment line of its own: "
                                "`// RMP_COVERAGE_OFF(<why>)`")
            elif not m.group(1).strip():
                problems.append(f"{name}:{number}: RMP_COVERAGE_OFF() without a reason: "
                                "say why no test can run these lines")
            if opened is not None:
                problems.append(f"{name}:{number}: RMP_COVERAGE_OFF inside the one opened at "
                                f"line {opened}: close it with RMP_COVERAGE_ON first")
            else:
                opened = number
        else:
            if MARKER_ON.match(line) is None:
                problems.append(f"{name}:{number}: a marker is a comment line of its own: "
                                "`// RMP_COVERAGE_ON`")
            if opened is None:
                problems.append(f"{name}:{number}: RMP_COVERAGE_ON with no RMP_COVERAGE_OFF "
                                "before it")
            opened = None
    if opened is not None:
        problems.append(f"{name}:{opened}: RMP_COVERAGE_OFF is never closed: end the "
                        "lines it takes out with `// RMP_COVERAGE_ON`")
    return excluded, problems


def has_code(text: str) -> bool:
    """Anything but comments and preprocessor lines: a file that only #defines
    and #includes a vendored library has no line of its own to cover."""
    for line in COMMENTS.sub("", text).splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            return True
    return False


# ---------------------------------------------------------------------------
# Lines, against the floor
# ---------------------------------------------------------------------------

@dataclass
class Share:
    """So many of so many."""
    of: int = 0
    have: int = 0

    def percent(self) -> float:
        return 100.0 * self.have / self.of if self.of else 100.0

    def floor(self) -> int:
        """What --update writes: the percentage, rounded down, exactly."""
        return self.have * 100 // self.of if self.of else 100

    def __str__(self) -> str:
        return f"{self.percent():.2f}%"


@dataclass
class Measure:
    lines: Share = field(default_factory=Share)
    conditions: Share = field(default_factory=Share)
    excluded: int = 0  # lines between the markers

    def written(self) -> str:
        """The two numbers of its floor, the second only where there is a decision."""
        return f"{self.lines.floor()}" + (f" {self.conditions.floor()}" if self.conditions.of
                                          else "")


def read_list_file(path: Path, parse):
    """Lines of `path` without comments, through `parse(line) -> (key, value) | None`;
    (entries, problems). A key twice, or a line `parse` refuses, is a problem."""
    entries: dict = {}
    problems: list[str] = []
    if not path.is_file():
        return entries, problems
    for number, raw in enumerate(path.read_text().splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        got = parse(line)
        if got is None:
            problems.append(f"{path.name}:{number}: not understood: `{line}`")
            continue
        key, value = got
        if key in entries:
            problems.append(f"{path.name}:{number}: `{key}` is listed twice")
        entries[key] = value
    return entries, problems


def parse_floor(line: str):
    m = FLOOR_LINE.match(line)
    if m is None or not m.group(1).startswith("src/rmp/"):
        return None
    lines, conditions = int(m.group(2)), None if m.group(3) is None else int(m.group(3))
    if lines > 100 or (conditions or 0) > 100:
        return None
    return m.group(1), (lines, conditions)


def measure_files(root: Path, lines_by_file: dict[str, dict[int, int]],
                  decisions: dict[str, dict[tuple[int, int, int, int], Decision]]):
    """({src/rmp file: Measure}, the decisions with something not shown, the ones clang
    lost, the problems that hold on every machine)."""
    problems: list[str] = []
    excluded: dict[str, set[int]] = {}
    on_disk = sorted(p for p in (root / "src" / "rmp").rglob("*") if p.is_file())
    for path in on_disk:
        rel = path.relative_to(root).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        lines, found = markers(text, rel)
        excluded[rel] = lines
        problems.extend(found)

    measured: dict[str, Measure] = {}
    for sf, lines in lines_by_file.items():
        rel = relative(sf, root)
        if rel is None or not rel.startswith("src/rmp/"):
            continue
        m = measured.setdefault(rel, Measure())
        out = excluded.get(rel, set())
        for number, count in lines.items():
            if number in out:
                m.excluded += 1
            else:
                m.lines.of += 1
                m.lines.have += 1 if count > 0 else 0

    missing: list[tuple[str, tuple[int, int, int, int], list[bool], str, list[str]]] = []
    forgotten: list[tuple[str, int, str]] = []
    for name, found in decisions.items():
        rel = relative(name, root)
        if rel not in measured:
            continue
        source = (root / rel).read_text(encoding="utf-8", errors="replace").splitlines()
        for at, decision in sorted(found.items()):
            if at[0] in excluded.get(rel, set()):
                continue
            text = text_at(source, at)
            if lost(decision, text):
                forgotten.append((rel, at[0], LOST))
                continue
            measured[rel].conditions.of += len(decision.shown)
            measured[rel].conditions.have += sum(decision.shown)
            if not all(decision.shown):
                conditions = [text_at(source, c.at) for c in decision.conditions]
                missing.append((rel, at, decision.shown, text, conditions))
    missing.sort(key=lambda m: m[:2])

    for path in on_disk:
        rel = path.relative_to(root).as_posix()
        if path.suffix in SOURCES and rel not in measured and has_code(path.read_text(
                encoding="utf-8", errors="replace")):
            problems.append(f"{rel} is not in the coverage report: no test binary holds its "
                            "code. The tests link librmp.a whole under RMP_COVERAGE, so a "
                            "file of src/rmp that is not there is not in the library")
    return measured, missing, forgotten, problems


@dataclass
class Verdicts:
    """What a run found: `fatal` fails wherever it runs, `gated` only where the
    numbers mean something (the image, or --strict)."""
    fatal: list[str] = field(default_factory=list)
    gated: list[str] = field(default_factory=list)
    below: list[str] = field(default_factory=list)  # the gated ones --update cannot mend


def judge(rel: str, share: Share, want: int, what: str, mend: str, m: Measure,
          out: Verdicts) -> str:
    """One share of one file against its floor."""
    if share.have * 100 < want * share.of:
        out.below.append(f"{rel}: {share} of its {what}, below its floor of {want}%. {mend}")
        out.gated.append(out.below[-1])
        return "below"
    if share.have * 100 >= (want + STALE) * share.of:
        out.gated.append(f"{rel}: {share} of its {what} is {STALE} points or more over its "
                         f"floor of {want}%: raise the line to `{rel} {m.written()}`")
        return "stale"
    return "ok"


def judge_floors(measured: dict[str, Measure], floors: dict[str, tuple[int, int | None]],
                 out: Verdicts, rows: list):
    for rel in sorted(set(measured) | set(floors)):
        m = measured.get(rel)
        want, shown = floors.get(rel, (None, None))
        if m is None or m.lines.of == 0:
            if want is not None:
                why = ("is not in the coverage report" if m is None
                       else "has no line left to cover")
                out.fatal.append(f"{rel} {why}, and tools/coverage_floor.txt has a line for "
                                 "it: remove the line")
            continue
        if want is None:
            verdict = "no floor"
            out.fatal.append(f"{rel} has {m.lines.of} lines and no floor: add "
                             f"`{rel} {m.written()}` to tools/coverage_floor.txt")
        elif (shown is None) != (m.conditions.of == 0):
            verdict = "no floor"
            out.fatal.append(f"{rel} has {m.conditions.of} conditions in its decisions, and "
                             f"{'no second number' if shown is None else 'a second number'}: "
                             f"its line in tools/coverage_floor.txt is `{rel} {m.written()}`")
        else:
            found = [judge(rel, m.lines, want, "lines run", "Test what the change left untested",
                           m, out)]
            if shown is not None:
                found.append(judge(rel, m.conditions, shown, "conditions shown to decide (MC/DC)",
                                   "build/coverage/mcdc.txt names each that is not", m, out))
            verdict = next((v for v in ("below", "stale") if v in found), "ok")
        rows.append((rel, m, (want, shown), verdict))


def not_shown(missing) -> str:
    """mcdc.txt: every decision with a condition no test has shown to decide."""
    out = []
    for rel, at, shown, text, conditions in missing:
        out.append(f"{rel}:{at[0]}:{at[1]}: {sum(shown)} of {len(shown)} shown: {text}")
        out += [f"    not shown: {one}" for one, yes in zip(conditions, shown) if not yes]
    return "".join(line + "\n" for line in out)


# ---------------------------------------------------------------------------
# The public functions, out of clang's AST
# ---------------------------------------------------------------------------

@dataclass
class Api:
    key: str  # what tools/untested_api.txt says
    name: str  # qualified, no signature
    mangled: str | None  # None: matched by name (a template)
    where: str


def signature(qual_type: str) -> str:
    """`bool (std::string_view, const Options &) const noexcept` -> the part a
    reader tells overloads apart by: `(std::string_view, const Options &) const`."""
    depth = 0
    start = None
    for i, ch in enumerate(qual_type):
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
        elif ch == "(" and depth == 0:
            start = i
            break
    if start is None:
        return "()"
    depth = 0
    for i in range(start, len(qual_type)):
        if qual_type[i] == "(":
            depth += 1
        elif qual_type[i] == ")":
            depth -= 1
            if depth == 0:
                params = qual_type[start:i + 1]
                tail = qual_type[i + 1:]
                tail = re.sub(r"\s*->.*$", "", tail)  # a trailing return type
                tail = re.sub(r"\s*noexcept(\(.*\))?", "", tail)
                # An attribute (RMP_LIFETIMEBOUND) tells no two overloads apart, and a
                # demangled name has none.
                tail = re.sub(r"\s*\[\[[^\]]*\]\]", "", tail)
                return params + tail.rstrip()
    return qual_type[start:]


class ApiWalker(Walker):
    """Every public function the headers declare, in the order clang printed
    them -- the location state is pointer_check's Walker's."""

    def __init__(self, include: Path):
        super().__init__(include, {})
        self.found: dict[str, Api] = {}

    def own(self, node):
        """The node's own locations, not its children's: (where, ours)."""
        at, ours = None, False
        for key, value in node.items():
            if key == "loc":
                self.location(value)
                at, ours = f"{self.shown()}:{self.line}", self.ours()
            elif key != "inner":
                self.track(value)
        return at or f"{self.shown()}:{self.line}", ours

    def visit(self, node, scope: list[str], public: bool, template: bool = False):
        if not isinstance(node, dict):
            return
        where, ours = self.own(node)
        kind = node.get("kind", "")
        name = node.get("name", "")
        if not name.startswith("operator"):
            name = re.sub(r"<.*>$", "", name)  # a class template's constructor
        inner = node.get("inner", [])
        outside = self.contexts.get(node.get("parentDeclContextId", ""))
        if outside is not None:
            scope = outside[0].split("::") if outside[0] else []
            if (kind in FUNCTIONS or kind == "FunctionTemplateDecl") and outside[2]:
                self.track(inner)  # a member defined outside its class: read there
                return
        qualified = "::".join([*scope, name] if name else scope)

        if kind == "NamespaceDecl":
            inside = public and name not in ("detail", "")
            self.contexts[node.get("id", "")] = (qualified, inside, False)
            for child in inner:
                self.visit(child, [*scope, name or "(anonymous)"], inside, template)
            return
        if kind in ("LinkageSpecDecl", "ExportDecl"):
            for child in inner:
                self.visit(child, scope, public, template)
            return
        if kind in RECORDS and not node.get("isImplicit", False):
            access = "private" if node.get("tagUsed") == "class" else "public"
            inner_scope = [*scope, name or "(anonymous)"]
            self.contexts[node.get("id", "")] = ("::".join(inner_scope), public, True)
            nested = template or kind == "ClassTemplatePartialSpecializationDecl"
            for child in inner:
                if child.get("kind") == "AccessSpecDecl":
                    self.track(child)
                    access = child.get("access", access)
                elif child.get("kind") == "FriendDecl":
                    # A friend declared in a class is callable by anyone: it
                    # belongs to the namespace around the class.
                    self.own(child)
                    for friend in child.get("inner", []):
                        self.visit(friend, scope, public, nested)
                else:
                    self.visit(child, inner_scope, public and access == "public", nested)
            return
        if kind == "ClassTemplateDecl":
            for child in inner:
                self.visit(child, scope, public, True)
            return
        if kind == "FunctionTemplateDecl":
            # The pattern comes first; what follows it is instantiations.
            seen = False
            for child in inner:
                if child.get("kind") in FUNCTIONS and not seen:
                    self.visit(child, scope, public, True)
                    seen = True
                else:
                    self.track(child)
            return
        if kind in FUNCTIONS:
            if (ours and public and not node.get("isImplicit", False)
                    and not node.get("explicitlyDefaulted") and not node.get("explicitlyDeleted")
                    and not node.get("pure", False)):
                self.record(node, qualified, where, template)
            self.track(inner)  # the parameters and the body
            return
        self.track(inner)

    def record(self, node, qualified: str, where: str, template: bool):
        mangled = None if template else node.get("mangledName")
        if mangled is None:
            key = qualified + TEMPLATE
        else:
            key = qualified + signature(node.get("type", {}).get("qualType", ""))
        if key not in self.found:
            self.found[key] = Api(key, qualified, mangled, where)


def api_flags(compile_commands: Path | None, root: Path, include: Path) -> list[str]:
    """The include paths, macros and standard of a src/rmp file's compile: the
    same list the framework is built with, and no second copy of it here."""
    if compile_commands is None:
        return ["-std=c++20", f"-I{include}"]
    entries = json.loads(compile_commands.read_text())
    for entry in entries:
        rel = relative(entry["file"], root)
        if rel and rel.startswith("src/rmp/") and rel.endswith(".cpp"):
            args = entry.get("arguments") or shlex.split(entry["command"])
            keep: list[str] = []
            i = 1
            while i < len(args):
                a = args[i]
                if a in ("-I", "-isystem", "-iquote", "-D", "-U", "-include") and i + 1 < len(args):
                    keep += [a, args[i + 1]]
                    i += 2
                    continue
                if a.startswith(("-I", "-D", "-U", "-std=", "-isystem", "-iquote")):
                    keep.append(a)
                i += 1
            return keep
    raise SystemExit(f"FAIL: {compile_commands} has no src/rmp/*.cpp to take the flags from")


def public_api(cxx: str, include: Path, flags: list[str]) -> dict[str, Api]:
    headers = sorted(include.glob("rmp/*.h"))
    if not headers:
        raise SystemExit(f"FAIL: no headers under {include}/rmp")
    with tempfile.TemporaryDirectory() as tmp:
        unit = Path(tmp) / "api.cpp"
        unit.write_text("".join(f"#include <rmp/{h.name}>\n" for h in headers))
        got = subprocess.run([cxx, "-fsyntax-only", "-Xclang", "-ast-dump=json", "-Xclang",
                              "-ast-dump-filter=rmp", *flags, str(unit)],
                             capture_output=True, text=True, cwd=include.parent)
    if got.returncode != 0:
        print("\n".join("      " + line for line in got.stderr.splitlines()[:12]))
        raise SystemExit(f"FAIL: {cxx} could not read the public headers")
    walker = ApiWalker(include)
    for doc in documents(got.stdout):
        walker.visit(doc, [], True)
    return walker.found


# ---------------------------------------------------------------------------
# Who is called
# ---------------------------------------------------------------------------

def demangle(cxxfilt: str, names: list[str]) -> dict[str, str]:
    if not names:
        return {}
    got = subprocess.run([cxxfilt], input="\n".join(names) + "\n", capture_output=True,
                         text=True, check=True)
    out = got.stdout.splitlines()
    if len(out) != len(names):
        raise SystemExit(f"FAIL: {cxxfilt} gave {len(out)} names for {len(names)}")
    return dict(zip(names, out))


OPERATOR = re.compile(r"\boperator(\(\)|\[\]|->\*?|<=>|<<=|>>=|<<|>>|<=|>=|==|!=|&&|\|\||\+\+|--"
                      r"|[-+*/%^&|~!=<>,]=?|\s+(?:new|delete)(?:\[\])?|\s+[^(]+?(?=\())")


def plain_name(demangled: str) -> str:
    """`Player& rmp::Scene::spawn<Player>(int) const` -> `rmp::Scene::spawn`: the
    qualified name with every template argument list and the return type gone."""
    s = re.sub(r"\[abi:[^\]]*\]", "", demangled)
    s = re.sub(r" \[clone [^\]]*\]$", "", s)
    # Not a parameter list: `(anonymous namespace)::Marker& rmp::global<...>()`.
    s = re.sub(r"\(anonymous [a-z]+\)", "anonymous", s)
    s = re.sub(r"^decltype\(auto\) ", "", s)
    saved: list[str] = []

    def keep(m):
        text = m.group(0)
        # A conversion is called by its type as clang's AST writes it: with no namespace in front
        # and no arguments, `operator std::basic_string_view<char, ...>` there `basic_string_view`.
        if re.match(r"operator\s+(?!new\b|delete\b)", text):
            while (shorter := re.sub(r"<[^<>]*>", "", text)) != text:
                text = shorter
            text = re.sub(r"\b\w+::", "", text).rstrip()
        saved.append(text)
        return f"operator@{len(saved) - 1}@"

    s = OPERATOR.sub(keep, s)
    while True:
        shorter = re.sub(r"<[^<>]*>", "", s)
        if shorter == s:
            break
        s = shorter
    cut = s.find("(")
    head = s if cut < 0 else s[:cut]
    m = re.search(r"([\w:~@]+)\s*$", head)
    name = m.group(1) if m else head.strip()
    return re.sub(r"operator@(\d+)@", lambda m: saved[int(m.group(1))], name)


def symbol(name: str) -> str:
    """A profile name without the `file:` llvm puts before a local function's."""
    head, sep, tail = name.rpartition(":")
    return tail if sep and tail.startswith("_Z") else name


def functions_of(lcov: str, root: Path, cxxfilt: str) -> set[tuple[str, str]]:
    """(file, name) of each function with code in src/rmp and include/rmp, counted as the
    proofs count them: a name once a file, whatever it is overloaded for, and a template
    once. A lambda is part of the function it is in, whose name comes out of its own;
    the names a demangler gives back as they were are lambdas too, generic ones."""
    here, symbols = None, set()
    for raw in lcov.splitlines():
        tag, _, value = raw.partition(":")
        if tag == "SF":
            here = relative(value, root)
        elif tag == "FN" and here is not None and here.startswith(("src/rmp/", "include/rmp/")):
            symbols.add((here, symbol(value.split(",", 1)[1])))
    names = demangle(cxxfilt, sorted({name for _, name in symbols}))
    return {(rel, plain_name(names[name])) for rel, name in symbols
            if not names[name].startswith("_Z")}


def judge_badges(path: Path, lines: Share, conditions: Share, functions: int, out: Verdicts):
    """What the README says, against this run: never more than there is."""
    if not path.is_file():
        out.fatal.append(f"{path} does not exist: --update in the image writes it")
        return
    said, problems = badges.read_numbers(path.read_text())
    problems += [] if problems else badges.missing(said, badges.IN_COVERAGE)
    out.fatal += problems
    if problems:
        return
    for key, what, share in (("lines", "lines", lines), ("mcdc", "conditions", conditions)):
        says = f"tools/badges.txt says {said[key]} % of the {what}, and it is {share}"
        if said[key] * share.of > share.have * 100:
            out.gated.append(f"{says}: the README would say more than there is")
        elif (said[key] + STALE) * share.of <= share.have * 100:
            out.gated.append(says)
    if abs(said["functions"] - functions) * 100 >= STALE * functions:
        out.gated.append(f"tools/badges.txt says {said['functions']} functions, and there are "
                         f"{functions}")


def uncalled(api: dict[str, Api], functions: dict[str, int], cxxfilt: str) -> list[Api]:
    called = [symbol(n) for n, count in functions.items() if count > 0]
    mangled = [a.mangled for a in api.values() if a.mangled]
    names = demangle(cxxfilt, sorted(set(called) | set(mangled)))
    called_exact = {names[n] for n in called}
    called_plain = {plain_name(names[n]) for n in called}
    out = []
    for a in api.values():
        hit = (names[a.mangled] in called_exact) if a.mangled else (a.name in called_plain)
        if not hit:
            out.append(a)
    return sorted(out, key=lambda a: a.key)


def judge_untested(api: dict[str, Api], missing: list[Api], listed: dict[str, None],
                   out: Verdicts):
    missing_keys = {a.key for a in missing}
    for a in missing:
        if a.key not in listed:
            out.gated.append(f"{a.key} ({a.where}) is public and no test calls it: test it "
                             "(tools/untested_api.txt only shrinks)")
    for key in sorted(listed):
        if key not in api:
            out.fatal.append(f"tools/untested_api.txt lists `{key}`, and it is no public "
                             "function any more: remove the line")
        elif key not in missing_keys:
            out.gated.append(f"tools/untested_api.txt lists `{key}`, and a test calls it "
                             "now: remove the line")


# ---------------------------------------------------------------------------
# Writing it down
# ---------------------------------------------------------------------------

FLOOR_HEADER = """\
# Per file of src/rmp/, in percent, measured inside the pinned build image by
# tools/coverage_check.sh and rounded down: the lines the tests run, and then the
# conditions they have shown to decide (MC/DC), where the file has an && or an ||.
# Each floor only rises: tools/coverage_report.py fails a file below one, and one
# STALE points or more above it. `bash tools/coverage_check.sh --update` in the image
# raises them to what it measured; lowering one is an edit somebody has to explain.
"""

UNTESTED_HEADER = """\
# Public functions of include/rmp/ that no test calls: the debt, one per line,
# exactly as tools/coverage_report.py prints them. It only shrinks -- a new
# public function arrives with a test, and a line whose function a test now
# calls, or that is gone, fails until it is removed (--update removes it).
"""


def write_floor(path: Path, measured: dict[str, Measure]):
    body = "".join(f"{rel:36} {m.written()}\n" for rel, m in sorted(measured.items())
                   if m.lines.of)
    path.write_text(FLOOR_HEADER.replace("STALE", str(STALE)) + body)


def write_untested(path: Path, keys):
    path.write_text(UNTESTED_HEADER + "".join(f"{k}\n" for k in sorted(keys)))


def summary(rows, total: Measure, blind, api, missing, gate: bool, failed: list[str]) -> str:
    out = ["## Coverage of src/rmp\n",
           f"**{total.lines}** of {total.lines.of} lines ({total.lines.have} run"
           f"{f', {total.excluded} marked out' if total.excluded else ''}); "
           f"**{total.conditions}** of {total.conditions.of} conditions shown to decide (MC/DC); "
           f"{len(missing)} of {len(api)} public functions are called by no test.",
           "" if gate else "\n_Outside the pinned image: the floors and the list were printed, "
           "not enforced._", "",
           "| file | lines | run | % | floor | conditions | shown | % | floor | |",
           "|---|---:|---:|---:|---:|---:|---:|---:|---:|---|"]
    for rel, m, (want, shown), verdict in rows:
        cells = [f"`{rel}`", m.lines.of, m.lines.have, f"{m.lines.percent():.2f}",
                 "" if want is None else want]
        cells += ([m.conditions.of, m.conditions.have, f"{m.conditions.percent():.2f}",
                   "" if shown is None else shown] if m.conditions.of else [""] * 4)
        cells.append("" if verdict == "ok" else verdict)
        out.append("| " + " | ".join(map(str, cells)) + " |")
    if failed:
        out += ["", "### Failed", ""] + [f"- {f}" for f in failed]
    if blind:
        out += ["", f"### Decisions clang cannot measure ({len(blind)})", ""]
        out += [f"- `{rel}:{line}` -- {why}" for rel, line, why in blind]
    out += ["", f"### Public functions no test calls ({len(missing)})", ""]
    out += [f"- `{a.key}` -- {a.where}" for a in missing]
    return "\n".join(out) + "\n"


def counted(m: Measure) -> dict:
    return {"lines": m.lines.of, "covered": m.lines.have, "excluded": m.excluded,
            "percent": round(m.lines.percent(), 2), "conditions": m.conditions.of,
            "shown": m.conditions.have, "mcdc": round(m.conditions.percent(), 2)}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--lcov", type=Path, required=True)
    ap.add_argument("--mcdc", type=Path, required=True, help="llvm-cov export's JSON")
    ap.add_argument("--build-log", type=Path, help="what clang said while it compiled: the "
                                                   "decisions it cannot measure")
    ap.add_argument("--compile-commands", type=Path)
    ap.add_argument("--root", type=Path, default=REPO, help="the tree whose src/rmp is measured")
    ap.add_argument("--include", type=Path, help="the folder holding rmp/*.h (default ROOT/include)")
    ap.add_argument("--floor", type=Path, default=FLOOR)
    ap.add_argument("--untested", type=Path, default=UNTESTED)
    ap.add_argument("--badges", type=Path, default=badges.MEASURED)
    ap.add_argument("--cxx", default=os.environ.get("RMP_CLANGXX") or "clang++")
    ap.add_argument("--cxxfilt", default="llvm-cxxfilt")
    ap.add_argument("--out", type=Path, help="where coverage.json, summary.md, mcdc.txt and "
                                             "the measured untested_api.txt go")
    ap.add_argument("--strict", action="store_true", help="gate outside the build image too")
    ap.add_argument("--update", action="store_true", help="raise the floors, shrink the list")
    args = ap.parse_args(argv)

    root = args.root.resolve()
    include = (args.include or root / "include").resolve()
    for tool in (args.cxx, args.cxxfilt):
        if shutil.which(tool) is None:
            print(f"FAIL: {tool} is not on PATH")
            return 1
    gate = IMAGE_MANIFEST.is_file() or args.strict

    lcov = args.lcov.read_text()
    lines_by_file, functions = read_lcov(lcov)
    verdicts = Verdicts()
    # What --update cannot mend: it would write numbers out of a run that is wrong.
    measured, undecided, blind, structural = measure_files(root, lines_by_file,
                                                           read_mcdc(args.mcdc.read_text()))
    if args.build_log:
        blind = sorted(blind + unmeasured(args.build_log.read_text(errors="replace"), root))
    floors, problems = read_list_file(args.floor, parse_floor)
    structural += problems
    listed, problems = read_list_file(args.untested, lambda line: (line, None))
    structural += problems
    verdicts.fatal += structural
    if not args.floor.is_file():
        verdicts.fatal.append(f"{args.floor} does not exist: --update in the image writes it")

    rows: list = []
    judge_floors(measured, floors, verdicts, rows)
    api = public_api(args.cxx, include, api_flags(args.compile_commands, root, include))
    missing = uncalled(api, functions, args.cxxfilt)
    judge_untested(api, missing, listed, verdicts)

    total = Measure()
    for m in measured.values():
        for add, to in ((m.lines, total.lines), (m.conditions, total.conditions)):
            to.of += add.of
            to.have += add.have
        total.excluded += m.excluded
    there_are = len(functions_of(lcov, root, args.cxxfilt))
    judge_badges(args.badges, total.lines, total.conditions, there_are, verdicts)

    def label(verdict: str) -> str:
        if verdict == "ok":
            return "ok"
        if args.update and verdict != "below":
            return "note"  # what --update is about to write
        return "FAIL" if gate or verdict == "no floor" else "note"

    def shares(share: Share, want) -> str:
        return (f"{share.have:5}/{share.of:<5} {share.percent():6.2f}%  floor "
                f"{'-' if want is None else want:<3}")

    print("== coverage: src/rmp, its lines and its conditions (MC/DC) ==")
    for rel, m, (want, shown), verdict in rows:
        extra = f" ({m.excluded} marked out)" if m.excluded else ""
        both = shares(m.lines, want) + (f"  {shares(m.conditions, shown)}" if m.conditions.of
                                        else "")
        print(f"  {label(verdict):5} {rel:36} {both.rstrip()}{extra}")
    print(f"  TOTAL lines {total.lines.have}/{total.lines.of} {total.lines}, conditions "
          f"{total.conditions.have}/{total.conditions.of} {total.conditions}"
          + (f"  ({total.excluded} lines marked out)" if total.excluded else "")
          + f", functions {there_are}")
    if blind:
        print(f"== coverage: {len(blind)} decisions clang cannot measure ==")
        for rel, line, why in blind:
            print(f"  {rel}:{line}: {why}")
    print(f"== coverage: {len(missing)} of {len(api)} public functions no test calls "
          f"({len(listed)} listed in {args.untested.name}) ==")

    failed = verdicts.fatal + (verdicts.gated if gate else [])
    # Under --update what it is about to mend is a note; what it cannot, a FAIL.
    for line in verdicts.fatal:
        print(f"{'note' if args.update and line not in structural else 'FAIL'}: {line}")
    for line in verdicts.gated:
        mends = args.update and line not in verdicts.below
        print(f"{'FAIL' if gate and not mends else 'note'}: {line}")

    if args.out:
        args.out.mkdir(parents=True, exist_ok=True)
        (args.out / "coverage.json").write_text(json.dumps({
            "gated": gate,
            "total": {**counted(total), "functions": there_are},
            "files": {rel: {**counted(m), "floor": want, "mcdc_floor": shown}
                      for rel, m, (want, shown), _ in rows},
            "unmeasured": [{"file": rel, "line": line, "why": why} for rel, line, why in blind],
            "uncalled": [{"function": a.key, "where": a.where} for a in missing],
            "failed": failed,
        }, indent=1) + "\n")
        (args.out / "summary.md").write_text(
            summary(rows, total, blind, api, missing, gate, failed))
        (args.out / "mcdc.txt").write_text(not_shown(undecided))
        write_untested(args.out / "untested_api.txt", [a.key for a in missing])

    if args.update:
        if not gate:
            print("FAIL: --update writes numbers measured in the pinned build image, and this "
                  "is not it (--strict to write them anyway)")
            return 1
        if structural:
            print("FAIL: nothing was written: the problems above make the numbers wrong")
            return 1
        if verdicts.below:
            print("FAIL: nothing was written: --update raises floors and never lowers one")
            return 1
        write_floor(args.floor, measured)
        keep = listed.keys() & {a.key for a in missing} if args.untested.is_file() else \
            {a.key for a in missing}
        write_untested(args.untested, keep)
        counted_ones = badges.read_numbers(args.badges.read_text())[0] if args.badges.is_file() else {}
        args.badges.write_text(badges.written(counted_ones | {
            "lines": total.lines.floor(), "mcdc": total.conditions.floor(), "functions": there_are}))
        print(f"  wrote {args.floor.name}, {args.untested.name} and {args.badges.name}")
        return 0

    if failed:
        print(f"FAIL: {len(failed)} problem(s) above")
        return 1
    print(f"PASS: {total.lines} of src/rmp's lines run, and {total.conditions} of its conditions "
          "are shown to decide"
          + ("" if gate else " (not the pinned image: the floors were printed, not enforced)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
