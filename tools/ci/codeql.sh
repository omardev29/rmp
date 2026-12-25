#!/usr/bin/env bash
# What .github/workflows/codeql.yml runs between CodeQL's own steps, the framework's alone. CodeQL
# reads C++ by listening to the compiler, so what it reads is what is built while it listens.
#
#   rmp ci codeql vendored    raylib and the other libraries, before it listens: not ours to read
#   rmp ci codeql ours        the framework, its tests, its tools and every example, while it does
#   rmp ci codeql report      what it found (build/codeql/), said in the log and less what is
#                             not ours (tools/codeql_report.py)

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
# shellcheck source=tools/ci/stages.sh
. tools/ci/stages.sh
ci_trap

STAGES=(
  "framework vendored"
  "framework ours"
  "framework report"
)

# Nothing runs what is built here, so it has no sanitizers in it.
codeql_vendored() {
  ci_stage "What is vendored, built before CodeQL listens"
  cmake --preset debug -DBUILD_TESTS=ON -DRMP_BUILD_EXAMPLES=ON -DRMP_SANITIZE=OFF
  cmake --build --preset debug --target raylib rapidcheck flecs
}

codeql_ours() {
  ci_stage "Ours, built while it does"
  cmake --build --preset debug --target all unit_test property_test game_test fuzz_all
}

codeql_report() {
  ci_stage "What CodeQL found"
  python3 tools/codeql_report.py build/codeql
}

ci_stages codeql "$@"
