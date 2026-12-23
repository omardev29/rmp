#!/usr/bin/env bash
# The framework's tests as a 32-bit program (Omar, 2026-12-22): the unit tests,
# the properties, the UI layout, the demo game's tests and every committed fuzz
# input, built with -m32 and run under the sanitizers.
#
# The web and armv7 Android have 32-bit pointers and a 32-bit std::size_t, and
# every other target has 64: a size that overflows, a number that does not fit,
# a hash cut in half are wrong there and nowhere else, and no other test runs
# there. A count in a compiled dialogue times the size of an item was one: right
# on every machine a test ran on, and on a phone a 52-byte file asked for two
# thousand million nodes.
#
# x86's 32 bits, because the machine that builds can run them. The sizes are the
# web's and armv7's; what is not is that x86 reads a number at any address, and
# a double may be aligned to four bytes. The arithmetic is SSE's, as theirs and
# every 64-bit target's is: x87, which -m32 alone would use, keeps more digits
# than a float has and no target of ours does.
#
# clang, as the framework's other Debug builds, with its 32-bit sanitizers; g++
# when clang has none. On Linux x86-64 with the 32-bit C and C++ libraries --
# the build image, or g++-multilib. Anywhere else this says so and exits 0;
# RMP_REQUIRE_BITS32=1, which CI sets, makes that a failure.
#
# Its own build directory, so it never disturbs build/debug.
#
#   bash tools/bits32_check.sh        or   rmp test bits32
#
# ASCII only and no GNU-only constructs: tools/portable_check.sh covers this
# directory, and macOS ships bash 3.2.
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

BUILD="build/bits32"
FLAGS="-m32 -msse2 -mfpmath=sse"
# The kernel's headers are the same for both widths and lie in the 64-bit one's
# folder. Debian's gcc-multilib links them where a 32-bit compiler looks, and it
# cannot be installed beside the build image's cross compilers.
KERNEL="/usr/include/$(uname -m)-linux-gnu"
if [ ! -e /usr/include/asm ] && [ -d "$KERNEL/asm" ]; then FLAGS="$FLAGS -idirafter $KERNEL"; fi

# A program with the sanitizers in it that only passes with a 32-bit size.
probe() {
  local tmp got=1
  tmp=$(mktemp -d)
  printf '%s\n' '#include <cerrno>' '#include <vector>' \
    'int main() { return std::vector<int>(3).size() == 3 && sizeof(void *) == 4 ? 0 : 1; }' > "$tmp/p.cpp"
  # shellcheck disable=SC2086 # the flags are words
  if "$2" $FLAGS -fsanitize=address,undefined "$tmp/p.cpp" -o "$tmp/p" > /dev/null 2>&1 &&
     "$tmp/p" > /dev/null 2>&1 < /dev/null &&
     printf 'int main(void) { return 0; }\n' > "$tmp/p.c" &&
     "$1" $FLAGS "$tmp/p.c" -o "$tmp/q" > /dev/null 2>&1; then
    got=0
  fi
  rm -rf "$tmp"
  return "$got"
}

CC_32="" CXX_32=""
for pair in clang:clang++ gcc:g++; do
  if command -v "${pair#*:}" > /dev/null 2>&1 && probe "${pair%:*}" "${pair#*:}"; then
    CC_32=${pair%:*} CXX_32=${pair#*:}
    break
  fi
done
if [ -z "$CXX_32" ]; then
  if [ "${RMP_REQUIRE_BITS32:-0}" = 1 ]; then
    echo "FAIL: no compiler here builds and runs a sanitized 32-bit program, and RMP_REQUIRE_BITS32=1"
    exit 1
  fi
  echo "  skip  no compiler here builds and runs a sanitized 32-bit program: that is g++-multilib"
  echo "        on Debian and Ubuntu, lib32-gcc-libs on Arch. The build image has it, and CI runs this"
  exit 0
fi
echo "  compiler: $("$CXX_32" --version | sed -n 1p), $FLAGS"

echo "== build =="
mkdir -p "$BUILD"
# PLATFORM=Memory: raylib with no window and no library to open one with, whose
# 32-bit halves nobody installs. -latomic: a 64-bit atomic is a call there.
RMP_REQUIRE_SANITIZERS=1 cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DPRODUCTION_BUILD=OFF -DPLATFORM=Memory -DBUILD_TESTS=ON -DBUILD_UI_TESTS=ON \
      -DRMP_DEV_TOOLCHAIN=OFF -DCMAKE_C_COMPILER="$CC_32" -DCMAKE_CXX_COMPILER="$CXX_32" \
      -DRMP_SANITIZE=ON -DRMP_WERROR=ON \
      -DCMAKE_C_FLAGS="$FLAGS" -DCMAKE_CXX_FLAGS="$FLAGS" \
      -DCMAKE_EXE_LINKER_FLAGS="-m32 -latomic" > "$BUILD.configure.log" 2>&1 < /dev/null \
  || { tail -40 "$BUILD.configure.log"; echo "FAIL: the 32-bit build did not configure"; exit 1; }
grep -q '=== SANITIZERS: address, undefined ===' "$BUILD.configure.log" || {
    grep -n 'SANITIZ' "$BUILD.configure.log" || true
    echo "FAIL: the 32-bit build is not instrumented with address and undefined"; exit 1; }
FUZZERS=$(bash tools/fuzz.sh targets)
# shellcheck disable=SC2046,SC2086 # one target a word
cmake --build "$BUILD" --target unit_test property_test game_test ui_layout_test \
      $(printf 'fuzz_%s ' $FUZZERS) > "$BUILD.build.log" 2>&1 < /dev/null \
  || { tail -60 "$BUILD.build.log"; echo "FAIL: the 32-bit tests did not build"; exit 1; }

# Every report is fatal (cmake/sanitizer_hooks.c), and the line each program
# ends a clean run with is asked for as well: one that died before it printed
# anything passed nothing.
if [ -d build/test-locales ]; then export LOCPATH="$PWD/build/test-locales"; fi
failed=0
run() {
  local name=$1 clean=$2 status=0 out
  shift 2
  out=$("$BUILD/$name" "$@" 2>&1 < /dev/null) || status=$?
  if [ "$status" -ne 0 ] || ! printf '%s\n' "$out" | grep -E "$clean" > /dev/null; then
    printf '%s\n' "$out" | grep -E 'runtime error|ERROR|SUMMARY|#[0-9]+ |FAIL|Falsifiable|threw|terminate' |
      sed -n '1,60p' || true
    echo "FAIL: $name is not clean as a 32-bit program (exit $status)"
    failed=1
    return 0
  fi
  printf '%s\n' "$out" | grep -E "$clean" | sed -n '1p' | sed "s/^/  ok    $name: /"
}
echo "== run =="
run unit_test '^\[doctest\] test cases:.* 0 failed' --test-suite-exclude="audio: device"
# A property reads a folder as if it were a file, as a game that names one does. A
# folder says it ends at the last byte a long can count, which here is 2 GB:
# raylib asks calloc() for them and is told no, and under AddressSanitizer being
# told no has to be asked for. An allocation of C++'s that fails still ends it.
ASAN_OPTIONS="allocator_may_return_null=1${ASAN_OPTIONS:+:$ASAN_OPTIONS}" \
  run property_test '^\[doctest\] test cases:.* 0 failed'
run game_test '^\[doctest\] test cases:.* 0 failed'
run ui_layout_test '^PASS$'

# Every committed fuzz input, each target's in one run, and the count of what
# ran has to be the count of the files: tools/fuzz.sh says why.
for name in $FUZZERS; do
  files=()
  while IFS= read -r file; do files+=("$file"); done < <(
    find "tests/fuzz/corpus/$name" "tests/fuzz/regressions/$name" -type f 2> /dev/null | sort)
  [ "${#files[@]}" -gt 0 ] || { echo "FAIL: fuzz_$name has no committed input"; failed=1; continue; }
  status=0
  out=$("$BUILD/fuzz_$name" "${files[@]}" 2>&1 < /dev/null) || status=$?
  ran=$(printf '%s\n' "$out" | grep -c '^Executed ' || true)
  if [ "$status" -ne 0 ] || [ "$ran" -ne "${#files[@]}" ]; then
    printf '%s\n' "$out" | grep -E 'runtime error|ERROR|SUMMARY|#[0-9]+ |threw|terminate' | sed -n '1,40p' || true
    echo "FAIL: fuzz_$name ran $ran of ${#files[@]} inputs as a 32-bit program (exit $status)"
    failed=1
  else
    echo "  ok    fuzz_$name: $ran input(s)"
  fi
done

if [ "$failed" -ne 0 ]; then
  echo "FAIL: something above is wrong where a size has 32 bits: the web and armv7 Android"
  exit 1
fi
echo "PASS: every test runs clean as a 32-bit program"
