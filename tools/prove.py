#!/usr/bin/env python3
"""Proofs, with ESBMC: a claim about the code that holds for every input there is,
of the framework (`rmp test prove`) and of a game (`rmp analyze esbmc`).

    python3 tools/prove.py                 every proof on 64 and on 32 bits, and each
                                           of them seen failing on the code it is about,
                                           broken
    python3 tools/prove.py NAME...         those alone: a file's (tilemap), or one proof,
                                           by its function or as a line of this names it
    python3 tools/prove.py --shard I/N     one part of N, for a runner of its own
    python3 tools/prove.py check           the list alone, with no ESBMC

A test asks about the inputs somebody thought of, and a fuzzer about those it came
upon. A proof asks about all of them: ESBMC turns the function into a formula and a
solver says that no input breaks it, or gives the one that does. What it is asked
for is in tools/prove_lib/prove.h: the proof's own claims, and in every line it reaches
no index past an end, no overflow, no division by zero, no conversion of a number to
a type that does not hold it.

A proof is a function called prove_something() in tests/prove/*.cpp, over the
source it is about, #included. The comment above it says the rest:

    // PROVES src/rmp/app/stretch.cpp: world_viewport, set_stretch
    // BREAKS src/rmp/app/stretch.cpp: `if (!(s > 0)) return` -> `if (s < 0) return`
    // WITH TEXT 12 ITEMS 4 UNWIND 34
    void prove_the_world_is_on_the_screen() {

  PROVES  the functions it is about. Every file of the framework with code in it is
          in one of these lines or in tests/prove/not_proved.txt, with why.
  BREAKS  one change to that code which has to make the proof FAIL: a claim that
          holds of broken code too says nothing, and neither does one whose RMP_GIVEN()s
          contradict each other. `ON 32` after it when only the 32 bits show it, and
          \n for the end of a line. Every proof has one.
  WITH    the most characters a std::string and elements any other container hold in
          the model (tools/prove_lib/std/base.h), and how often a loop goes round. None
          of them can make a wrong proof: one that is too small fails, by its name.

Every function named in PROVES is one that its file defines, and every text a BREAKS
line changes is there once: a refactor that leaves a proof behind is told. And a proof
that goes through a function whose code it does not #include fails, but for the few of
UNSEEN, below: to ESBMC such a function does nothing.

In a game the proofs are the ones its author wrote, in its own
tests/prove/, and nothing here is about the framework's code. No line above a proof is
needed: a PROVES is held to what it says when it is there, and a proof with no BREAKS
is said to have been seen failing by nobody. It is proved on 32 bits too, which the web
is, where the machine has what that takes; CI's image has.

Exit: 0 clean, or no esbmc here, which it says -- RMP_REQUIRE_ESBMC=1, as CI sets it,
makes that a failure, and so does a game, where this is asked for by its name; 1 a
proof that failed or did not end, a broken function that was proved all the same, a
list that is not true, or a game with no proof to prove.
"""

from __future__ import annotations

import argparse
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PROOFS = REPO / "tests" / "prove"
NOT_PROVED = PROOFS / "not_proved.txt"
# What a proof is written with and runs on: prove.h, raylib_rules.h and std/.
LIBRARY = Path(__file__).resolve().parent / "prove_lib"
# What a game with no proof is shown: a whole one, which tools/ci/rmp_new.sh asks of
# code with the mistake it is about, and of the same code put right.
FIRST_PROOF = LIBRARY / "first_proof.cpp"

# What a proof may take, in seconds, on one processor. The longest there is takes a
# fifth of it. And in memory: a runner has 16 GB, and four of these at once.
LIMIT = 300
MEMORY = "3500m"

WITH = {"TEXT": 8, "ITEMS": 4, "UNWIND": 10}

PROVE = re.compile(r"^void (prove_[a-z0-9_]+)\(\) \{", re.M)
LINE = re.compile(r"^// (PROVES|BREAKS|WITH) (.*)$")
BREAKS = re.compile(r"^(\S+): `(.+)` -> `(.*?)`(?: ON (32|64))?$")
WORD = re.compile(r"^(?:TEXT|ITEMS|UNWIND)$")

# The options that make a proof one: every check ESBMC has for what is undefined,
# but for a float that becomes infinite, which IEEE 754 defines and the framework
# handles. Bitwuzla decides floats and arrays where Z3 does not end.
OPTIONS = ["--std", "c++20", "--overflow-check", "--no-fp-overflow-check", "--ub-shift-check",
           "--bitwuzla", "--show-stacktrace"]
if sys.platform == "linux":
    OPTIONS += ["--memlimit", MEMORY]
VENDORED = ["", "raylib/src", "clay", "cJSON", "cute_aseprite", "cute_tiled", "rres", "flecs",
            "raymob"]
DEFINES = ["RMP_PRODUCTION_BUILD=0", "PLATFORM_DESKTOP", 'RMP_RESOURCES_PATH="resources/"']

# Where raylib_stub.h is while the proofs run (write_raylib()).
RAYLIB: list[str] = []

# A function a proof reaches and has no code of -- it is in a file the proof does not
# #include -- is one that answers anything and CHANGES NOTHING, to ESBMC. These may be:
# what they do is nothing to what is proved. Any other fails its proof, which has to
# #include the file, or say there what the function is.
UNSEEN = {
    "report_once": "says a mistake of the game's, in the log",
    "report_once_keyed": "the same, once for each name",
    "window_open": "a question: any answer",
    "destroy": "of an object, once its life is over",
    "~Object": "an object at the end of the proof",
    "SlotKey": "a handle's, which is never one here",
}


def in_a_game() -> bool:
    """Whether this copy is a game's, by the file that tells the two apart."""
    return not (REPO / "tests" / "configure_test.py").is_file()


@dataclass
class Break:
    file: str
    old: str
    new: str
    bits: int = 64


@dataclass
class Proof:
    file: Path
    name: str
    proves: dict[str, list[str]] = field(default_factory=dict)
    breaks: list[Break] = field(default_factory=list)
    bounds: dict[str, int] = field(default_factory=lambda: dict(WITH))

    @property
    def label(self) -> str:
        return f"{self.file.stem}: {self.name.removeprefix('prove_').replace('_', ' ')}"


def read_proofs(file: Path) -> tuple[list[Proof], list[str]]:
    """The proofs of one file, and what is wrong with the comments above them."""
    lines = file.read_text().splitlines()
    where = file.relative_to(REPO).as_posix() if file.is_relative_to(REPO) else file.name
    proofs, problems = [], []
    for number, line in enumerate(lines):
        m = PROVE.match(line)
        if not m:
            continue
        proof = Proof(file, m[1])
        at = number - 1
        while at >= 0 and lines[at].startswith("//"):
            said = LINE.match(lines[at])
            here = f"{where}:{at + 1}"
            at -= 1
            if not said:
                continue
            kind, text = said[1], said[2]
            if kind == "PROVES":
                path, _, names = text.partition(": ")
                proof.proves.setdefault(path, []).extend(
                    n.strip() for n in names.split(",") if n.strip())
                if not names.strip():
                    problems.append(f"{here}: PROVES names no function")
            elif kind == "BREAKS":
                b = BREAKS.match(text)
                if b:
                    old, new = (x.replace("\\n", "\n") for x in (b[2], b[3]))
                    proof.breaks.insert(0, Break(b[1], old, new, int(b[4] or 64)))
                else:
                    problems.append(f"{here}: BREAKS is `// BREAKS file: `old` -> `new``")
            else:
                words = text.split()
                pairs = list(zip(words[::2], words[1::2]))
                if len(words) % 2 or not all(WORD.match(k) and v.isdigit() for k, v in pairs):
                    problems.append(f"{here}: WITH takes TEXT, ITEMS and UNWIND, each with a number")
                else:
                    proof.bounds.update({k: int(v) for k, v in pairs})
        if not proof.proves and not in_a_game():
            problems.append(f"{where}: {proof.name} has no PROVES line above it")
        if not proof.breaks and not in_a_game():
            problems.append(f"{where}: {proof.name} has no BREAKS line: a proof nobody has seen "
                            "fail may hold of anything")
        proofs.append(proof)
    if not proofs:
        problems.append(f"{where}: no `void prove_...() {{` in it")
    return proofs, problems


def code_files() -> list[str]:
    """Every file of the framework that defines a function."""
    found = []
    for folder in ("src/rmp", "include/rmp"):
        for path in sorted((REPO / folder).rglob("*")):
            rel = path.relative_to(REPO).as_posix()
            if path.suffix not in (".cpp", ".h") or "/generated/" in rel:
                continue
            code = re.sub(r"//[^\n]*|/\*.*?\*/", "", path.read_text(), flags=re.S)
            if re.search(r"\)\s*(?:(?:const|noexcept|override)\s*)*\{", code):
                found.append(rel)
    return found


def read_not_proved() -> tuple[dict[str, str], list[str]]:
    listed, problems = {}, []
    for number, line in enumerate(NOT_PROVED.read_text().splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        path, dash, why = line.partition(" -- ")
        if not dash or not why.strip():
            problems.append(f"tests/prove/not_proved.txt:{number}: `file -- why`")
        elif path.strip() in listed:
            problems.append(f"tests/prove/not_proved.txt:{number}: {path.strip()} is there twice")
        else:
            listed[path.strip()] = why.strip()
    return listed, problems


def names_problems(proofs: list[Proof]) -> list[str]:
    """What the comments above the proofs name that the code has not."""
    problems = []
    texts: dict[str, str] = {}

    def text_of(path: str) -> str | None:
        if path not in texts:
            here = REPO / path
            if not here.is_file():
                return None
            texts[path] = here.read_text()
        return texts[path]

    for proof in proofs:
        where = f"{proof.file.name}: {proof.name}"
        for path, names in proof.proves.items():
            text = text_of(path)
            if text is None:
                problems.append(f"{where}: PROVES {path}, which is not there")
                continue
            for name in names:
                if not re.search(rf"(?<![\w>.]){re.escape(name)}\b(?=\s*(?:\(|\{{|final|:))", text):
                    problems.append(f"{where}: {path} has no {name}")
        for b in proof.breaks:
            text = text_of(b.file)
            count = -1 if text is None else text.count(b.old)
            if count != 1:
                times = "nowhere: there is no such file" if count < 0 else f"{count} times"
                problems.append(f"{where}: BREAKS {b.file}: `{b.old}` is there {times}, and has "
                                "to be once")
    return problems


def check(proofs: list[Proof]) -> list[str]:
    """What is not true in the comments and in the list."""
    problems = names_problems(proofs)
    if in_a_game():
        return problems
    proved = {path for proof in proofs for path in proof.proves if (REPO / path).is_file()}
    listed, more = read_not_proved()
    problems += more
    files = code_files()
    for path in files:
        if path not in proved and path not in listed:
            problems.append(f"{path}: no proof is about it, and tests/prove/not_proved.txt does "
                            "not say why")
        if path in proved and path in listed:
            problems.append(f"tests/prove/not_proved.txt: {path} has a proof now: its line goes")
    for path in listed:
        if path not in files:
            problems.append(f"tests/prove/not_proved.txt: {path} is not a file of the framework "
                            "with code in it")
    return problems


def write_raylib(folder: Path) -> str | None:
    """raylib_stub.h for the proofs that call raylib: raylib with nothing in it but
    what it asks of its caller. What went wrong, or None."""
    got = subprocess.run([sys.executable, str(REPO / "tools" / "raylib_check.py"), "stub",
                          str(REPO / "thirdparty" / "raylib" / "src" / "raylib.h"),
                          str(folder / "raylib_stub.h")], capture_output=True, text=True)
    # The one of the C library's headers that is not there on a machine of 64 bits alone:
    # it says which functions the library of 32 has no code of, and no code is asked here.
    (folder / "gnu").mkdir(exist_ok=True)
    (folder / "gnu" / "stubs-32.h").write_text("")
    return None if got.returncode == 0 else got.stdout + got.stderr


def command(esbmc: str, proof: Proof, bits: int, first: Path | None) -> list[str]:
    """`first` is a tree that is looked in before this one: run_break()'s."""
    argv = [esbmc, str(proof.file), "--function", proof.name, *OPTIONS,
            "--unwind", str(proof.bounds["UNWIND"]),
            "-D", f"RMP_STD_TEXT={proof.bounds['TEXT']}",
            "-D", f"RMP_STD_ITEMS={proof.bounds['ITEMS']}"]
    if bits == 32:
        # The C library's headers of the machine, for the types of 32 bits: beside the
        # others on Debian, among them elsewhere.
        argv += ["--32"]
        beside = f"/usr/include/{platform.machine()}-linux-gnu"
        if os.path.isdir(beside):
            argv += ["--idirafter", beside]
    if first is not None:
        argv += ["-I", str(first / "src"), "-I", str(first / "include")]
    argv += ["-I", str(LIBRARY / "std"), "-I", str(LIBRARY)]
    if RAYLIB:
        argv += ["-I", RAYLIB[0]]
    argv += [x for d in ("include", "src") for x in ("-I", str(REPO / d))]
    argv += [x for d in VENDORED for x in ("-I", str(REPO / "thirdparty" / d))]
    # RMP_INVARIANT (src/rmp/invariant.h) is one claim more, proved where a proof reaches it.
    argv += [x for d in [*DEFINES, "RMP_PROVED_BY_ESBMC"] for x in ("-D", d)]
    return argv


def counterexample(output: str) -> str:
    """What is not so, the line of ours that it comes from -- the one that called, when it is
    inside the proofs' library or their raylib -- and the numbers that show it, the last of
    each name."""
    def ours(path: str) -> bool:
        return not path.startswith((str(LIBRARY), "/esbmc-vfs", *RAYLIB))

    said = "it does not say what"
    broken = re.search(r"^Violated property:\n((?:  .*\n|Stack trace:\n)+)", output, re.M)
    if broken:
        lines = [line.strip() for line in broken[1].splitlines()]
        places = re.findall(r"file (\S+) line (\d+)", broken[1])
        words = [x for x in lines if not re.match(r"(?:\S+ at )?file |Stack trace:|CWE: ", x)]
        where = next((p for p in places if ours(p[0])), places[0] if places else None)
        said = words[0] if words else said
        if where:
            said += f" ({where[0].replace(f'{REPO}{os.sep}', '')}:{where[1]})"
    values: dict[str, str] = {}
    state = (r"^State \d+ file (\S+) line \d+ [^\n]*\n-+\n"
             r"  ([\w.\[\]>-]+) = ([-+\w.]+)(?: \([01 ]+\))?$")
    for path, name, value in re.findall(state, output, re.M):
        if ours(path):
            values.pop(name, None)
            values[name] = value
    shown = ", ".join(f"{name} = {value}" for name, value in list(values.items())[-8:])
    return said + (f", with {shown}" if shown else "")


def verdict(argv: list[str]) -> tuple[str, str, float]:
    """("proved" | "refuted" | "nothing", what it said, seconds)."""
    start = time.monotonic()
    try:
        got = subprocess.run(argv, capture_output=True, text=True, errors="replace",
                             stdin=subprocess.DEVNULL, timeout=LIMIT)
    except subprocess.TimeoutExpired:
        return "nothing", f"no answer in {LIMIT} s", time.monotonic() - start
    took = time.monotonic() - start
    output = got.stdout + got.stderr
    if got.returncode == 0 and re.search(r"^VERIFICATION SUCCESSFUL$", output, re.M):
        unseen = {name.split("#")[0]
                  for name in re.findall(r"^WARNING: no body for function (\S+)", output, re.M)}
        if unseen - set(UNSEEN):
            return "nothing", (f"it went through {', '.join(sorted(unseen - set(UNSEEN)))}() without "
                               "its code: #include it, or define in the proof what it does"), took
        return "proved", "", took
    if got.returncode == 1 and re.search(r"^VERIFICATION FAILED$", output, re.M):
        return "refuted", counterexample(output), took
    said = [line for line in output.splitlines() if re.search(r"error:|ERROR", line)]
    return "nothing", " | ".join(said[:3]) or output.strip()[-300:], took


# What fails when a proof is too small for the code it is about, the word of WITH that
# makes it larger, and what that is to a person.
SMALL = (("unwinding assertion", "UNWIND", "a loop goes round more often than it allows for"),
         ("RMP_STD_TEXT", "TEXT", "a text is longer than it allows for"),
         ("RMP_STD_ITEMS", "ITEMS", "a list holds more than it allows for"))


def too_small(proof: Proof, said: str) -> str | None:
    """What to write above a proof that its own bounds stopped, or None when it was not that."""
    for words, name, what in SMALL:
        if words in said:
            where = re.search(r" \(\S+:\d+\)", said)
            return (f"{what}{where[0] if where else ''}. `// WITH {name} "
                    f"{proof.bounds[name] * 2}` above it allows more, and takes longer")
    return None


def run_proof(esbmc: str, proof: Proof, bits: int) -> tuple[bool, str]:
    answer, said, took = verdict(command(esbmc, proof, bits, None))
    line = f"{proof.label} [{bits} bits, {took:.0f} s]"
    if answer == "proved":
        return True, f"  ok    {line}"
    small = too_small(proof, said)
    word = "is not so" if answer == "refuted" and not small else "was not proved"
    return False, f"  FAIL  {line} {word}: {small or said}"


def run_break(esbmc: str, proof: Proof, b: Break) -> tuple[bool, str]:
    with tempfile.TemporaryDirectory(prefix="rmp-prove-") as tmp:
        # All of src/rmp and not the broken file alone: a .cpp's #include "x_internal.h"
        # is the one beside it, whatever the -I say, and has to be the broken one. A
        # game's are all of src/ and include/, for the same.
        for folder in ("src", "include") if in_a_game() else ("src/rmp",):
            if (REPO / folder).is_dir():
                shutil.copytree(REPO / folder, Path(tmp) / folder)
        broken = Path(tmp) / b.file
        broken.parent.mkdir(parents=True, exist_ok=True)
        broken.write_text((REPO / b.file).read_text().replace(b.old, b.new))
        answer, said, took = verdict(command(esbmc, proof, b.bits, Path(tmp)))
    line = f"{proof.label} [{b.bits} bits, {took:.0f} s]"
    if answer == "refuted":
        return True, f"  ok    {line}: not of `{b.new or 'nothing'}`"
    word = "holds of broken code too" if answer == "proved" else f"did not answer ({said})"
    return False, f"  FAIL  {line} {word}: {b.file} with `{b.new}` for `{b.old}`"


def pinned() -> str:
    """The ESBMC the build image has, as thirdparty/FROZEN_VERSIONS.md says it."""
    said = re.search(r"^\| ESBMC \| ([\d.]+) \|",
                     (REPO / "thirdparty" / "FROZEN_VERSIONS.md").read_text(), re.M)
    return said[1] if said else "the build image's"


def reads(esbmc: str, bits: int, folder: Path) -> str | None:
    """Whether ESBMC can read this machine's C headers for so many bits: None, or why not."""
    probe = folder / "probe.cpp"
    probe.write_text('#include "prove.h"\n#include <cmath>\n#include <string>\n'
                     'void prove_nothing() {\n    RMP_HOLDS(true, "so");\n}\n')
    answer, said, _ = verdict(command(esbmc, Proof(probe, "prove_nothing"), bits, None))
    return None if answer == "proved" else said


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("names", nargs="*", help="proofs, by file or by name; or `check`")
    parser.add_argument("--shard", default="0/1", help="I/N: one part of N")
    args = parser.parse_args(argv)
    shard = re.fullmatch(r"(\d+)/(\d+)", args.shard)
    if not shard or int(shard[1]) >= int(shard[2]):
        print(f"  FAIL  --shard {args.shard}: I/N, with I from 0 to N - 1")
        return 1

    proofs: list[Proof] = []
    problems: list[str] = []
    for file in sorted(PROOFS.glob("*.cpp")):
        some, wrong = read_proofs(file)
        proofs += some
        problems += wrong
    problems += check(proofs)
    for problem in problems:
        print(f"  FAIL  {problem}")
    if problems:
        return 1
    if in_a_game() and not proofs:
        print("  FAIL  there is nothing to prove: no tests/prove/*.cpp. A first one:\n")
        print("\n".join(f"          {line}".rstrip()
                        for line in FIRST_PROOF.read_text().splitlines()))
        return 1
    functions = len({(path, n) for p in proofs for path, names in p.proves.items() for n in names})
    files = len({path for p in proofs for path in p.proves})
    if in_a_game():
        print(f"  read  {len(proofs)} proof(s) of your game, in tests/prove/")
    else:
        print(f"  ok    {len(proofs)} proof(s) about {functions} function(s) of {files} file(s); "
              f"{len(read_not_proved()[0])} file(s) in tests/prove/not_proved.txt, each with why")
    if args.names == ["check"]:
        return 0
    if args.names:
        asked = set(args.names)
        proofs = [p for p in proofs if asked & {p.file.stem, p.name, p.label}]
        missing = asked - {name for p in proofs for name in (p.file.stem, p.name, p.label)}
        if missing:
            there = sorted({p.stem for p in PROOFS.glob("*.cpp")})
            print(f"  FAIL  no proof called {', '.join(sorted(missing))}: there is "
                  f"{', '.join(there)}")
            return 1

    esbmc = os.environ.get("ESBMC", "esbmc")
    if shutil.which(esbmc) is None:
        if os.environ.get("RMP_REQUIRE_ESBMC") == "1":
            print(f"  FAIL  no {esbmc} here, and RMP_REQUIRE_ESBMC=1")
            return 1
        if in_a_game():  # asked for by its name, so nothing proved is not a pass
            print(f"  FAIL  no {esbmc} here, so nothing was proved. `rmp doctor` says where to get "
                  "it, and the build image has it: tools/dev_shell.sh ./rmp analyze esbmc")
            return 1
        print(f"  skip  no {esbmc} here: the build image has it, and CI runs this "
              "(tools/dev_shell.sh ./rmp test prove)")
        return 0

    level = os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL", "")
    workers = int(level) if level.isdigit() and int(level) > 0 else (os.cpu_count() or 2)
    start = time.monotonic()
    failed = 0
    with tempfile.TemporaryDirectory(prefix="rmp-raylib-stub-") as tmp, \
            ThreadPoolExecutor(max_workers=workers) as pool:
        wrong = write_raylib(Path(tmp))
        if wrong:
            print(f"  FAIL  tools/raylib_check.py wrote no raylib for the proofs: {wrong}")
            return 1
        RAYLIB[:] = [tmp]
        widths = [64, 32]
        if in_a_game() and os.environ.get("RMP_REQUIRE_ESBMC") != "1":
            why = reads(esbmc, 64, Path(tmp))
            if why:
                wrong = f"is too old, and {pinned()} is the one this is made with" \
                    if "unrecognised option" in why else "does not read this machine's C headers"
                print(f"  FAIL  {esbmc} {wrong}: {why}\n"
                      "        The build image has all it takes: tools/dev_shell.sh ./rmp analyze esbmc")
                return 1
            if reads(esbmc, 32, Path(tmp)):
                print("  skip  32 bits, which the web is: this machine has no C headers for them, and "
                      "the build image has")
                widths = [64]
        jobs = [(run_proof, p, bits) for p in proofs for bits in widths]
        jobs += [(run_break, p, b) for p in proofs for b in p.breaks if b.bits in widths]
        jobs = jobs[int(shard[1])::int(shard[2])]
        for good, line in pool.map(lambda job: job[0](esbmc, job[1], job[2]), jobs):
            print(line, flush=True)
            failed += not good
    unseen = [p.label for p in proofs if not p.breaks]
    if unseen and not failed:  # a game's alone: the framework's have to have one
        print(f"  note  nobody has seen {'it' if len(unseen) == 1 else 'these'} fail: "
              f"{'; '.join(unseen)}. A line above a proof that breaks the code on purpose shows "
              "that it can:\n"
              "          // BREAKS src/objects/health.cpp: `the code` -> `the code, wrong`")
    print(f"  {'FAIL' if failed else 'ok  '}  {len(jobs)} question(s) in "
          f"{time.monotonic() - start:.0f} s, {failed} with the wrong answer")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
