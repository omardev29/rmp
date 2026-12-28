#!/usr/bin/env python3
"""What a pull request does to the framework's API, and which of four things that is.

    untouched   neither the API nor what is behind it.
    inside      src/rmp/ or the insides of a header changed; what a game names did not.
    extended    something new, and everything that was there is as it was. Always welcome.
    CHANGED     something a game may use is gone or is written another way, by a letter of a
                parameter's name even. It breaks games, so it takes a very good reason.

    python3 tools/api_change.py                     this branch, against origin/main
    python3 tools/api_change.py --base A --head B   any two commits
    python3 tools/api_change.py --base HEAD^1 --head HEAD --pr N
                                                    the `api` job, on a merge commit

It compares tools/public_api.txt, every line a game can name, at the merge base and at the
head: what main did after the branch began is not this change. When a header changed, the
examples as they were are compiled against the headers as they are, because a pull request
that mends an example to fit would hide what it broke in everybody's games.

It never fails for what it finds: it says it, every line of it, in the log, on the run's page
and, with --pr, in one comment on the pull request, which it keeps up to date. Exit status: 0,
or 2 for a question it could not answer (a git call failed, a list does not parse).
"""

from __future__ import annotations

import argparse
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import public_api  # noqa: E402
from public_api import LIST, Entry, Unsure  # noqa: E402

INSIDES = ("src/rmp/", "include/")
MARK = "<!-- rmp: what this does to the API -->"
WHAT = {
    "untouched": "This does not touch the framework's API, nor what is behind it.",
    "inside": "This changes the inside of the framework. What a game can name is as it was.",
    "extended": "This EXTENDS the API: all of what was there is as it was.",
    "changed": "This CHANGES the API: a game that uses what is below stops building, or does "
               "something else.",
}


class Found(NamedTuple):
    level: str
    changed: list[str]
    added: list[str]


def git(*argv: str, cwd: str | None = None) -> str:
    got = subprocess.run(["git", *argv], cwd=cwd, capture_output=True, text=True)
    if got.returncode != 0:
        raise Unsure(f"git {' '.join(argv)}: {got.stderr.strip() or 'failed'}")
    return got.stdout


def unpack(rev: str, paths: list[str], into: Path, cwd: str | None = None) -> None:
    """Those paths as the commit has them."""
    got = subprocess.run(["git", "archive", "--format=zip", rev, "--", *paths], cwd=cwd, capture_output=True)
    if got.returncode != 0:
        raise Unsure(f"git archive {rev}: {got.stderr.decode(errors='replace').strip()}")
    with zipfile.ZipFile(io.BytesIO(got.stdout)) as archive:
        archive.extractall(into)


def listed(rev: str, cwd: str | None = None) -> list[Entry]:
    """The API at a commit: its list, or its headers read now where it had none yet, or one
    that did not say the numbers of its enums."""
    got = subprocess.run(["git", "show", f"{rev}:{LIST}"], cwd=cwd, capture_output=True, text=True)
    if got.returncode == 0 and public_api.numbered(entries := public_api.parse(got.stdout)):
        return entries
    cxx = public_api.clang()
    if cxx is None:
        raise Unsure(f"{rev[:12]} has no {LIST} with the numbers of its enums, and there is no clang++ to read its headers with")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        unpack(rev, ["include", "tools/configure.py"], root, cwd)
        generated = root / "include" / "rmp" / "generated"
        generated.mkdir(parents=True, exist_ok=True)
        for header in (public_api.REPO / "include" / "rmp" / "generated").glob("*.h"):
            (generated / header.name).write_bytes(header.read_bytes())
        return public_api.read(root, cxx)


def by_name(entries: list[Entry]) -> dict[tuple[str, str], list[Entry]]:
    out: dict[tuple[str, str], list[Entry]] = {}
    for entry in entries:
        out.setdefault((entry.kind, entry.name), []).append(entry)
    return out


def ordered(entries: list[Entry]) -> dict[str, list[str]]:
    """The fields of each type, in their order. An enum's values are not here: each says its
    number, so one that moves is told by itself."""
    out: dict[str, list[str]] = {}
    for entry in entries:
        if entry.kind == "field":
            owner, _, name = entry.name.rpartition("::")
            out.setdefault(owner, []).append(name)
    return out


def compare(old: list[Entry], new: list[Entry]) -> tuple[list[str], list[str]]:
    """(what changed or is gone, what is new), a line or a few each."""
    before, after = by_name(old), by_name(new)
    changed, added = [], []
    for key, was in before.items():
        now = after.get(key, [])
        gone = [e for e in was if e not in now]
        fresh = [e for e in now if e not in was]
        for i, entry in enumerate(gone):
            if i < len(fresh):
                changed.append(f"{entry.kind} {entry.name}\n  was  {entry.header}: {entry.text}\n"
                               f"  is   {fresh[i].header}: {fresh[i].text}")
            else:
                changed.append(f"{entry.kind} {entry.name}\n  gone {entry.header}: {entry.text}")
        added += [f"{e.kind} {e.name}\n  {e.header}: {e.text}" for e in fresh[len(gone):]]
    types = {e.name for e in old if e.kind == "type"}
    for key, now in after.items():
        for entry in now if key not in before else ():
            line = f"{entry.kind} {entry.name}\n  {entry.header}: {entry.text}"
            owner = entry.name.rpartition("::")[0]
            if entry.kind == "function" and entry.text.endswith("= 0") and owner in types:
                changed.append(f"{line}\n  every type of a game's that derives from {owner} "
                               "has to write it")
            else:
                added.append(line)
    is_now = ordered(new)
    for owner, names in ordered(old).items():
        kept = [name for name in names if name in is_now.get(owner, [])]
        order = [name for name in is_now.get(owner, []) if name in kept]
        if kept != order:
            changed.append(f"the order of what {owner} holds: {{ .a = 1, .b = 2 }} follows it"
                           f"\n  was  {', '.join(kept)}\n  is   "
                           f"{', '.join(order)}")
    return changed, added


def old_examples(since: str, cwd: str | None = None) -> list[str]:
    """Each example as it was that the headers as they are no longer build."""
    cxx = public_api.clang()
    if cxx is None:
        print("  skip  no clang++ on PATH: the examples as they were were not compiled")
        return []
    root = Path(cwd or public_api.REPO)
    with tempfile.TemporaryDirectory() as tmp:
        unpack(since, ["examples"], Path(tmp), cwd)
        sources = sorted(Path(tmp).rglob("*.cpp"))
        own = [f"-I{d}" for d in sorted(Path(tmp).rglob("include")) if d.is_dir()]
        shared = [f"-I{public_api.REPO / 'thirdparty' / name}" for name in ("flecs", "cJSON")]

        def build(source: Path) -> str | None:
            got = subprocess.run([cxx, "-fsyntax-only", "-w", *public_api.flags(root), *own,
                                  *shared, str(source)], capture_output=True, text=True)
            if got.returncode == 0:
                return None
            errors = [line.replace(f"{tmp}/", "") for line in got.stderr.splitlines()
                      if "error:" in line]
            return (f"{source.relative_to(tmp).as_posix()}, as it was, does not build any more\n  "
                    f"{errors[0] if errors else got.stderr.strip()[:300]}")

        with ThreadPoolExecutor() as pool:
            broken = [line for line in pool.map(build, sources) if line]
    print(f"  ok    {len(sources) - len(broken)} of {len(sources)} example sources, as they were, "
          "build with these headers")
    return broken


def commit(rev: str, cwd: str | None = None) -> str:
    """The hash of a commit, whatever it was called. The name goes to git's stdin, and every
    other git here is handed the hash: a branch's name is never read as an option."""
    got = subprocess.run(["git", "cat-file", "--batch-check"], cwd=cwd, capture_output=True,
                         text=True, input=f"{rev}^{{commit}}\n")
    found = re.fullmatch(r"([0-9a-f]{40,64}) commit \d+", got.stdout.strip())
    if got.returncode != 0 or found is None:
        raise Unsure(f"{rev} is not a commit of this repository (fetched deep enough?)")
    return found[1]


def look(base: str, head: str, cwd: str | None = None) -> Found:
    base, head = commit(base, cwd), commit(head, cwd)
    since = commit(git("merge-base", base, head, cwd=cwd).strip(), cwd)
    changed, added = compare(listed(since, cwd), listed(head, cwd))
    files = git("diff", "--name-only", since, head, "--", *INSIDES, cwd=cwd).splitlines()
    if any(name.startswith("include/") and name.endswith(".h") for name in files):
        changed += old_examples(since, cwd)
    level = ("changed" if changed else "extended" if added else "inside" if files
             else "untouched")
    return Found(level, changed, added)


def told(found: Found) -> str:
    """The whole of it, as the run's page and the comment show it."""
    lines = [f"### The API: {found.level.upper() if found.changed else found.level}", "",
             WHAT[found.level]]
    if found.changed:
        lines += ["", f"**Changed or gone ({len(found.changed)}).** The pull request has to say why "
                      "each one, and it has to be a very good reason: an API is extended, not "
                      "changed.", "", "```text", *found.changed, "```"]
    if found.added:
        lines += ["", f"**New ({len(found.added)})**", "", "```text", *found.added, "```"]
    return "\n".join(lines) + "\n"


def github(method: str, path: str, body: dict | None = None):
    request = urllib.request.Request(
        f"{os.environ.get('GITHUB_API_URL', 'https://api.github.com')}/{path}", method=method,
        data=None if body is None else json.dumps(body).encode(),
        headers={"Authorization": f"Bearer {os.environ.get('GH_TOKEN', '')}",
                 "Accept": "application/vnd.github+json", "User-Agent": "rmp"})
    with urllib.request.urlopen(request, timeout=30) as answer:
        return json.load(answer)


def comment(pr: int, found: Found) -> None:
    """One comment on the pull request, written again on each push. A fork's token cannot write
    one: the run's page has it all the same."""
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    if not re.fullmatch(r"[\w.-]+/[\w.-]+", repo):
        raise Unsure("--pr needs GITHUB_REPOSITORY, as the `api` job has it")
    text = f"{MARK}\n{told(found)}"
    if len(text) > 60000:  # GitHub takes 65536
        text = text[:60000] + "\n```\n\nThe rest is on the run's page.\n"
    try:
        mine = None
        for page in range(1, 11):
            some = github("GET", f"repos/{repo}/issues/{pr}/comments?per_page=100&page={page}")
            mine = mine or next((int(c["id"]) for c in some if MARK in (c.get("body") or "")), None)
            if mine or len(some) < 100:
                break
        if mine:
            github("PATCH", f"repos/{repo}/issues/comments/{mine}", {"body": text})
        elif found.level != "untouched":
            github("POST", f"repos/{repo}/issues/{pr}/comments", {"body": text})
    except (urllib.error.URLError, TimeoutError, ValueError) as e:
        print(f"  the comment on the pull request was not written: {e}")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--base", default="origin/main",
                        help="the branch the change goes into (default: origin/main)")
    parser.add_argument("--head", default="HEAD", help="the change (default: HEAD)")
    parser.add_argument("--pr", type=int, help="the pull request's number: say it there too")
    args = parser.parse_args(argv)
    try:
        public_api.write_the_config()
        found = look(args.base, args.head)
    except Unsure as e:
        print(f"FAIL: what this does to the API could not be told: {e}")
        return 2
    print(told(found))
    if found.changed:
        print(f"::warning title=The API CHANGED::{len(found.changed)} thing(s) a game may use are "
              "gone or written another way. Each one, and why, belongs in the pull request.")
    elif found.added:
        print(f"::notice title=The API is extended::{len(found.added)} new, nothing changed")
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as f:
            f.write(told(found))
    if args.pr:
        try:
            comment(args.pr, found)
        except Unsure as e:
            print(f"FAIL: {e}")
            return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
