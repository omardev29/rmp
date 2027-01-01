#!/usr/bin/env python3
"""Proofs, with IKOS: no index past an end and no undefined arithmetic, for a file of any
size and however often a loop goes round (`rmp test ikos`).

    python3 tools/prove_ikos.py                every proof of the list, and what shows that
                                               each of them is one
    python3 tools/prove_ikos.py NAME...        those alone: a file's (aseprite), or one, by
                                               its function or as a line of this names it
    python3 tools/prove_ikos.py check          the comments and the list alone, with no IKOS
    python3 tools/prove_ikos.py --update       the same as with nothing, and the list written
                                               again when it only grew
    python3 tools/prove_ikos.py try [NAME...]  proofs that are not on the list: which would be

ESBMC (tools/prove.py) follows every path, bit by bit, up to a size and a number of loops
that the proof says. IKOS follows none: it computes, for every line, a set that has in it
every state the program can be in there, and says that no state of that set does wrong. So
it has no bound on a loop, and a file of 4096 bytes costs what one of 12 does. What it pays
for that: the set may have in it states there never are, and then it warns of a mistake
nobody can make. A proof with one such warning is not one, and is not on the list.

A proof on the list says so above it, in tests/prove/*.cpp beside ESBMC's, or in
tests/prove/ikos/*.cpp when only IKOS can end it:

    // PROVES src/rmp/assets/aseprite.cpp: Cursor, u8, u16
    // IKOS polyhedra
    // IKOS BREAKS src/rmp/assets/aseprite.cpp: `at < size` -> `at <= size`

  IKOS         what the sets are made of. `intervals`: each number has a lowest and a highest,
               in a second or two. `polyhedra`: what numbers have to do with each other, too
               (`at + count <= size`), in up to a few minutes. The library's texts and lists
               are of 1024 letters and 256 elements here, where a proof's WITH, which is
               ESBMC's, has a few; TEXT and ITEMS after the word say another number.
  IKOS BREAKS  a change to the code that IKOS has to see. The proof's own BREAKS are tried
               too, and one of them all has to be seen.

THE LIST, tests/prove/ikos.txt, is what IKOS proves today: each proof, the claims of it that
are proved, the changes that are seen, and every function of the framework it goes through. It
is written by --update and never gets shorter. Code changed so that IKOS no longer proves it is
changed back or written in another way that it does: the failure says which line it lost.

"SAFE" IS NOT TAKEN AT ITS WORD. IKOS says it of a program it never entered -- it said it of 26
of these proofs, with a constructor before them that it did not get out of. So, on every run:

  it got there     each proof is followed by a claim that is false. IKOS has to say so: a proof
                   it does not get to the end of proves nothing.
  what it went     every function of the list has been gone through, each block of it: a line
  through          IKOS takes to be out of reach is one it asked nothing of. The few there are
                   are counted in the list, and are never more.
  nothing ignored  IKOS says when it had to leave something out of its sets (a write through a
                   pointer it knows nothing of, a call of itself), and a function that has no
                   code here is one of the few of prove.UNSEEN. Either is a failure.
  it sees          the changes above; and tools/prove_lib/ikos/canaries.cpp, a program with one
                   mistake of each kind, where it has to find every one, and nothing in the same
                   program without them.

WHAT IT DOES NOT LOOK AT, whatever it says:
  a number with a point turned into a whole one that does not hold it, which is ESBMC's;
  an index past an array that is still inside the struct the array is in: src/rmp has no such
    array to index but a std::array, which asks of each index itself, and so does all of std/;
  a float inside a struct that nobody wrote;
  two threads, memory that is never freed, and whether a loop ends. And it is all of 64 bits.
The first three are in canaries.cpp too, where IKOS is held to not seeing them: the day it does,
this says so no longer.

Exit: 0 clean, or no IKOS here, which it says -- RMP_REQUIRE_IKOS=1, as CI sets it, makes that
a failure; 1 anything else.
"""

from __future__ import annotations

import argparse
import collections
import json
import os
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass, field
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prove  # noqa: E402  (what a proof is, and what it runs on)
from prove import Break, Proof  # noqa: E402

REPO = prove.REPO
PROOFS = prove.PROOFS
ALONE = PROOFS / "ikos"
LIST = PROOFS / "ikos.txt"
LIBRARY = prove.LIBRARY
CANARIES = LIBRARY / "ikos" / "canaries.cpp"
ENDLESS = "with_no_end"  # the one of them that has a loop with no end

CLANG, PP, ANALYZER = "clang++-14", "ikos-pp", "ikos-analyzer"

# What one question may take, in seconds. The longest there is takes a fifth of it.
LIMIT = 300
limit = [LIMIT]

# The most letters a text holds in the model and elements a list: IKOS pays nothing for more.
BOUNDS = {"TEXT": 1024, "ITEMS": 256}

# What a proof's sets are made of: its name here, IKOS's, and how it is narrowed, as IKOS's own
# driver does for each.
DOMAINS = {
    "intervals": ("interval", ["-narrowing-strategy=narrow"]),
    "polyhedra": ("apron-polka-polyhedra", ["-narrowing-strategy=meet", "-narrowing-iterations=2"]),
}

# Everything IKOS asks of a line, and the two that are about IKOS itself: `sound`, what it had
# to ignore, and `dca`, where it never came. `fca` names the functions that are called.
ANALYSES = ["boa", "nullity", "uva", "dbz", "sio", "shc", "poa", "dfa", "prover", "sound", "dca",
            "fca"]

# analyzer/include/ikos/analyzer/checker/kind.hpp and name.hpp, in their order. The canaries are
# what would tell that a new IKOS counts otherwise.
KINDS = """unreachable|an operand of no kind|a variable with nothing in it|a claim|a division by zero|
a shift past the width|-|an underflow|an overflow|-|-|-|a null pointer followed|-|-|-|
a pointer past what it points to|a pointer to nothing followed|memory it knows nothing of|-|-|gets()|
an index past an end|-|-|a write it ignored|a copy it ignored|a move it ignored|a fill it ignored|
a free() it ignored|a write of a function with no code|what a function with no code does|
a function that calls itself|-|-|assembly|a call of it does not know what|a call|-|a free()"""
KINDS = [k.strip() for k in KINDS.split("|")]
# What a check is of, in the words of the list: what a proof was really asked.
OF = {2: "variables", 4: "divisions", 5: "shifts", 7: "sums", 8: "sums", 12: "pointers",
      16: "pointers", 17: "pointers", 18: "pointers", 22: "indices", 39: "frees"}
UNREACHABLE, CLAIM, NULL, NO_CODE, CALL = 0, 3, 12, 31, 37
A_CALL = 14  # the kind of a statement: IKOS asks of every call whether the function is there
DEAD_CODE = 13
OK, WARNING, ERROR, NEVER = 0, 1, 2, 3

# What ikos-pp makes of clang's program before IKOS reads it: its own `basic`, but for the two
# passes that take out what nobody uses the result of. A read past the end of something is one of
# those as soon as nobody looks at what it read, and then there was nothing left to warn of.
PASSES = ["-mem2reg", "-globaldce", "-lowerswitch", "-remove-unreachable-blocks", "-loweratomic",
          "-lower-cst-expr", "-lower-select", "-mergereturn"]

# Functions with no code here that do nothing but give a number, which IKOS takes for any number;
# and __cxa_atexit, which is told what to destroy when the program ends, and no proof gets to that.
# What any other did is not known, and `sound`, which says so of all, is believed of those.
JUST_A_NUMBER = re.compile(
    r"(?:is|to)(?:alnum|alpha|digit|xdigit|space|punct|print|upper|lower)$|"
    r"(?:llvm\.)?(?:fabs|floor|ceil|sqrt|pow|sin|cos|tan|asin|acos|atan2?|exp2?|log(?:2|10)?|l?l?round|"
    r"l?l?rint|trunc|copysign|fmod|remainder|hypot|cbrt|fmin|fmax|minnum|maxnum|fmuladd|fma)"
    r"(?:[fl]|\.f(?:32|64|80))?$|__cxa_atexit$")

IKOS_LINE = re.compile(r"^// IKOS (intervals|polyhedra)((?: (?:TEXT|ITEMS) \d+)*)$")
IKOS_BREAKS = re.compile(r"^// IKOS BREAKS (.*)$")
HOLDS = re.compile(r"\bRMP_HOLDS\(")

FLAGS = ["-S", "-emit-llvm", "-w", "-g", "-O0", "-Xclang", "-disable-O0-optnone",
         "-fno-discard-value-names", "-std=gnu++20", "-fno-exceptions", "-D_FORTIFY_SOURCE=0",
         "-D__IKOS__",
         # The special functions of <cmath>, in terms of long double, which IKOS does not take.
         "-D_GLIBCXX_BITS_SPECFUN_H=1"]


@dataclass
class Asked:
    """A proof, and what its lines ask of IKOS."""
    proof: Proof
    domain: str
    bounds: dict[str, int]
    breaks: list[Break] = field(default_factory=list)  # IKOS's own, and then the proof's

    @property
    def label(self) -> str:
        return self.proof.label


class Wrong(NamedTuple):
    """A warning."""
    file: str
    line: int
    kind: str
    sure: bool
    function: str

    def __str__(self) -> str:
        return (f"{self.file}:{self.line}: {'is' if self.sure else 'may be'} {self.kind}, in "
                f"{self.function}")


@dataclass
class Found:
    """What IKOS said of one program."""
    wrong: list[Wrong] = field(default_factory=list)
    never: list[str] = field(default_factory=list)       # why this "safe" would not be one
    claims: set[int] = field(default_factory=set)        # the lines of the claims that hold
    functions: dict[tuple[str, str], int] = field(default_factory=dict)  # and lines never reached
    of: set[str] = field(default_factory=set)            # what it asked of them (OF)
    checks: int = 0
    seconds: float = 0


@dataclass
class Entry:
    """A proof of tests/prove/ikos.txt."""
    domain: str
    of: set[str]
    claims: str
    seen: list[str]
    functions: dict[tuple[str, str], int]


# ---------------------------------------------------------------------------------------------
# What is asked
# ---------------------------------------------------------------------------------------------

def read_asked(file: Path) -> tuple[list[Proof], list[Asked], list[str]]:
    """Every proof of a file, those of IKOS among them, and what is wrong with their lines."""
    proofs, problems = prove.read_proofs(file)
    if ALONE in file.parents:
        problems = [p for p in problems if "has no BREAKS line" not in p]
    lines = file.read_text().splitlines()
    where = file.relative_to(REPO).as_posix() if file.is_relative_to(REPO) else file.name
    asked = []
    for proof in proofs:
        at = next(i for i, line in enumerate(lines) if line.startswith(f"void {proof.name}() {{"))
        mine, breaks = None, []
        while at > 0 and lines[at - 1].startswith("//"):
            at -= 1
            line, here = lines[at], f"{where}:{at + 1}"
            if not line.startswith("// IKOS"):
                continue
            broken = IKOS_BREAKS.match(line)
            kind = IKOS_LINE.match(line)
            if broken:
                b = prove.BREAKS.match(broken[1])
                if b:
                    old, new = (x.replace("\\n", "\n") for x in (b[2], b[3]))
                    breaks.insert(0, Break(b[1], old, new))
                else:
                    problems.append(f"{here}: IKOS BREAKS is `// IKOS BREAKS file: `old` -> `new``")
            elif kind:
                words = kind[2].split()
                mine = (kind[1], {k: int(v) for k, v in zip(words[::2], words[1::2])})
            else:
                problems.append(f"{here}: IKOS takes `intervals` or `polyhedra`, and TEXT and "
                                "ITEMS after it, each with a number")
        if mine:
            asked.append(Asked(proof, mine[0], {**BOUNDS, **mine[1]},
                               breaks + [b for b in proof.breaks if b.bits == 64]))
        elif breaks:
            problems.append(f"{where}: {proof.name} has IKOS BREAKS, and no `// IKOS` line")
        elif ALONE in file.parents:
            problems.append(f"{where}: {proof.name} has no `// IKOS` line, and is nobody's")
    return proofs, asked, problems


def read_all() -> tuple[list[Proof], list[Asked], list[str]]:
    proofs, asked, problems = [], [], []
    for file in [*sorted(PROOFS.glob("*.cpp")), *sorted(ALONE.glob("*.cpp"))]:
        some, mine, wrong = read_asked(file)
        proofs += some
        asked += mine
        problems += wrong
    return proofs, asked, problems


# ---------------------------------------------------------------------------------------------
# The list
# ---------------------------------------------------------------------------------------------

HEAD = """\
# What IKOS proves of the framework today (`rmp test ikos`; tools/prove_ikos.py says what that is):
# no index past an end, no pointer followed that is null, freed or to nothing, no variable read
# before it is written, no signed overflow, no division by zero and no shift past a width, in every
# line of these functions, however they are reached from their proof. The tool says what IKOS does
# not look at, too.
#
# THIS LIST NEVER GETS SHORTER. A function that is in it stays proved: whoever changes its code runs
# `rmp test ikos` (in the build image: tools/dev_shell.sh ./rmp test ikos), and writes it so that IKOS
# still follows it. It is written by `python3 tools/prove_ikos.py --update`, and by hand never.
#
#   the proof            its domain; what it is asked of in these functions (one that is asked of
#                        variables alone says little: a function of floats has nothing else that
#                        IKOS looks at, and its numbers are ESBMC's); its claims that IKOS proves,
#                        of all it makes; and which of the changes above it are seen (N is the Nth
#                        of its BREAKS, IKOS's own first)
#     a file: functions  what it goes through. (N) after one: the places of it, of those where the
#                        code divides, that no run of the proof gets to, so nothing is said of them
"""
ENTRY = re.compile(r"^(\w+: [^|]+?) +\| (intervals|polyhedra) \| asked of ([a-z, ]+) \| "
                   r"claims (\d+ of \d+) \| sees ([\d, ]+)$")
NAME = re.compile(r"^(\S.*?)(?: \((\d+)\))?$")


def write_list(entries: dict[str, Entry]) -> str:
    functions = {f for e in entries.values() for f in e.functions}
    out = [HEAD, f"# {len(entries)} proofs, {len(functions)} functions\n"]
    for label in sorted(entries):
        e = entries[label]
        out.append(f"\n{label} | {e.domain} | asked of {', '.join(sorted(e.of))} | claims "
                   f"{e.claims} | sees {', '.join(e.seen)}\n")
        files = collections.defaultdict(list)
        for (path, name), dead in sorted(e.functions.items()):
            files[path].append(f"{name} ({dead})" if dead else name)
        for path, names in sorted(files.items()):
            line = f"    {path}:"
            for name in names:
                if len(line) + len(name) + 2 > 100:
                    out.append(line + "\n")
                    line = "       "
                line += f" {name},"
            out.append(line.rstrip(",") + "\n")
    return "".join(out)


def read_list(text: str) -> tuple[dict[str, Entry], list[str]]:
    entries: dict[str, Entry] = {}
    problems: list[str] = []
    now, path = None, ""
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        here = f"tests/prove/ikos.txt:{number}"
        if not line.startswith(" "):
            m = ENTRY.match(line)
            if not m:
                problems.append(f"{here}: not a proof as --update writes one")
                now = None
                continue
            now = entries[m[1]] = Entry(m[2], set(m[3].split(", ")), m[4], m[5].split(", "), {})
            continue
        if now is None:
            continue
        said = line.strip()
        if not line.startswith("     "):
            path, _, said = said.partition(": ")
        for name in filter(None, (n.strip() for n in said.split(","))):
            m = NAME.match(name)
            now.functions[(path, m[1])] = int(m[2] or 0)
    return entries, problems


def shorter(old: dict[str, Entry], new: dict[str, Entry]) -> list[str]:
    """What `new` no longer says and `old` did."""
    lost = []
    for label, was in old.items():
        now = new.get(label)
        if now is None:
            lost.append(f"{label}: it is no longer proved")
            continue
        for what in was.functions:
            path, name = what
            if what not in now.functions:
                lost.append(f"{label}: it no longer goes through {name} of {path}")
            elif now.functions[what] > was.functions[what]:
                lost.append(f"{label}: IKOS no longer gets to all it got to in {name} of {path}: "
                            f"{now.functions[what]} places out of reach, and there were "
                            f"{was.functions[what]}")
        for what in sorted(was.of - now.of):
            lost.append(f"{label}: it is no longer asked of {what}")
        for number in was.seen:
            if number not in now.seen:
                lost.append(f"{label}: it no longer sees the {number} of its BREAKS")
        if int(now.claims.split()[0]) < int(was.claims.split()[0]):
            lost.append(f"{label}: claims {now.claims} proved, and they were {was.claims}")
    return lost


def check(proofs: list[Proof], asked: list[Asked]) -> list[str]:
    """What is not true in the comments and in the list, with no IKOS."""
    problems = []
    for one in asked:
        for b in one.breaks:
            path = REPO / b.file
            count = path.read_text().count(b.old) if path.is_file() else -1
            if count != 1:
                times = "nowhere: there is no such file" if count < 0 else f"{count} times"
                problems.append(f"{one.proof.file.name}: {one.proof.name}: IKOS BREAKS {b.file}: "
                                f"`{b.old}` is there {times}, and has to be once")
    alone = [p for p in proofs if ALONE in p.file.parents]
    problems += prove.names_problems(alone)
    listed, wrong = read_list(LIST.read_text() if LIST.is_file() else "")
    problems += wrong
    labels = {a.label: a for a in asked}
    for label in listed:
        if label not in labels:
            problems.append(f"tests/prove/ikos.txt: {label}: there is no such proof with an `// IKOS` "
                            "line above it. This list never gets shorter")
        elif listed[label].domain != labels[label].domain:
            problems.append(f"{label}: `// IKOS {labels[label].domain}` above it, and the list says "
                            f"{listed[label].domain}: python3 tools/prove_ikos.py --update")
    for label in labels:
        if label not in listed:
            problems.append(f"{label}: IKOS is asked for it, and it is not in tests/prove/ikos.txt: "
                            "python3 tools/prove_ikos.py --update, in the build image")
    for path, name in sorted({f for e in listed.values() for f in e.functions}):
        text = (REPO / path).read_text() if (REPO / path).is_file() else ""
        # A constructor or a destructor that nobody wrote is its class's.
        word = re.sub(r"(^~)|( lambda$)", "", name.split("::")[-1])
        if name != "a lambda" and not re.search(rf"(?<![\w>.]){re.escape(word)}(?!\w)", text):
            problems.append(f"tests/prove/ikos.txt: {path} has no {name}: a function that was given "
                            "another name is proved under it (--update)")
    return problems + marks(listed)


# Every source of the framework with functions of the list in it names them, above its first
# #include, so that nobody learns from CI that they were proved. --update writes it. The public
# headers say nothing: what is in them is a game's to read.
MARK = "// PROVED BY IKOS, in the framework's tests/prove/ikos.txt:"
MARKED = re.compile(r"^// PROVED BY IKOS.*\n(?://     .*\n)*\n?", re.M)


def mark_of(names: set[str]) -> str:
    line, out = MARK, []
    for name in sorted(names):
        if len(line) + len(name) + 2 > 100:
            out.append(line)
            line = "//    "
        line += f" {name},"
    return "\n".join([*out, line.rstrip(",")]) + "\n\n"


def marks(listed: dict[str, Entry], write: bool = False) -> list[str]:
    """What the sources say that the list does not, or the other way round; put right, to `write`."""
    here = collections.defaultdict(set)
    for entry in listed.values():
        for path, name in entry.functions:
            if not name.endswith(" lambda"):
                here[path].add(name)
    problems = []
    for path in sorted((REPO / "src/rmp").rglob("*")):
        if path.suffix not in (".cpp", ".h") or "generated" in path.parts:
            continue
        rel, text = path.relative_to(REPO).as_posix(), path.read_text()
        wanted = mark_of(here[rel]) if rel in here else ""
        said = MARKED.search(text)
        if (said[0] if said else "") == wanted:
            continue
        if write:
            text = MARKED.sub("", text, count=1)
            at = re.search(r"^#include", text, re.M) or re.search(r"\Z", text)
            path.write_text(text[:at.start()] + wanted + text[at.start():])
        else:
            problems.append(f"{rel}: its `// PROVED BY IKOS` line is not what tests/prove/ikos.txt says of "
                            "it: python3 tools/prove_ikos.py --update")
    return problems


# ---------------------------------------------------------------------------------------------
# What IKOS is given
# ---------------------------------------------------------------------------------------------

LABEL = re.compile(r'^(?:"([^"]+)"|([\w.$-]+)):')
# Where a loop over a range asks whether it is over: `it != end` at the head of ours, and
# `next == end` at the foot of those clang writes to make an array's elements, or, from the last
# one down, to destroy them.
HEAD_OF_LOOP = re.compile(r"(?:for|while|do)\.cond\d*$")
AT_THE_END = re.compile(r"^  (%\S+) = icmp (ne|eq) (\S.*\*) (%[^\s,]+), (%[^\s,]+)(.*)$")
ARRAYS = {"%arrayctor.done": ("ule", "uge"), "%arrayinit.done": ("ule", "uge"),
          "%arraydestroy.done": ("uge", "ule")}


ALLOCA = re.compile(r"^  (%[\w.$-]+|%\"[^\"]+\") = alloca ([^,]+), align")
SUCCESSOR = re.compile(r"\blabel (%[\w.$-]+|%\"[^\"]+\")")


def held(function: list[str]) -> list[str]:
    """A function's lines, with every variable that may be read before it is written kept in memory.

    IKOS reads the program after LLVM has turned its variables into values, and LLVM takes one that
    was written on one path and not on the other for written on both: undefined is whatever suits. So
    IKOS never heard of it, and followed as good a pointer that nobody had set. In memory it sees to
    it that what is read was written, on every path, so there is where such a variable stays: an
    address that was given to somebody keeps it there, and that is all the call does.

    But for a float, of which it knows nothing in memory either: beside one of those there is a
    byte that is written when it is and read when it is -- unless its address goes somewhere, where
    it may be written with nobody here seeing it."""
    kinds = {m[1]: m[2] for m in map(ALLOCA.match, function) if m}
    if not kinds:
        return function
    blocks: dict[str, list[str]] = {"": []}
    now = ""
    for line in function[1:-1]:
        label = LABEL.match(line)
        if label:
            now = f'%"{label[1]}"' if label[1] else f"%{label[2]}"
            blocks[now] = []
        else:
            blocks[now].append(line)
    if not blocks[""]:
        del blocks[""]
    first = next(iter(blocks))
    # What each block writes, whole, before anybody leaves it.
    stores = re.compile(r"^  store .*, \S+ (%[\w.$-]+|%\"[^\"]+\"), align")
    loads = re.compile(r"^  \S+ = load .*, \S+ (%[\w.$-]+|%\"[^\"]+\"), align")
    writes = {b: {m[1] for m in map(stores.match, x) if m} for b, x in blocks.items()}
    before: dict[str, set[str]] = {b: set(kinds) for b in blocks}
    before[first] = set()
    work = [first]
    seen = {first}
    while work:
        block = work.pop()
        after = before[block] | writes[block]
        for line in blocks[block]:
            for to in SUCCESSOR.findall(line):
                if to not in before:
                    continue
                kept = before[to] & after
                if kept != before[to] or to not in seen:
                    before[to] = kept
                    seen.add(to)
                    work.append(to)
    unwritten = set()
    for block, lines in blocks.items():
        has = set(before[block])
        for line in lines:
            m = loads.match(line)
            if m and m[1] in kinds and m[1] not in has:
                unwritten.add(m[1])
            m = stores.match(line)
            if m:
                has.add(m[1])
    given = {name for line in function if not ALLOCA.match(line) and "metadata" not in line
             for name in unwritten if kinds[name] in ("float", "double")
             if re.search(re.escape(name) + r"(?![\w.$-])", line)
             and name not in {m[1] for m in (loads.match(line), stores.match(line)) if m}}
    unwritten -= given
    where = next((m[0] for m in (re.search(r", !dbg !\d+$", x) for x in function[1:]) if m), "")
    out: list[str] = []
    beside: dict[str, str] = {}
    for line in function:
        m = loads.match(line)
        if m and m[1] in beside:
            at, dbg = len(out), re.search(r", !dbg !\d+", line)
            out += [f"  %rmp.was.{at} = load i8, i8* {beside[m[1]]}, align 1{dbg[0] if dbg else ''}",
                    f"  %rmp.so.{at} = add i8 %rmp.was.{at}, 0{dbg[0] if dbg else ''}"]
        out.append(line)
        m = stores.match(line)
        if m and m[1] in beside:
            out.append(f"  store i8 1, i8* {beside[m[1]]}, align 1{where}")
        m = ALLOCA.match(line)
        if not m or m[1] not in unwritten:
            continue
        to = f"%rmp.held.{len(out)}"
        if m[2] in ("float", "double"):
            beside[m[1]] = to
            out.append(f"  {to} = alloca i8, align 1")
        else:
            out.append(f"  {to} = bitcast {m[2]}* {m[1]} to i8*{where}")
        out.append(f"  call void @__ikos_check_mem_access(i8* {to}, i64 1){where}")
    return out


def for_ikos(ir: str) -> str:
    """What clang wrote, as this IKOS takes it (held(), above, is the first of three things).

    `fneg` it does not know, and -x is -0.0 - x of every float but the sign of a NaN, which
    nothing here looks at.

    And `it != end`, which a range-for asks, tells it nothing: the set of what is not one number is
    not an interval, so after the loop's first round `it` may be anywhere. `it < end` is the same
    question while `it <= end`, and that is ASKED here, of every round: were it not so, IKOS would
    warn of it, and the proof would fail."""
    ir = re.sub(r"= fneg (?:[a-z]+ )*(half|float|double) ",
                lambda m: f"= fsub {m[1]} -0.000000e+00, ", ir)
    out, head, count = [], False, 0
    for line in ir.split("\n"):
        label = LABEL.match(line)
        if label:
            head = bool(HEAD_OF_LOOP.match(label[1] or label[2]))
        m = AT_THE_END.match(line)
        name, asks, kind, it, end, rest = m.groups() if m else [""] * 6
        so, over = ARRAYS.get(re.sub(r"\d+$", "", name), ("", ""))
        if asks == "ne" and head:
            so, over = "ule", "ult"
        elif asks != "eq":
            so = ""
        if so:
            count += 1
            out += [f"  %rmp.not.past.{count} = icmp {so} {kind} {it}, {end}{rest}",
                    f"  %rmp.so.{count} = zext i1 %rmp.not.past.{count} to i32{rest}",
                    f"  call void @__ikos_assert(i32 %rmp.so.{count}){rest}",
                    f"  {name} = icmp {over} {kind} {it}, {end}{rest}"]
        else:
            out.append(line)
    whole, function = [], None
    for line in out:
        if line.startswith("define "):
            function = []
        if function is None:
            whole.append(line)
            continue
        function.append(line)
        if line == "}":
            whole += held(function)
            function = None
    ir = "\n".join(whole)
    for name, takes in (("assert", "i32"), ("check_mem_access", "i8*, i64")):
        if f"@__ikos_{name}(" in ir and not re.search(rf"^declare .*@__ikos_{name}\(", ir, re.M):
            ir += f"\ndeclare void @__ikos_{name}({takes})\n"
    return ir


def compile_it(source: Path, out: Path, bounds: dict[str, int], first: Path | None) -> str | None:
    """The program IKOS reads. What clang said against it, or None."""
    argv = [CLANG, *FLAGS, f"-DRMP_STD_TEXT={bounds['TEXT']}", f"-DRMP_STD_ITEMS={bounds['ITEMS']}"]
    if first is not None:
        argv += [f"-I{first / 'src'}", f"-I{first / 'include'}"]
    argv += [f"-I{LIBRARY / 'ikos'}", f"-I{LIBRARY / 'std'}", f"-I{LIBRARY}"]
    argv += [f"-I{d}" for d in prove.RAYLIB]
    argv += [f"-I{REPO / d}" for d in ("include", "src")]
    argv += [f"-I{REPO / 'thirdparty' / d}" for d in prove.VENDORED]
    # ESBMC proves src/rmp's own promises (RMP_INVARIANT); what IKOS is asked is the memory.
    argv += [f"-D{d}" for d in [*prove.DEFINES, "RMP_INVARIANTS=0"]]
    got = subprocess.run([*argv, str(source), "-o", str(out)], capture_output=True, text=True,
                         errors="replace")
    if got.returncode != 0:
        said = [line for line in got.stderr.splitlines() if "error:" in line]
        return " | ".join(said[:3]) or got.stderr[-300:]
    out.write_text(for_ikos(out.read_text()))
    return None


def analyse(ir: Path, entries: list[str], domain: str, folder: Path) -> tuple[Path | None, str]:
    """IKOS's results, or what it said in place of them."""
    name, narrowing = DOMAINS[domain]
    ready, results = folder / "ready.bc", folder / "results.db"
    points = "-entry-points=" + ",".join(entries)
    try:
        for argv in ([PP, "-opt=custom", *PASSES, points, str(ir), "-o", str(ready)],
                     [ANALYZER, "-a=" + ",".join(ANALYSES), f"-d={name}", points,
                      # Every global may be anything. Run through their constructors, IKOS did not
                      # get out of some of them, and of the proof after it said that it was safe.
                      "-globals-init=none",
                      "-proc=inter", "-j=1", "-widening-strategy=widen", "-widening-delay=1",
                      "-widening-period=1", *narrowing, "-allow-dbg-mismatch", "-display-checks=no",
                      "-display-inv=no", "-progress=no", "-log=error", str(ready), "-o",
                      str(results)]):
            got = subprocess.run(argv, capture_output=True, text=True, errors="replace",
                                 stdin=subprocess.DEVNULL, timeout=limit[0])
            if got.returncode != 0:
                return None, (got.stdout + got.stderr).strip()[-300:] or f"exit {got.returncode}"
    except subprocess.TimeoutExpired:
        return None, f"no answer in {limit[0]} s"
    return results, ""


# ---------------------------------------------------------------------------------------------
# What it says
# ---------------------------------------------------------------------------------------------

def short_name(demangled: str) -> str:
    """Cursor::u8 of `rmp::animation::detail::Cursor::u8()`: what a person looks for."""
    name, depth, out = demangled, 0, []
    name = re.sub(r"\(anonymous namespace\)::", "", name)
    name = re.sub(r"operator\(\)", "operator_call", name)
    lambdas = re.split(r"::(?:\$_\d+|'lambda\d*'[^:]*|\{lambda[^}]*\})", name)
    name = lambdas[0]
    for c in name:
        if c in "<(":
            depth += 1
        elif c in ">)":
            depth -= 1
        elif depth == 0:
            out.append(c)
    name = "".join(out).replace("operator_call", "operator()")
    name = re.sub(r" const$", "", name.strip())
    if not name.startswith("operator") and "::operator" not in name:
        name = name.split(" ")[-1]
    parts = [p for p in name.split("::") if p not in ("rmp", "detail", "")]
    keep = [p for i, p in enumerate(parts) if i >= len(parts) - 1 or p[:1].isupper()]
    if len(lambdas) > 1:  # whose, when it is in a function
        return f"{keep[-1]} lambda" if "(" in lambdas[0] else "a lambda"
    return "::".join(keep)


def ours(path: str | None) -> str | None:
    """A file of the framework, by its name there, the copy that was broken on purpose too."""
    m = re.search(r"/((?:src|include)/rmp/.+)$", path or "")
    return os.path.normpath(m[1]) if m and "/prove_lib/" not in path else None


def read_results(results: Path, proof: Path, end: tuple[str, int] | None) -> Found:
    """`proof` is the file whose RMP_HOLDS() are the claims, and `end` where the false claim that
    follows it is."""
    db = sqlite3.connect(results)
    names = {i: (dem or name, definition) for i, name, dem, definition in
             db.execute("select id, name, demangled, definition from functions")}
    found = Found()
    # The functions with no code that are called, which `fca` says of each call.
    callees = {names.get(to.get("fun_id"), ("?", 0)) for (info,) in db.execute(
        f"select distinct info from checks where kind = {CALL} and info is not null")
        for to in json.loads(info).get("points_to", [])}
    for callee in sorted(name for name, definition in callees if not definition):
        if callee.startswith("rmp::") and short_name(callee).split("::")[-1] not in prove.UNSEEN:
            found.never.append(f"it went through {short_name(callee)}() without its code: #include it, "
                               "or define in the proof what it does")
    rows = db.execute("""
        select c.info, c.kind, c.checker, c.status, sf.path, s.line, f.demangled, ff.path, f.name,
               s.kind
        from checks c join statements s on s.id = c.statement_id
        join functions f on f.id = s.function_id
        left join files sf on sf.id = s.file_id left join files ff on ff.id = f.file_id""")
    claims, failed, reached = set(), set(), set()
    places: dict[tuple[str, str], dict] = {}
    asked: collections.Counter = collections.Counter()
    ends = []
    for number, line in enumerate(proof.read_text().splitlines(), 1):
        if HOLDS.search(line):
            claims.add(number)
    for info, kind, checker, status, path, line, function, in_file, mangled, how in rows:
        at = (path, line)
        if end and path and Path(path).name == end[0] and line == end[1]:
            if kind == CLAIM or (kind == UNREACHABLE and checker != DEAD_CODE):
                ends.append(status)
            continue
        found.checks += status == OK and checker != DEAD_CODE
        mine = ours(in_file)
        if mine:
            what = (mine, short_name(function or mangled))
            lines = places.setdefault(what, {})
            if status != NEVER and checker != DEAD_CODE:
                asked[what] += 1
                if kind in OF and not (kind == NULL and how == A_CALL):
                    found.of.add(OF[kind])
            if checker == DEAD_CODE:  # a place is out of reach when nothing ever gets there
                lines[at] = min(lines.get(at, NEVER), status)
        claim = path and Path(path) == proof and line in claims
        if claim and status != NEVER:
            reached.add(line)
        if status not in (WARNING, ERROR):
            continue
        if kind == NO_CODE:
            callee = names.get(json.loads(info or "{}").get("fun_id"), ("?", 0))[0]
            if JUST_A_NUMBER.match(callee) or short_name(callee).split("::")[-1] in prove.UNSEEN:
                continue
        if claim and kind == CLAIM:
            failed.add(line)
            continue
        found.wrong.append(Wrong(ours(path) or Path(path or "?").name, line or 0,
                                 KINDS[kind] if kind < len(KINDS) else str(kind),
                                 status == ERROR, short_name(function or mangled)))
    db.close()
    found.wrong = sorted(set(found.wrong))
    found.claims = (claims & reached) - failed
    found.functions = {what: sum(s == NEVER for s in at.values()) for what, at in places.items()}
    for what in found.functions:
        if not asked[what]:
            found.never.append(f"it asked nothing of {what[1]} ({what[0]}), and calls that safe")
    if end and not any(s in (WARNING, ERROR) for s in ends):
        found.never.append("it never got to the end of the proof, so what it says is of a program that "
                           "does nothing: a RMP_GIVEN() that nothing meets, a loop that never ends or "
                           "a call that does not come back")
    found.never = sorted(set(found.never))
    return found


def ask(one: Asked, broken: Break | None, folder: Path) -> tuple[Found | None, str]:
    """What IKOS says of a proof, or of it on code that was changed."""
    first = None
    if broken is not None:
        first = folder / "broken"
        shutil.copytree(REPO / "src/rmp", first / "src/rmp")
        shutil.copytree(REPO / "include/rmp", first / "include/rmp")
        file = first / broken.file
        file.write_text(file.read_text().replace(broken.old, broken.new))
    source = folder / "asked.cpp"
    entry = "rmp_ikos_" + one.proof.name
    source.write_text(f'#include "{one.proof.file}"\nextern "C" void {entry}() {{\n'
                      f"    {one.proof.name}();\n    __ikos_assert(0);\n}}\n")
    ir = folder / "asked.ll"
    start = time.monotonic()
    said = compile_it(source, ir, one.bounds, first)
    if said:
        return None, f"it does not compile for IKOS: {said}"
    results, said = analyse(ir, [entry], one.domain, folder)
    if results is None:
        return None, said
    found = read_results(results, one.proof.file, (source.name, 4))
    found.seconds = time.monotonic() - start
    return found, ""


def in_a_folder(what, *args):
    with tempfile.TemporaryDirectory(prefix="rmp-ikos-") as tmp:
        return what(*args, Path(tmp))


def claims_of(proof: Proof) -> set[int]:
    """The lines of the claims a proof makes itself: from its `{` to the `}` of its own column."""
    lines = proof.file.read_text().splitlines()
    first = next(i for i, x in enumerate(lines) if x.startswith(f"void {proof.name}() {{"))
    last = next(i for i in range(first, len(lines)) if lines[i].startswith("}"))
    return {i + 1 for i in range(first, last) if HOLDS.search(lines[i])}


def judge(one: Asked, found: Found | None, said: str) -> list[str]:
    """Why this is no proof, one line each."""
    if found is None:
        return [said]
    why = [f"IKOS says safe and it is not a proof: {w}" for w in found.never]
    why += [f"IKOS warns: {w}" for w in found.wrong]
    went = {name.split(" ")[0].split("::")[-1] for _, name in found.functions}
    for path, names in one.proof.proves.items():
        for name in names:
            classes = {n.split("::")[0] for p, n in found.functions if p == path and "::" in n}
            if name not in went and name not in classes and path.startswith(("src/", "include/")):
                why.append(f"it is about {name} of {path}, and IKOS never went through it")
    return why


# ---------------------------------------------------------------------------------------------
# The canaries
# ---------------------------------------------------------------------------------------------

WRONG = re.compile(r"// WRONG(?: IN (\w+)| OF (POLYHEDRA))?: (.+)$")


def canaries(domain: str, folder: Path) -> list[str]:
    """What IKOS does not see that it has to, or sees that is not there: with every mistake of
    canaries.cpp in it, and with none."""
    problems = []
    name = CANARIES.name
    text = CANARIES.read_text()
    # Where, and what: a line of the program, or a file of the library it is refused in.
    wanted = {(m[1] or name, 0 if m[1] else number, kind)
              for number, line in enumerate(text.splitlines(), 1)
              if (m := WRONG.search(line)) and (not m[2] or domain == "polyhedra")
              for kind in m[3].split(" + ")}
    entries = [e for e in re.findall(r'^extern "C" void (\w+)\(\) \{', text, re.M) if e != ENDLESS]
    for mistakes in (True, False):
        here = folder / f"{mistakes}"
        here.mkdir()
        source = here / name
        source.write_text(f"#define RMP_MISTAKES {int(mistakes)}\n"
                          f"#define RMP_POLYHEDRA {int(domain == 'polyhedra')}\n#line 1\n{text}\n#line 9000\n"
                          f'extern "C" void ended() {{ {ENDLESS}(); __ikos_assert(0); }}\n')
        said = compile_it(source, here / "canaries.ll", BOUNDS, None)
        results = None
        if not said:
            results, said = analyse(here / "canaries.ll", [*entries, "ended"], domain, here)
        if results is None:
            problems.append(f"canaries, {domain}: {said}")
            continue
        found = read_results(results, source, (name, 9000))
        seen = {(w.file, w.line if w.file == name else 0, w.kind) for w in found.wrong}
        for file, line, kind in sorted((wanted if mistakes else set()) - seen):
            problems.append(f"canaries, {domain}: IKOS does not see {kind} of {name}:{line or file}")
        for file, line, kind in sorted(seen - (wanted if mistakes else set())):
            if file == name and "// NOT SEEN" in text.splitlines()[line - 1]:
                problems.append(f"canaries, {domain}: IKOS sees {kind} at {file}:{line} now, which "
                                "tools/prove_ikos.py and the docs say it does not look at")
                continue
            problems.append(f"canaries, {domain}: IKOS sees {kind} at {file}:{line} with"
                            f"{'' if mistakes else 'out'} the mistakes, where there is none")
        # One loop of them ends only by the mistake: IKOS gets past it then, and never without.
        if bool(found.never) == mistakes:
            problems.append(f"canaries, {domain}: IKOS "
                            + (f"does not get to the end ({'; '.join(found.never)})" if mistakes else
                               f"gets past the loop of {ENDLESS}(), which has no end"))
    return problems


# ---------------------------------------------------------------------------------------------

def there() -> str | None:
    """What is missing of IKOS here."""
    return next((tool for tool in (CLANG, PP, ANALYZER) if shutil.which(tool) is None), None)


def workers() -> int:
    level = os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL", "")
    return int(level) if level.isdigit() and int(level) > 0 else (os.cpu_count() or 2)


def run_try(proofs: list[Proof], pool: ThreadPoolExecutor) -> int:
    """Every proof that is not on the list, as if it were: which of them IKOS proves, and with
    what. The quick one is asked first."""
    def go(proof: Proof) -> str:
        said = []
        for domain in DOMAINS:
            one = Asked(proof, domain, BOUNDS)
            found, wrong = in_a_folder(ask, one, None)
            why = judge(one, found, wrong)
            if found and not why:
                mine = claims_of(proof)
                return (f"  yes   {proof.label}: // IKOS {domain} [{found.seconds:.0f} s, claims "
                        f"{len(found.claims & mine)} of {len(mine)}, {found.checks} checks, "
                        f"{len(found.functions)} functions]")
            said.append(f"{domain}, {len(why)}: {why[0]}")
        return f"  --    {proof.label} [{' | '.join(said)}]"

    for answer in as_completed([pool.submit(go, proof) for proof in proofs]):
        print(answer.result(), flush=True)
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("names", nargs="*", help="proofs, by file or by name; `check`; `try`")
    parser.add_argument("--update", action="store_true", help="write the list, when it only grew")
    parser.add_argument("--limit", type=int, default=LIMIT, help="seconds that one question may take")
    args = parser.parse_args(argv)
    limit[:] = [args.limit]

    proofs, asked, problems = read_all()
    if not args.update and args.names[:1] != ["try"]:
        problems += check(proofs, asked)
    for problem in problems:
        print(f"  FAIL  {problem}")
    if problems:
        return 1
    listed, _ = read_list(LIST.read_text() if LIST.is_file() else "")
    functions = {f for e in listed.values() for f in e.functions}
    print(f"  ok    {len(listed)} proof(s) in tests/prove/ikos.txt, through {len(functions)} "
          f"function(s) of {len({p for p, _ in functions})} file(s)")
    if args.names == ["check"]:
        return 0
    trying = args.names[:1] == ["try"]
    words = set(args.names[1:] if trying else args.names)
    pick = [p for p in proofs if p.label not in {a.label for a in asked}] if trying else asked
    if words:
        pick = [p for p in (proofs if trying else asked)
                if words & {(p if trying else p.proof).file.stem, (p if trying else p.proof).name,
                            p.label}]
        if not pick:
            print(f"  FAIL  no proof{'' if trying else ' of IKOS'} called {', '.join(sorted(words))}")
            return 1

    missing = there()
    if missing:
        if os.environ.get("RMP_REQUIRE_IKOS") == "1":
            print(f"  FAIL  no {missing} here, and RMP_REQUIRE_IKOS=1")
            return 1
        print(f"  skip  no {missing} here: the build image has it, and CI runs this "
              "(tools/dev_shell.sh ./rmp test ikos)")
        return 0

    start = time.monotonic()
    failed: list[str] = []
    now: dict[str, Entry] = {}
    with tempfile.TemporaryDirectory(prefix="rmp-raylib-stub-") as tmp, \
            ThreadPoolExecutor(max_workers=workers()) as pool:
        wrong = prove.write_raylib(Path(tmp))
        if wrong:
            print(f"  FAIL  tools/raylib_check.py wrote no raylib for the proofs: {wrong}")
            return 1
        prove.RAYLIB[:] = [tmp]
        if trying:
            return run_try(pick, pool)
        canary = [pool.submit(in_a_folder, canaries, d) for d in DOMAINS]
        jobs = [(one, b) for one in pick for b in (None, *one.breaks)]
        answers = [pool.submit(in_a_folder, ask, one, b) for one, b in jobs]
        for domain, answer in zip(DOMAINS, canary):
            wrong = answer.result()
            failed += wrong
            for line in wrong:
                print(f"  FAIL  {line}", flush=True)
            if not wrong:
                print(f"  ok    canaries, {domain}: every mistake is seen, and nothing where there is "
                      "none", flush=True)
        good: Found | None = None
        seen: list[str] = []
        for (one, b), answer in zip(jobs, answers):
            found, said = answer.result()
            took = f" [{one.domain}, {found.seconds:.0f} s]" if found else f" [{one.domain}]"
            if b is None:
                why = judge(one, found, said)
                good, seen = (None if why else found), []
                for line in why:
                    failed.append(line)
                    print(f"  FAIL  {one.label}{took} {line}", flush=True)
                if good:
                    mine = claims_of(one.proof)
                    print(f"  ok    {one.label}{took}: {found.checks} checks in "
                          f"{len(found.functions)} function(s), claims "
                          f"{len(found.claims & mine)} of {len(mine)}", flush=True)
                    now[one.label] = Entry(one.domain, found.of,
                                           f"{len(found.claims & mine)} of {len(mine)}", seen,
                                           found.functions)
                continue
            if good is None:
                continue
            number = one.breaks.index(b) + 1
            if found is None:
                failed.append(said)
                print(f"  FAIL  {one.label}{took} did not answer ({said}): {b.file} with `{b.new}`",
                      flush=True)
            elif found.wrong or not good.claims <= found.claims:
                seen.append(str(number))
                what = str(found.wrong[0]) if found.wrong else "a claim is not so"
                print(f"  ok    {one.label}{took}: not of `{' '.join(b.new.split()) or 'nothing'}`: {what}", flush=True)
        for label, entry in now.items():
            if not entry.seen:
                failed.append(label)
                print(f"  FAIL  {label}: IKOS says the same of every one of its BREAKS, so nobody has seen "
                      "it fail: `// IKOS BREAKS file: `the code` -> `the code, wrong``", flush=True)

    before = {k: v for k, v in listed.items() if not words or k in {a.label for a in pick}}
    lost = shorter(before, now)
    for line in lost:
        print(f"  FAIL  tests/prove/ikos.txt never gets shorter. {line}")
    if not failed and not lost:
        text = write_list({**listed, **now})
        if args.update:
            LIST.write_text(text)
            marks({**listed, **now}, write=True)
            print("  ok    tests/prove/ikos.txt written")
        elif text != LIST.read_text():
            failed.append("stale")
            print("  FAIL  IKOS proves more than tests/prove/ikos.txt says, or it by another name: "
                  "python3 tools/prove_ikos.py --update")
    bad = len(failed) + len(lost)
    print(f"  {'FAIL' if bad else 'ok  '}  {len(jobs)} question(s) in {time.monotonic() - start:.0f} s, "
          f"{bad} thing(s) wrong")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
