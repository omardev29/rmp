#!/usr/bin/env bash
# CI's bits32 job, the framework's alone: every test as a 32-bit program, which
# is what the web and armv7 Android are (Omar, 2026-12-22; tools/bits32_check.sh
# says the rest). A release waits for it.
#
#   rmp ci bits32    in the build image (tools/dev_shell.sh ./rmp ci bits32)

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
# shellcheck source=tools/ci/stages.sh
. tools/ci/stages.sh
ci_trap

STAGES=(
  "framework tests"
)

# The locales the unit tests ask for, as the lint job makes them, and then the
# tests: the image has the 32-bit C and C++ libraries, so no compiler that
# builds for them is a failure and not a skip.
bits32_tests() {
  ci_stage "Every test, where a size has 32 bits"
  bash tools/test_locales.sh build/test-locales
  RMP_REQUIRE_BITS32=1 bash tools/bits32_check.sh
}

ci_stages bits32 "$@"
