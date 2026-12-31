#!/usr/bin/env bash
# rmp ci coverity          Capture the Linux release with Coverity's bin/ on PATH.
# rmp ci coverity submit   Upload that archive with the two Coverity Scan secrets.
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
ci_trap

here=build/coverity
archive=$here/rmp.tgz

capture() {
  ci_stage "Prepare the Linux release toolchain and dependencies"
  file --version >/dev/null || ci_fail "Install the file utility required by cov-build"
  for tool in cov-configure cov-build cov-manage-emit; do
    command -v "$tool" >/dev/null || ci_fail "Add Coverity's bin directory to PATH ($tool missing)"
  done
  mkdir -p "$here"
  # A second local run needs real compiler calls even when the release is up to date.
  work=$(mktemp -d "$PWD/$here/run.XXXXXXXX")
  trap 'code=$?; rm -rf "$work"; ci_finish "$code"' EXIT
  RMP_LIBC=glibc RMP_BUILD_TARGETS=raylib bash tools/linux_build.sh "$work/release" \
    -DCCACHE_PROGRAM= -DRMP_PCH=OFF

  ci_stage "Capture rmp with the release compiler"
  # linux_build.sh wraps zig c++ with the target baked in. Probe that exact
  # executable so Coverity sees its Clang builtins, libc++ and target headers.
  compiler=$(sed -n 's/^CMAKE_CXX_COMPILER:[^=]*=//p' "$work/release/CMakeCache.txt")
  [ -x "$compiler" ] || ci_fail "No C++ compiler in the release cache"
  config=$work/coverity_config.xml
  if [ -n "$(python3 tools/configure.py --print-glibc)" ]; then
    cov-configure --config "$config" --compiler "$compiler" --comptype clangcxx:llvm
  else
    cov-configure --config "$config" --gcc
  fi
  cov-build --config "$config" --dir "$work/cov-int" \
    cmake --build "$work/release" --target rmp
  cov-manage-emit --dir "$work/cov-int" list > "$work/units"
  grep -Eq 'src/rmp/.*\.cpp' "$work/units" || ci_fail "Coverity captured no framework C++ files"
  tar -C "$work" -cf - cov-int | gzip -1 > "$work/rmp.tgz"
  mv "$work/rmp.tgz" "$archive"
  echo "Captured $archive"
}

submit() {
  ci_stage "Submit the capture to Coverity Scan"
  : "${COVERITY_SCAN_TOKEN:?Set COVERITY_SCAN_TOKEN}"
  : "${COVERITY_SCAN_EMAIL:?Set COVERITY_SCAN_EMAIL}"
  [ -s "$archive" ] || ci_fail "Run rmp ci coverity first"
  local revision status
  revision=${GITHUB_SHA:-${CI_COMMIT_SHA:-$(git rev-parse HEAD)}}
  status=$(curl -fsS --retry 3 --retry-connrefused --connect-timeout 15 --max-time 300 \
    -o /dev/null -w '%{http_code}' --form-string "token=$COVERITY_SCAN_TOKEN" \
    --form-string "email=$COVERITY_SCAN_EMAIL" --form-string "version=$revision" \
    --form-string "description=RMP $revision" --form "file=@$archive" \
    'https://scan.coverity.com/builds?project=rmp')
  [[ "$status" == 2?? ]] || ci_fail "Unexpected response from Coverity: $status"
  ci_summary "Submitted $revision to [Coverity Scan](https://scan.coverity.com/projects/rmp)."
}

case "$*" in
  "") capture ;;
  submit) submit ;;
  *) echo "usage: rmp ci coverity [submit]"; exit 2 ;;
esac
