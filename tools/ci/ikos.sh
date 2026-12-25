#!/usr/bin/env bash
# CI's ikos job, the framework's alone: what IKOS proves of the framework, for a file of
# any size and however often a loop goes round, and everything that shows that its "safe"
# is one (tools/prove_ikos.py says what). The list of it, tests/prove/ikos.txt, never gets
# shorter, so code that IKOS no longer follows is red here. A release waits for it.
#
#   rmp ci ikos    in the build image (tools/dev_shell.sh ./rmp ci ikos)

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
# shellcheck source=tools/ci/stages.sh
. tools/ci/stages.sh
ci_trap

STAGES=(
  "framework configure"
  "framework run"
)

# rmp/config.h, in every header a proof reads, includes what this writes.
ikos_configure() {
  ci_stage "Generate configuration"
  python3 tools/configure.py
}

ikos_run() {
  ci_stage "The framework, by abstract interpretation"
  # The image has IKOS: a proof is run, never skipped.
  RMP_REQUIRE_IKOS=1 python3 tools/prove_ikos.py \
    || ci_fail "tests/prove/ikos.txt is not what IKOS proves: each FAIL above says which proof, and why"
}

ci_stages ikos "$@"
