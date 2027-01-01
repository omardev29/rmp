#!/usr/bin/env python3
"""The analyzers the README names: that CI really runs each one, and that it names every one it runs.

    python3 tools/analyzers.py check             what `rmp test badges` runs
    python3 tools/analyzers.py secret NAME       whether NAME may run here: 0 yes, 3 not now, 1 it had to
    python3 tools/analyzers.py database FROM TO  a compile_commands.json with our files alone, once each

A list of tools in a README is the first thing to go stale: one is taken out of CI and its line stays,
or one comes in and nobody writes it down. ANALYZERS says of each how CI gets to it, a link at a time:
the workflow that calls the script, the script that calls the tool. `check` follows every link, in what
is no comment, and then goes the other way: a tool of COULD_BE that some script of CI runs, and the
README does not name, fails too.

PVS-Studio and SonarQube need a secret that only the owner has. Until it is there they are in NOT_YET:
their jobs pass, saying what they wait for, and so do their badges. The day a job finds its secret it
asks to be taken off that list, and from then on a run without the secret fails.

Exit: 0 it is so, 1 it is not, 3 (secret) there is none here and that is right.
"""

from __future__ import annotations

import json
import os
import re
import sys
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools.codeql_report import ON_PURPOSE, VENDORED  # noqa: E402

README = REPO / "README.md"
STATIC = "## SAST Tools"
DYNAMIC = "## Dynamic Analysis"
CI = ".github/workflows/ci.yml"
DEEP = ".github/workflows/deep.yml"
SKIP = 3


@dataclass(frozen=True)
class Analyzer:
    name: str
    section: str
    used: tuple[tuple[str, str], ...]  # each link: a file, and what a line of it that is no comment has
    words: tuple[str, ...]             # what calls it, in COULD_BE


ANALYZERS = (
    Analyzer("PVS-Studio", STATIC, (
        (".github/workflows/pvs-studio.yml", r"\./rmp ci pvs_studio\b"),
        (".github/workflows/pvs-studio.yml", r"github/codeql-action/upload-sarif@"),
        ("tools/ci/pvs_studio.sh", r"pvs-studio-analyzer analyze"),
        ("tools/ci/pvs_studio.sh", r"plog-converter .*-t sarif")),
        ("pvs-studio-analyzer", "plog-converter")),
    Analyzer("SonarQube", STATIC, (
        (".github/workflows/sonarqube.yml", r"\./rmp ci sonarqube\b"),
        ("tools/ci/sonarqube.sh", r"\bsonar-scanner\b"),
        ("sonar-project.properties", r"^sonar\.cfamily\.compile-commands=build/sast/"),
        ("tools/ci/sonarqube.sh", r"sonar_coverage\.py cxx$"),
        ("tools/sonar_coverage.py", r'^CXX = "build/sast/coverage-cxx\.xml"$'),
        ("sonar-project.properties", r"^sonar\.coverageReportPaths=build/sast/coverage-cxx\.xml$"),
        ("tools/ci/sonarqube.sh", r"sonar_coverage\.py python$"),
        ("tools/sonar_coverage.py", r'^PYTHON = "build/sast/coverage-python\.xml"$'),
        ("sonar-project.properties",
         r"^sonar\.python\.coverage\.reportPaths=build/sast/coverage-python\.xml$")),
        ("sonar-scanner",)),
    Analyzer("Coverity Scan", STATIC, (
        (".github/workflows/coverity.yml", r"run: \./rmp ci coverity$"),
        (".github/workflows/coverity.yml", r"run: \./rmp ci coverity submit$"),
        ("tools/ci/coverity.sh", r"^\s*cov-build --config "),
        ("tools/ci/coverity.sh", r"cmake --build .* --target \"\$game\" > "),
        ("tools/ci/coverity.sh", r'ci_fail "Coverity did not capture'),
        ("tools/ci/coverity.sh", r"scan\.coverity\.com/builds\?project=rmp\b")),
        ("cov-build", "coverity")),
    Analyzer("CodeQL", STATIC, (
        (".github/workflows/codeql.yml", r"\./rmp ci codeql ours"),
        (".github/workflows/codeql.yml", r"github/codeql-action/analyze@")),
        ("codeql-action/analyze",)),
    Analyzer("clang-tidy", STATIC, (
        (CI, r"\./rmp ci tidy\b"), ("tools/ci/tidy.sh", r"bash tools/lint\.sh"),
        ("tools/lint.sh", r"clang-tidy -p "), (".clang-tidy", r"\bclang-analyzer-\*")),
        ("clang-tidy", "scan-build")),
    Analyzer("cppcheck", STATIC, (
        (CI, r"\./rmp ci lint\b"), ("tools/ci/lint.sh", r"bash tools/cppcheck_check\.sh"),
        ("tools/cppcheck_check.sh", r"\bcppcheck\b.*--")),
        ("cppcheck",)),
    Analyzer("ESBMC", STATIC, (
        (CI, r"\./rmp ci prove\b"), ("tools/ci/prove.sh", r"tools/prove\.py"),
        ("tools/prove.py", r'"esbmc"')),
        ("esbmc",)),
    Analyzer("IKOS", STATIC, (
        (CI, r"\./rmp ci ikos\b"), ("tools/ci/ikos.sh", r"tools/prove_ikos\.py"),
        ("tools/prove_ikos.py", r'"ikos-analyzer"')),
        ("ikos-analyzer",)),
    Analyzer("AddressSanitizer", DYNAMIC, (
        ("rmp.toml", r'^sanitize = \[.*"address"'), (CI, r"\./rmp ci deep\b"),
        ("tools/ci/deep.sh", r"bash tools/sanitize_check\.sh"),
        ("tools/ci/deep.sh", r"RMP_REQUIRE_SANITIZERS=1")),
        ("-fsanitize=address", "-fsanitize=leak")),
    Analyzer("UndefinedBehaviorSanitizer", DYNAMIC, (
        ("rmp.toml", r'^sanitize = \[.*"undefined"'), (CI, r"\./rmp ci deep\b"),
        ("tools/ci/deep.sh", r"bash tools/sanitize_check\.sh"),
        ("tools/ci/deep.sh", r"RMP_REQUIRE_SANITIZERS=1")),
        ("-fsanitize=undefined",)),
    Analyzer("ThreadSanitizer", DYNAMIC, (
        (DEEP, r"\./rmp ci nightly tsan\b"),
        ("tools/ci/nightly.sh", r"""sanitize_for_the_run '\["thread",""")),
        ("-fsanitize=thread",)),
    Analyzer("Valgrind", DYNAMIC, (
        (DEEP, r"\./rmp ci nightly valgrind\b"),
        ("tools/ci/nightly.sh", r"""sanitize_for_the_run '\["valgrind"\]'"""),
        ("tools/ci/nightly.sh", r"memcheck=\(valgrind ")),
        ("valgrind",)),
    Analyzer("GWP-ASan", DYNAMIC, (
        (".github/workflows/_firebase.yml", r"\./rmp ci firebase run\b"),
        ("raymob/app/build.gradle", r"manifestPlaceholders\['GWP_ASAN'\] = 'always'")),
        ("gwpAsanMode",)),
)

# What each of them waits for, and the secret it comes in. The owner adds the secret in GitHub.
NOT_YET = {
    "PVS-Studio": "its licence",
}
NEEDS = {"PVS-Studio": "PVS_STUDIO_CREDENTIALS", "SonarQube": "SONAR_TOKEN"}

# Tools of this kind that somebody could put in CI one day, by what calls them.
COULD_BE = (
    "scan-build", "gcc -fanalyzer", "-fanalyzer", "clazy", "oclint", "flawfinder", "semgrep", "cov-build",
    "coverity", "infer run", "infer capture", "frama-c", "cbmc", "goto-cc", "klee", "smatch",
    "pc-lint", "klocwork", "polyspace", "snyk", "trivy", "-fsanitize=memory", "-fsanitize=dataflow",
    "-fsanitize=type", "drmemory", "helgrind", "--tool=drd", "include-what-you-use",
)

# How the framework writes the line that PVS-Studio's free licence asks for, word for word.
PVS_LINE = ("[PVS-Studio](https://pvs-studio.com/en/pvs-studio/?utm_source=website&utm_medium=github"
            "&utm_campaign=open_source) - static code analyzer for Enterprise (C, C++, C#, Go, and Java) "
            "and Web (JS and TS) development.")


def said(text: str) -> list[str]:
    """The lines of a script, a workflow or a table that are no comment."""
    return [line for line in text.splitlines() if not line.lstrip().startswith("#")]


def unused(analyzer: Analyzer, root: Path) -> list[str]:
    """The links from CI to the tool that are not there."""
    out = []
    for name, wanted in analyzer.used:
        file = root / name
        if not file.is_file():
            out.append(f"{analyzer.name}: there is no {name}, and it is how CI gets to it")
        elif not any(re.search(wanted, line) for line in said(file.read_text(encoding="utf-8"))):
            out.append(f"{analyzer.name}: nothing in {name} is `{wanted}`, and it is how CI gets to it")
    return list(dict.fromkeys(out))  # a file that is not there is said once


def scripts(root: Path) -> list[Path]:
    """What CI runs: the workflows, and the scripts of tools/."""
    return sorted([*(root / ".github" / "workflows").glob("*.yml"), *(root / "tools" / "ci").glob("*.sh"),
                   *(root / "tools").glob("*.sh")])


def unnamed(root: Path) -> list[str]:
    """The tools CI runs and the README says nothing of."""
    others = [w for w in COULD_BE if not any(w in a.words for a in ANALYZERS)]
    called = re.compile(rf"(?<![\w-])(?:{'|'.join(map(re.escape, others))})(?![\w-])")
    return [f"{file.relative_to(root)} runs `{word}`, and the README does not name it: add it to "
            "ANALYZERS in tools/analyzers.py" for file in scripts(root)
            for word in sorted(set(called.findall("\n".join(said(file.read_text(encoding="utf-8"))))))]


def section(text: str, title: str) -> str | None:
    """What a section of the README says, or None when it is not there."""
    found = re.search(rf"^{re.escape(title)}\n(.*?)(?=^## |\Z)", text, re.M | re.S)
    return found[1] if found else None


def readme_problems(text: str) -> list[str]:
    out = []
    for title in (STATIC, DYNAMIC):
        body = section(text, title)
        if body is None:
            out.append(f"README.md has no `{title}`")
            continue
        named = re.findall(r"^(?:- )?\[([^\]]+)\]\([^)]+\) - ", body, re.M)
        ours = [a.name for a in ANALYZERS if a.section == title]
        out += [f"README.md, `{title}`: {n} is not one CI runs" for n in named if n not in ours]
        out += [f"README.md, `{title}`: {n} is missing" for n in ours if n not in named]
        out += [f"README.md, `{title}`: {n} is there twice" for n in sorted(set(named))
                if named.count(n) > 1]
    if f"{STATIC}\n\n{PVS_LINE}\n" not in text:
        out.append(f"README.md: `{STATIC}` does not begin with the line PVS-Studio's licence asks for, "
                   "word for word (PVS_LINE in tools/analyzers.py)")
    return out


def check(root: Path = REPO) -> list[str]:
    out = [problem for analyzer in ANALYZERS for problem in unused(analyzer, root)]
    return out + unnamed(root) + readme_problems((root / "README.md").read_text(encoding="utf-8"))


def may_run(name: str, there: bool, outside: bool) -> tuple[int, str]:
    """Whether an analyzer that needs a secret runs, and what is said of it."""
    if there:
        return 0, (f"{name}: {NOT_YET[name]} is here, so it runs. Take it out of NOT_YET in "
                   "tools/analyzers.py: until then its badge says that it waits" if name in NOT_YET else "")
    if outside:
        return SKIP, (f"{name}: a pull request from outside the repository is given no secret, so it does "
                      "not run here. It does once the change is in main")
    if name in NOT_YET:
        return SKIP, (f"{name}: waits for {NOT_YET[name]}, the secret {NEEDS[name]} of this repository. "
                      "Nothing was analysed")
    return 1, (f"{name}: the secret {NEEDS[name]} is not there, and it was. Nothing was analysed. "
               "Settings, Secrets and variables, Actions")


def ours_alone(entries: list[dict], root: Path) -> list[dict]:
    """The commands that compile a file of ours, the first one of each file."""
    out: dict[str, dict] = {}
    for entry in entries:
        path = (Path(entry["directory"]) / entry["file"]).resolve()
        if not path.is_relative_to(root):
            continue
        name = path.relative_to(root).as_posix()
        if name.startswith(VENDORED) or name.split("/")[0] == "build" or name in ON_PURPOSE:
            continue
        out.setdefault(name, entry)
    return [out[name] for name in sorted(out)]


def main(argv: list[str]) -> int:
    if argv == ["check"]:
        problems = check()
        for problem in problems:
            print(f"  FAIL  {problem}")
        if not problems:
            print(f"  ok    CI runs the {len(ANALYZERS)} analyzers the README names, and no other")
        return 1 if problems else 0
    if len(argv) == 2 and argv[0] == "secret" and argv[1] in NEEDS:
        code, message = may_run(argv[1], bool(os.environ.get(NEEDS[argv[1]])),
                               os.environ.get("RMP_FROM_OUTSIDE") == "true")
        if message:
            print(message)
        return code
    if len(argv) == 3 and argv[0] == "database":
        entries = ours_alone(json.loads(Path(argv[1]).read_text(encoding="utf-8")), REPO)
        if not entries:
            print(f"  FAIL  {argv[1]} compiles nothing of ours")
            return 1
        Path(argv[2]).parent.mkdir(parents=True, exist_ok=True)
        Path(argv[2]).write_text(json.dumps(entries, indent=1), encoding="utf-8")
        print(f"  {len(entries)} files of ours in {argv[2]}")
        return 0
    print("usage: analyzers.py check | secret PVS-Studio|SonarQube | database FROM TO", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
