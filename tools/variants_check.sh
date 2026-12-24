#!/usr/bin/env bash
# The framework's tests again, built two ways the debug build is not.
#
#   release   as what a player downloads is built: tools/linux_build.sh, the
#             pinned zig's compiler and C++ library, -O3, link-time optimisation,
#             no assert, the hardening and RMP_PRODUCTION_BUILD. A test that only
#             ever runs on a debug build says nothing of the code an optimiser
#             made, nor of what `#if` left out of a release.
#   strict    with every check libstdc++ has (_GLIBCXX_DEBUG: an iterator of a
#             container that changed, a comparison that is no order, a range that
#             ends before it begins), which AddressSanitizer does not see while the
#             memory is still the program's; and with a plain char unsigned, which
#             is what it is on ARM -- every phone, a Raspberry Pi -- and is not here.
#
# Both on the unit tests, the properties, the demo game's tests and the UI
# layout. Linux: elsewhere this says so and exits 0; RMP_REQUIRE_VARIANTS=1, which
# CI sets, makes that a failure. A build directory each, build/variants/<name>.
#
#   bash tools/variants_check.sh [release|strict]      or   rmp test variants
#
# ASCII only and no GNU-only constructs: tools/portable_check.sh covers this
# directory, and macOS ships bash 3.2.
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

case "${1:-}" in
  "") VARIANTS="release strict" ;;
  release | strict) VARIANTS=$1 ;;
  *) echo "usage: tools/variants_check.sh [release|strict]"; exit 2 ;;
esac

if [ "$(uname -s)" != Linux ]; then
  if [ "${RMP_REQUIRE_VARIANTS:-0}" = 1 ]; then
    echo "FAIL: the variants are built on Linux, and RMP_REQUIRE_VARIANTS=1"
    exit 1
  fi
  echo "  skip  the variants are built with Linux's toolchains; CI runs this"
  exit 0
fi

PROGRAMS="unit_test property_test game_test ui_layout_test"
if [ -d build/test-locales ]; then export LOCPATH="$PWD/build/test-locales"; fi
failed=0

built() { # built NAME LOG: the build's end, when it did not get there
  tail -60 "$2"
  echo "FAIL: the $1 tests did not build"
  exit 1
}

run() { # run NAME PROGRAM CLEAN [args]
  local name=$1 program=$2 clean=$3 status=0 out
  shift 3
  out=$("build/variants/$name/$program" "$@" 2>&1 < /dev/null) || status=$?
  if [ "$status" -ne 0 ] || ! printf '%s\n' "$out" | grep -E "$clean" > /dev/null; then
    printf '%s\n' "$out" | grep -E 'Error:|ERROR|FATAL|FAIL|TEST CASE|values:|Falsifiable|threw|terminate|assert' |
      sed -n '1,60p' || true
    echo "FAIL: $program is not clean, built $name (exit $status)"
    failed=1
    return 0
  fi
  printf '%s\n' "$out" | grep -E "$clean" | sed -n '1p' | sed "s/^/  ok    $name, $program: /"
}

for name in $VARIANTS; do
  tree="build/variants/$name"
  log="build/variants/$name.log"
  mkdir -p build/variants
  echo "== build: $name =="
  if [ "$name" = release ]; then
    RMP_BUILD_TARGETS=$PROGRAMS bash tools/linux_build.sh "$tree" -DBUILD_TESTS=ON -DBUILD_UI_TESTS=ON \
      -DRMP_DEV_TOOLCHAIN=OFF > "$log" 2>&1 < /dev/null || built "$name" "$log"
    grep -q '^-- === RELEASE HARDENING: ' "$log" || {
      echo "FAIL: the release tests are not built as a release is: nothing said it was hardened"; exit 1; }
  else
    flags="-D_GLIBCXX_DEBUG -funsigned-char"
    cmake -S . -B "$tree" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DPRODUCTION_BUILD=OFF \
      -DBUILD_TESTS=ON -DBUILD_UI_TESTS=ON -DRMP_SANITIZE=OFF -DRMP_WERROR=ON \
      -DCMAKE_C_FLAGS="-funsigned-char" -DCMAKE_CXX_FLAGS="$flags" > "$log" 2>&1 < /dev/null \
      || built "$name" "$log"
    # shellcheck disable=SC2086 # one target a word
    cmake --build "$tree" --target $PROGRAMS >> "$log" 2>&1 < /dev/null || built "$name" "$log"
  fi
  echo "== run: $name =="
  # In the test itself: that it was built the way this says it was.
  RMP_TEST_VARIANT=$name run "$name" unit_test '^\[doctest\] test cases:.* 0 failed' \
    --test-suite-exclude="audio: device"
  run "$name" property_test '^\[doctest\] test cases:.* 0 failed'
  run "$name" game_test '^\[doctest\] test cases:.* 0 failed'
  run "$name" ui_layout_test '^PASS$'
done

if [ "$failed" -ne 0 ]; then
  echo "FAIL: something above holds in a debug build and not as it was built here"
  exit 1
fi
echo "PASS: every test is clean built as: $VARIANTS"
