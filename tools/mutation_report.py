#!/usr/bin/env python3
"""The mutation scores, held to their floors.

tools/mutation.sh runs Mull (C++) or mutmut (Python) over one module and
hands this the report the tool wrote -- read as data, never from what it
printed: Mull's Mutation Testing Elements JSON, mutmut's mutants/<file>.meta
files. This compares it with tests/mutation/floors/<module>.txt:

    # one line saying what the module is
    kind        cxx | py
    sources     the files mutated, repository paths
    tests       cxx: a test program and its arguments, one line a program
                py:  the test files pytest runs
    select      py only, optional: mutmut's mutant names, globs allowed
    floor       the score that has to hold, 0-100, or `-` for not measured
    equivalent  <mutant> <why no test can kill it>    (any number)

The score is the mutants a test detected -- killed, timed out, crashed --
over every mutant but the equivalent ones, in percent. A mutant no test
reaches counts against it: it is a test nobody wrote.

  - Below the floor fails.
  - A floor below the score rounded down to 5 fails too: raise it in the
    commit that earned it (--update writes it). The floor only rises; a lower
    one is a hand edit a reviewer reads.
  - An `equivalent` line whose mutant a test now kills, or that is gone, fails
    until the line goes. The list only shrinks, and every line says why.
  - `-` is a module nobody has measured yet: printed, never failed. The
    weekly run measures each one; its package sets the floor.

A C++ mutant is named by the text of its line, and never by the line's number,
which any edit above it moves: in December 2026 two floors (app, save) fell under
46 equivalent mutants whose own code nobody had touched, and three of a third
module's (value) had moved since it was last measured.

    equivalent cxx_le_to_lt:src/rmp/random/random.cpp:5 `if (max <= min) return min;` why

It is Mull's operator, the file, the column in that text, and the text; with ` 2/3`
after it for the second of the three lines of the file that say the same. A line
that says something else now is another mutant, and has to be looked at again.
--survivors prints what no test killed in these words.

Standard library only.
"""

from __future__ import annotations

import argparse
import difflib
import fnmatch
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FLOORS = REPO / "tests" / "mutation" / "floors"
KINDS = ("cxx", "py")
KEYS = ("kind", "sources", "tests", "select", "floor", "equivalent")

# What a mutant came to, in Mull's words and mutmut's exit codes, as one of
# DETECTED, UNDETECTED or NOT_COUNTED.
DETECTED, UNDETECTED, NOT_COUNTED, UNFINISHED = "detected", "undetected", "not counted", "unfinished"
MULL_STATUS = {
    "Killed": DETECTED, "Timeout": DETECTED, "RuntimeError": DETECTED,
    "Survived": UNDETECTED, "NoCoverage": UNDETECTED,
    "CompileError": NOT_COUNTED, "Ignored": NOT_COUNTED, "Pending": UNFINISHED,
}
# mutmut 3's status_by_exit_code (mutmut/stats.py), read as above.
MUTMUT_EXIT = {
    1: DETECTED, 3: DETECTED, 36: DETECTED, 24: DETECTED, -24: DETECTED, 152: DETECTED,
    255: DETECTED, -11: DETECTED, -9: DETECTED,
    0: UNDETECTED, 5: UNDETECTED, 33: UNDETECTED,
    34: NOT_COUNTED, 37: NOT_COUNTED,
    None: UNFINISHED, 2: UNFINISHED,
}


# How a floor file names a mutant of Mull's (above).
PLACE = re.compile(r"^(?P<mutator>\w+):(?P<path>[^\s:]+):(?P<column>\d+) `(?P<text>.+?)`"
                   r"(?: (?P<nth>\d+)/(?P<of>\d+))?(?: +(?P<why>.*))?$")


class FloorError(Exception):
    """A floor file that does not say what it must."""


@dataclass
class Floor:
    name: str
    kind: str = ""
    sources: list[str] = field(default_factory=list)
    tests: list[list[str]] = field(default_factory=list)
    select: list[str] = field(default_factory=list)
    floor: int | None = None
    equivalent: dict[str, str] = field(default_factory=dict)
    floor_line: int = 0


def parse_floor(text: str, name: str) -> Floor:
    """A floor file, every mistake refused with its line."""
    out = Floor(name=name)
    seen: set[str] = set()
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        key, _, rest = line.partition(" ")
        rest = rest.strip()
        where = f"{name}:{number}"
        if key not in KEYS:
            raise FloorError(f"{where}: unknown key {key!r}; the keys are {', '.join(KEYS)}")
        if not rest:
            raise FloorError(f"{where}: {key} says nothing")
        if key in ("kind", "sources", "floor", "select") and key in seen:
            raise FloorError(f"{where}: a second {key} line")
        seen.add(key)
        if key == "kind":
            if rest not in KINDS:
                raise FloorError(f"{where}: kind is {' or '.join(KINDS)}, not {rest!r}")
            out.kind = rest
        elif key == "sources":
            out.sources = rest.split()
        elif key == "tests":
            out.tests.append(rest.split())
        elif key == "select":
            out.select = rest.split()
        elif key == "floor":
            if rest == "-":
                out.floor = None
            elif re.fullmatch(r"\d{1,3}", rest) and 0 <= int(rest) <= 100:
                out.floor = int(rest)
            else:
                raise FloorError(f"{where}: floor is a whole number from 0 to 100, or -; not {rest!r}")
            out.floor_line = number
        elif key == "equivalent":
            place = PLACE.match(rest)
            mutant, _, why = rest.partition(" ")
            if place:
                why = place["why"] or ""
                mutant = rest.removesuffix(why).strip()
            elif out.kind == "cxx":
                raise FloorError(f"{where}: a C++ mutant is `operator:file:column `the line's text``, "
                                 f"as --survivors prints it; not {mutant!r}")
            if len(why.strip()) < 10:
                raise FloorError(f"{where}: an equivalent mutant says why no test can kill it")
            if mutant in out.equivalent:
                raise FloorError(f"{where}: {mutant} is listed twice")
            out.equivalent[mutant] = why.strip()
    for key in ("kind", "sources", "tests", "floor"):
        if key not in seen:
            raise FloorError(f"{name}: no {key} line")
    if out.select and out.kind != "py":
        raise FloorError(f"{name}: select is mutmut's, for kind py")
    return out


def load_floors(folder: Path = FLOORS) -> dict[str, Floor]:
    return {p.stem: parse_floor(p.read_text(encoding="utf-8"), p.name)
            for p in sorted(folder.glob("*.txt"))}


# --- reading what the tools wrote -------------------------------------------

def mull_mutants(report: dict, sources: list[str]) -> dict[str, str]:
    """Mutant id -> verdict, from Mull's Elements JSON. The id is Mull's
    `mutator:path:line:column`, with the path cut back to the repository's:
    Mull writes it absolute, and a checkout's folder is not part of a mutant."""
    out: dict[str, str] = {}
    for path, entry in (report.get("files") or {}).items():
        rel = next((s for s in sources if path.endswith("/" + s) or path == s), None)
        if rel is None:
            continue
        for mutant in entry.get("mutants") or []:
            start = mutant["location"]["start"]
            mid = f"{mutant['mutatorName']}:{rel}:{start['line']}:{start['column']}"
            out[mid] = MULL_STATUS.get(mutant.get("status"), UNFINISHED)
    return out


def mutmut_mutants(meta: dict, select: list[str] | None = None) -> dict[str, str]:
    """Mutant name -> verdict, from one of mutmut's mutants/<file>.meta --
    only the mutants `select` names (mutmut's globs), when it names any.
    mutmut writes every mutant of the file into the .meta and leaves the ones
    it was not asked to run at null: read whole, they were a run that never
    finished, and a floor file with a select line could not pass."""
    return {name: MUTMUT_EXIT.get(code, UNDETECTED)
            for name, code in (meta.get("exit_code_by_key") or {}).items()
            if not select or any(fnmatch.fnmatchcase(name, glob) for glob in select)}


def placed(floor: Floor, root: Path) -> tuple[dict[str, str], list[str]]:
    """The `equivalent` mutants by the ids this tree gives them -- `mutator:path:line:column`,
    as Mull reports them -- and what is wrong with those it has none for."""
    ids: dict[str, str] = {}
    fails: list[str] = []
    name = floor.name.removesuffix(".txt")
    texts: dict[str, list[str]] = {}
    for mutant, why in floor.equivalent.items():
        place = PLACE.match(mutant)
        if not place:
            ids[mutant] = why
            continue
        path = place["path"]
        if path not in texts:
            source = root / path
            texts[path] = source.read_text(encoding="utf-8").splitlines() if source.is_file() else []
        at = [i for i, line in enumerate(texts[path], 1) if line.strip() == place["text"]]
        if not at:
            fails.append(f"{name}: equivalent {mutant}: {path} says that nowhere now. The code "
                         "changed, so it is another mutant: look at it again, or take its line out.")
        elif len(at) != int(place["of"] or 1):
            fails.append(f"{name}: equivalent {mutant}: {path} says that {len(at)} time(s) now, so "
                         "which one is meant has to be said again, as ` 2/3`.")
        elif not 0 < int(place["nth"] or 1) <= len(at):
            fails.append(f"{name}: equivalent {mutant}: there is no such one of {len(at)}")
        else:
            line = at[int(place["nth"] or 1) - 1]
            text = texts[path][line - 1]
            indent = len(text) - len(text.lstrip())
            ids[f"{place['mutator']}:{path}:{line}:{int(place['column']) + indent}"] = why
    return ids, fails


def in_words(mutant: str, root: Path) -> str:
    """A mutant of Mull's as a floor file names it."""
    mutator, path, line, column = mutant.rsplit(":", 3)
    lines = (root / path).read_text(encoding="utf-8").splitlines()
    text = lines[int(line) - 1]
    at = [i for i, other in enumerate(lines, 1) if other.strip() == text.strip()]
    nth = f" {at.index(int(line)) + 1}/{len(at)}" if len(at) > 1 else ""
    return f"{mutator}:{path}:{int(column) - len(text) + len(text.lstrip())} `{text.strip()}`{nth}"


# In mutmut's copy of a file each mutant is its whole function written again, one after
# another, the original first: where one starts, and what comes after the last.
MUTANT = re.compile(r"\s*(?:async )?def (x\S*__mutmut_(?:orig|\d+))\(")
MUTANTS_END = re.compile(r"mutants_x\S*__mutmut\[")


def changes(source: Path, names: list[str]) -> list[str]:
    """What each of those mutants of mutmut's changes, `name: was => is`, from its copy of
    the file. The name alone is a number."""
    if not source.is_file():
        return names
    short = {name: name.rpartition(".")[2] for name in names}
    original = {name: re.sub(r"\d+$", "orig", short[name]) for name in names}
    wanted = {*short.values(), *original.values()}
    bodies: dict[str, list[str]] = {}
    body: list[str] | None = None
    with source.open(encoding="utf-8") as lines:
        for line in lines:
            start = MUTANT.match(line)
            if start or MUTANTS_END.match(line):
                body = bodies.setdefault(start[1], []) if start and start[1] in wanted else None
            elif body is not None:
                body.append(line.strip())
    out = []
    for name in names:
        diff = list(difflib.unified_diff(bodies.get(original[name], []), bodies.get(short[name], []),
                                         n=0, lineterm=""))[2:]
        was, now = (" ".join(line[1:] for line in diff if line[0] == sign) for sign in "-+")
        out.append(f"{name}: {was} => {now}")
    return out


def survivors(floor: Floor, mutants: dict[str, str], root: Path,
              copies: list[Path] | None = None) -> list[str]:
    """What no test killed and the floor file does not list: a C++ one in its words, by
    line, and a Python one with what it changes, read in `copies`, mutmut's of the files."""
    listed, _ = placed(floor, root)
    left = [m for m, v in mutants.items() if v == UNDETECTED and m not in listed]
    if floor.kind != "cxx":
        left.sort(key=lambda m: (m.rpartition("_")[0], int(m.rpartition("_")[2])))
        out = []
        for copy in copies or []:
            module = ".".join(copy.with_suffix("").parts[-2:]) + "."
            out += changes(copy, [m for m in left if m.startswith(module)])
        return out
    left.sort(key=lambda m: (m.split(":")[1], *map(int, m.split(":")[2:])))
    return [f"{':'.join(m.split(':')[1:3])}: {in_words(m, root)}" for m in left]


# --- the verdict -------------------------------------------------------------------

def floor5(score: float) -> int:
    return int(score // 5) * 5


def check(floor: Floor, mutants: dict[str, str],
          root: Path = REPO) -> tuple[list[str], list[str], float | None]:
    """(ok lines, failures, score) of one module. `root` is the tree that was mutated."""
    ok: list[str] = []
    fails: list[str] = []
    name = floor.name.removesuffix(".txt")
    if not mutants:
        return ok, [f"{name}: the report holds no mutant of {' '.join(floor.sources)}: "
                    "nothing was mutated, or the report is of something else"], None
    unfinished = sorted(m for m, v in mutants.items() if v == UNFINISHED)
    if unfinished:
        fails.append(f"{name}: {len(unfinished)} mutant(s) never got a verdict, the run did "
                     f"not finish: {', '.join(unfinished[:5])}")
    equivalent, gone = placed(floor, root)
    fails += gone
    for mutant in sorted(equivalent):
        verdict = mutants.get(mutant)
        if verdict is None:
            fails.append(f"{name}: equivalent {mutant} is not in the report: Mull mutates that "
                         "line no more, or not there. Take its line out, or list the new one.")
        elif verdict == DETECTED:
            fails.append(f"{name}: equivalent {mutant} is killed now: it was not equivalent. "
                         "Take its line out.")
    counted = {m: v for m, v in mutants.items()
               if v in (DETECTED, UNDETECTED) and m not in equivalent}
    if not counted:
        fails.append(f"{name}: every mutant is excluded; there is no score")
        return ok, fails, None
    detected = sum(1 for v in counted.values() if v == DETECTED)
    score = 100.0 * detected / len(counted)
    line = (f"{name:20} {score:6.2f}%  {detected}/{len(counted)} detected, "
            f"{len(equivalent)} equivalent")
    if floor.floor is None:
        ok.append(f"{line}  (no floor yet: {floor5(score)} would be it)")
    elif score < floor.floor:
        fails.append(f"{line} -- below its floor of {floor.floor}")
    elif floor5(score) > floor.floor:
        fails.append(f"{line} -- the floor is {floor.floor}: raise it to {floor5(score)} "
                     f"(bash tools/mutation.sh update {name})")
    else:
        ok.append(f"{line}  (floor {floor.floor})")
    return ok, fails, score


def raised(text: str, floor: Floor, score: float) -> str:
    """The floor file with its floor raised to the score rounded down to 5 --
    never lowered, and a `-` is a hand edit."""
    if floor.floor is None or floor5(score) <= floor.floor:
        return text
    lines = text.splitlines(keepends=True)
    lines[floor.floor_line - 1] = re.sub(r"\d+", str(floor5(score)), lines[floor.floor_line - 1], count=1)
    return "".join(lines)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("module", help="tests/mutation/floors/<module>.txt")
    parser.add_argument("--mull", type=Path, action="append", default=[],
                        help="Mull's Elements JSON (one per test program)")
    parser.add_argument("--mutmut", type=Path, action="append", default=[],
                        help="mutmut's mutants/<file>.meta (one per source)")
    parser.add_argument("--floors", type=Path, default=FLOORS)
    parser.add_argument("--update", action="store_true",
                        help="raise the floor to the score rounded down to 5")
    parser.add_argument("--root", type=Path, default=REPO, help="the tree that was mutated")
    parser.add_argument("--survivors", action="store_true",
                        help="print what no test killed: a C++ mutant in the words of an "
                             "`equivalent` line, a Python one with what it changes")
    parser.add_argument("--print", dest="show", choices=("kind", "sources", "tests", "select"),
                        help="one field of the floor file, for tools/mutation.sh")
    args = parser.parse_args(argv)

    path = args.floors / f"{args.module}.txt"
    if not path.is_file():
        print(f"FAIL: no {path}")
        return 1
    try:
        floor = parse_floor(path.read_text(encoding="utf-8"), path.name)
    except FloorError as e:
        print(f"FAIL: {e}")
        return 1
    if args.show:
        if args.show == "kind":
            print(floor.kind)
        elif args.show == "sources":
            print("\n".join(floor.sources))
        elif args.show == "tests":
            print("\n".join(" ".join(program) for program in floor.tests))
        else:
            print(" ".join(floor.select))
        return 0
    mutants: dict[str, str] = {}
    try:
        for report in args.mull:
            for mid, verdict in mull_mutants(json.loads(report.read_text()), floor.sources).items():
                # Killed by any program is killed.
                if mutants.get(mid) != DETECTED:
                    mutants[mid] = verdict
        for meta in args.mutmut:
            mutants.update(mutmut_mutants(json.loads(meta.read_text()), floor.select))
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
        print(f"FAIL: {args.module}: the report cannot be read: {e}")
        return 1
    if args.survivors:
        print("\n".join(survivors(floor, mutants, args.root,
                                  [meta.with_suffix("") for meta in args.mutmut])))
        return 0
    ok, fails, score = check(floor, mutants, args.root)
    if args.update and score is not None:
        # Raised first, then judged again: what --update cannot mend still fails.
        text = path.read_text(encoding="utf-8")
        new = raised(text, floor, score)
        if new != text:
            path.write_text(new, encoding="utf-8")
            shown = path.relative_to(REPO) if path.is_relative_to(REPO) else path
            print(f"  raised {shown} to {floor5(score)}")
            floor = parse_floor(new, path.name)
            ok, fails, score = check(floor, mutants, args.root)
    for line in ok:
        print(f"  ok    {line}")
    for line in fails:
        print(f"  FAIL  {line}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
