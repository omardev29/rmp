#!/usr/bin/env python3
"""A run that GitHub had no machine for, asked again.

    python3 tools/ask_again.py RUN          asks, when it should
    python3 tools/ask_again.py RUN --look   says what it would do, and asks for nothing

When GitHub has no Mac to give, it cancels the job after a quarter of an hour in the queue, and the
run is red over a change nobody tried. .github/workflows/again.yml calls this when a run of CI or of
the canary ends without passing. The run is asked again when all of this is so:

  - every job that did not pass is one GitHub gave no machine to: cancelled, with not one step
    started, and with GitHub's own words on it. One that failed, ran out of time or was cancelled
    by a newer push is not that, and one of those is enough: the run is red with reason;
  - it has been tried fewer than ATTEMPTS times;
  - its commit is still the newest of its branch, its tag or its open pull request. The run of an
    older one would cancel the newer one's, which has the same name in ci.yml's `concurrency`.

GitHub runs again the lost jobs and what waited for them, and nothing that passed: a merge does not
spend a second run on a phone.

Exit: 0 asked, or left alone for a reason it says; 1 GitHub did not answer; 2 a usage error.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from collections.abc import Callable
from urllib.parse import quote

ATTEMPTS = 4  # the first one counted: about an hour of asking
# What GitHub writes on a job that waited and got nothing.
NO_MACHINE = "The job was not acquired by Runner"
PASSED = ("success", "skipped", "neutral")


class NoAnswer(Exception):
    """GitHub said no, or nothing."""


def gh(path: str, method: str = "GET") -> object:
    """What GitHub's API answers, read."""
    done = subprocess.run(["gh", "api", "-X", method, path], capture_output=True, text=True, check=False)
    if done.returncode != 0:
        raise NoAnswer(f"{method} {path}: {(done.stderr or done.stdout).strip()}")
    return json.loads(done.stdout) if done.stdout.strip() else None


Api = Callable[..., object]


def jobs_of(api: Api, repo: str, run: int) -> list[dict]:
    """The jobs of the run's last try, every page of them."""
    out: list[dict] = []
    for page in range(1, 11):
        some = api(f"repos/{repo}/actions/runs/{run}/jobs?per_page=100&page={page}")["jobs"]
        out += some
        if len(some) < 100:
            break
    return out


def lost(api: Api, repo: str, job: dict) -> bool:
    """Whether GitHub never gave the job a machine."""
    if job["conclusion"] != "cancelled" or job["steps"]:
        return False
    notes = api(f"repos/{repo}/check-runs/{job['id']}/annotations")
    return any(note["message"].startswith(NO_MACHINE) for note in notes)


def newest(api: Api, repo: str, run: dict) -> bool:
    """Whether the run's commit is still the last one of what it was started for."""
    ref = run["head_branch"]
    if run["event"] == "pull_request":
        head = quote(f"{repo.split('/')[0]}:{ref}", safe="")
        return any(pull["head"]["sha"] == run["head_sha"]
                   for pull in api(f"repos/{repo}/pulls?state=open&head={head}"))
    return api(f"repos/{repo}/commits/{quote(ref, safe='')}")["sha"] == run["head_sha"]


def judge(api: Api, repo: str, run: int) -> tuple[bool, str]:
    """(whether to ask again, why)."""
    what = api(f"repos/{repo}/actions/runs/{run}")
    if what["status"] != "completed":
        return False, "it has not ended"
    bad = [job for job in jobs_of(api, repo, run) if job["conclusion"] not in PASSED]
    if not bad:
        return False, "no job of it is missing"
    theirs = [job["name"] for job in bad if not lost(api, repo, job)]
    if theirs:
        return False, "these did not pass, and not for want of a machine: " + ", ".join(theirs)
    names = ", ".join(job["name"] for job in bad)
    if what["run_attempt"] >= ATTEMPTS:
        return False, f"GitHub had no machine for {names}, and it has been tried {what['run_attempt']} times"
    if not newest(api, repo, what):
        return False, f"GitHub had no machine for {names}, and {what['head_branch']} has moved on"
    return True, f"GitHub had no machine for {names} (try {what['run_attempt']} of {ATTEMPTS})"


def main(argv: list[str], api: Api = gh) -> int:
    parser = argparse.ArgumentParser(description="A run that GitHub had no machine for, asked again.")
    parser.add_argument("run", type=int)
    parser.add_argument("--look", action="store_true", help="say it, and ask for nothing")
    parser.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY", "omardev29/rmp"))
    asked = parser.parse_args(argv)
    try:
        again, why = judge(api, asked.repo, asked.run)
        if again and not asked.look:
            api(f"repos/{asked.repo}/actions/runs/{asked.run}/rerun-failed-jobs", method="POST")
    except NoAnswer as no:
        print(f"FAIL: {no}", file=sys.stderr)
        return 1
    done = "Left alone" if not again else "It would be asked again" if asked.look else "Asked again"
    said = f"{done}: {why}."
    print(said)
    if summary := os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(summary, "a", encoding="utf-8") as page:
            page.write(f"[Run {asked.run}](https://github.com/{asked.repo}/actions/runs/{asked.run}). {said}\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
