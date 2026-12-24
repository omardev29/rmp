#!/usr/bin/env bash
# CI's variants job, the framework's alone: every test built as the release a
# player downloads is, and with every check libstdc++ has and an unsigned char
# (tools/variants_check.sh says the rest). A release waits for it.
#
#   rmp ci variants    in the build image (tools/dev_shell.sh ./rmp ci variants)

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
# tests. The image has both toolchains: a skip is a failure.
variants_tests() {
  ci_stage "Every test, as a release and as strict as they get"
  bash tools/test_locales.sh build/test-locales
  RMP_REQUIRE_VARIANTS=1 bash tools/variants_check.sh
}

ci_stages variants "$@"
