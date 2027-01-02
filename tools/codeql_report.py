#!/usr/bin/env python3
"""What CodeQL or PVS-Studio found in our code: said in the log, and nothing else left in its report.

    python3 tools/codeql_report.py FOLDER    every .sarif in it, read and written again

Each reads a header wherever a file of ours includes it, and CodeQL has no way to be told that it is not
ours. What is vendored is not fixed here, and its authors know what they wrote; the canaries are
wrong on purpose, which is how the sanitizers and IKOS are seen to work. Both are counted and left
out, so that what is in the Security tab is ours to answer for.

It fails nothing: the check GitHub adds to a pull request, by the analyzer's name, does, on an error or
a hole that was not there before.

Exit: 0 read and written, 1 there is no report, or it is not one.
"""

from __future__ import annotations

import collections
import json
import sys
from pathlib import Path

VENDORED = ("thirdparty/", "raymob/", "ios/")
ON_PURPOSE = ("tests/console_canary.cpp", "tests/race_canary.cpp", "tests/sanitizer_canary.cpp",
              "tests/stack_canary.cpp",
              "tools/prove_lib/ikos/canaries.cpp")


def place(result: dict) -> tuple[str, int]:
    where = result["locations"][0]["physicalLocation"]
    return where["artifactLocation"]["uri"], where.get("region", {}).get("startLine", 1)


def ours(sarif: dict) -> tuple[list[str], collections.Counter]:
    """Leaves in it what is in our code: a line each, and how many were not, by why."""
    said, left_out = [], collections.Counter()
    for run in sarif["runs"]:
        kept = []
        for result in run["results"]:
            file, line = place(result)
            if file.startswith(VENDORED):
                left_out["in what is vendored"] += 1
            elif file in ON_PURPOSE:
                left_out["wrong on purpose"] += 1
            else:
                kept.append(result)
                said.append(f"{file}:{line}: {result['ruleId']}: {result['message']['text']}")
        run["results"] = kept
    return sorted(said), left_out


def main(argv: list[str]) -> int:
    if len(argv) != 1:
        print("usage: codeql_report.py FOLDER", file=sys.stderr)
        return 1
    files = sorted(Path(argv[0]).glob("*.sarif"))
    if not files:
        print(f"  FAIL  there is no .sarif in {argv[0]}: the analyzer said nothing")
        return 1
    for file in files:
        try:
            sarif = json.loads(file.read_text(encoding="utf-8"))
            said, left_out = ours(sarif)
        except (ValueError, LookupError, TypeError, AttributeError) as error:
            print(f"  FAIL  {file.name} is not a report in SARIF: {error!r}")
            return 1
        file.write_text(json.dumps(sarif), encoding="utf-8")
        for line in said:
            print(f"  {line}")
        rest = "".join(f", {n} {why}" for why, n in sorted(left_out.items()))
        print(f"  {file.name}: {len(said)} in our code{rest}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
