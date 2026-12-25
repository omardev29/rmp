# shellcheck shell=bash
# What pvs_studio.sh and sonarqube.sh share: whether their secret is here, and how our C++ is compiled.
# Sourced after lib.sh.

# A pin of thirdparty/FROZEN_VERSIONS.md, by its name.
pin() {
  local found
  found=$(sed -n "s/^$1  *\([^ ]*\).*/\1/p" thirdparty/FROZEN_VERSIONS.md)
  [ -n "$found" ] || ci_fail "thirdparty/FROZEN_VERSIONS.md pins no $1"
  echo "$found"
}

# Ends the job, green, where the analyzer cannot run and that is right; tools/analyzers.py says when it is.
sast_secret() {
  local status=0 said
  said=$(python3 tools/analyzers.py secret "$1") || status=$?
  case "$status" in
    0) [ -z "$said" ] || ci_warning "$1" "$said" ;;
    3) echo "$said"; ci_summary "$said"; exit 0 ;;
    *) ci_fail "$said" ;;
  esac
}

# How each file of ours is compiled, once each, in $1. Configured as a Debug build with the tests and the
# examples, so that they are read too; with no sanitizer and no ccache, which are no part of the code.
# Nothing is built: every file a command names is there once the project is configured.
sast_database() {
  ci_stage "How our C++ is compiled"
  cmake --preset debug -DBUILD_TESTS=ON -DRMP_BUILD_EXAMPLES=ON -DRMP_SANITIZE=OFF -DCCACHE_PROGRAM=
  python3 tools/analyzers.py database build/debug/compile_commands.json "$1"
}
