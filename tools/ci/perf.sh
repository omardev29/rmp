#!/usr/bin/env bash
# CI's perf job, the framework's alone: one group of the performance suite
# (tools/perf_check.py; Omar, 2026-12-17) -- what the framework costs over plain
# raylib, case by case, against tools/perf_budget.txt. Eight runners play the
# eight groups side by side. `rmp test perf` only reports this machine's
# frame times, on its GPU when it has one (Omar, 2026-12-19): the budget is
# here alone.
#
#   rmp ci perf GROUP    in the build image (tools/dev_shell.sh ./rmp ci perf 3)
#
# What it leaves for the run's page: the group's table in the summary, and a
# PERF_LINE per case in the log, which `perf_check.py --update -` reads back.

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
# shellcheck source=tools/ci/stages.sh
. tools/ci/stages.sh
ci_trap

STAGES=(
  "framework run"
)

# The group CI's matrix hands this runner. Anything but one of the suite's
# groups stops here: a runner that measured nothing would pass.
GROUP=""

perf_run() {
  ci_stage "Performance, group $GROUP, against tools/perf_budget.txt"
  [ -n "$GROUP" ] || ci_fail "no group: rmp ci perf GROUP, a number from tools/perf_check.py --list"
  python3 tools/perf_check.py --check-file
  # The image has valgrind: the instructions are counted, never skipped.
  RMP_REQUIRE_VALGRIND=1 python3 tools/perf_check.py run "$GROUP" \
    || ci_fail "a case of group $GROUP went past its line in tools/perf_budget.txt (above)"
}

case "${1:-}" in
  ''|run) ci_stages perf "$@" ;;
  [0-9]*)
    GROUP=$1
    shift
    ci_stages perf run "$@"
    ;;
  *) ci_stages perf "$@" ;;
esac
