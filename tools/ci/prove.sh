#!/usr/bin/env bash
# CI's prove job, the framework's alone: every claim of tests/prove/ asked of
# ESBMC, for every input there is, on 64 and on 32 bits, and each of them seen
# failing on the code it is about, broken (Omar, 2026-12-22; tools/prove.py says
# the rest). Four runners take a quarter each. A release waits for it.
#
#   rmp ci prove PART    0 to 3, in the build image (tools/dev_shell.sh ./rmp ci prove 2)
#   rmp ci prove         all of it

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

PARTS=4
SHARD=0/1

# rmp/config.h, in every header a proof reads, includes what this writes.
prove_configure() {
  ci_stage "Generate configuration"
  python3 tools/configure.py
}

prove_run() {
  ci_stage "The framework proved, part $SHARD"
  # The image has ESBMC: a proof is run, never skipped.
  RMP_REQUIRE_ESBMC=1 python3 tools/prove.py --shard "$SHARD" \
    || ci_fail "tests/prove/ did not pass: each FAIL above says which proof, and why"
}

case "${1:-}" in
  [0-9]*)
    [ "$1" -lt "$PARTS" ] 2> /dev/null || ci_fail "no part $1: 0 to $((PARTS - 1))"
    SHARD="$1/$PARTS"
    shift
    ci_stages prove "$@"
    ;;
  *) ci_stages prove "$@" ;;
esac
