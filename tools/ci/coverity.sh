#!/bin/sh
# rmp ci coverity          Capture the framework with Coverity's bin/ on PATH.
# rmp ci coverity submit   Upload that archive with the two Coverity Scan secrets.
#
# Coverity reads every file with a C++ front end of its own, which has to follow the
# compiler and its standard library. It does not follow zig's, which builds the release
# players get: with it a green job had captured none of our files. So the same code, with
# the release's own options, is built here by the image's Clang.
#
# POSIX sh.
set -eu
cd "$(dirname "$0")/../.."
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
ci_trap

here=build/coverity
archive=$here/rmp.tgz

# What Coverity's server asks of an upload before it analyses it, asked here of the very archive
# that goes: the last count of cov-int/build-log.txt. It refuses one under 85 % by e-mail, hours
# after a green job; here anything but all of them is red.
ready_to_analyse() {
  said=$(tar -xzOf "$archive" cov-int/build-log.txt 2> /dev/null \
    | grep 'compilation units ([0-9]*%) are ready for analysis' | tail -n 1) || said=
  case $said in
    *" 0 C/C++ compilation units"* | "0 C/C++ compilation units"*) ;;
    *"(100%) are ready for analysis"*)
      echo "cov-int/build-log.txt says: $said"
      return 0
      ;;
  esac
  rm -f "$archive"
  ci_fail "Coverity would refuse this capture: its build-log.txt says \"${said:-nothing of what is ready}\""
}

leave() {
  code=$?
  rm -rf "$work"
  ci_finish "$code"
}

capture() {
  ci_stage "Build what the framework stands on"
  file --version > /dev/null || ci_fail "Install the file utility required by cov-build"
  for tool in cov-configure cov-build cov-manage-emit clang clang++; do
    command -v "$tool" > /dev/null || ci_fail "$tool is not on PATH: Coverity's bin directory and Clang have to be"
  done
  # A folder of its own each time: what is built already is not compiled, and what is
  # not compiled is not captured.
  work=$PWD/$here/run.$$
  trap leave EXIT
  mkdir -p "$work"
  rm -f "$archive"
  CC=clang CXX=clang++ cmake -S . -B "$work/release" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DPRODUCTION_BUILD=ON -DCCACHE_PROGRAM= -DRMP_PCH=OFF
  cmake --build "$work/release" --target raylib

  ci_stage "Capture the framework"
  cov-configure --config "$work/coverity.xml" --clang
  # The game, and with it the library: src/rmp/app/app.cpp is compiled into each game.
  game=$(ci_project_name)
  cov-build --config "$work/coverity.xml" --dir "$work/cov-int" \
    cmake --build "$work/release" --target "$game" > "$work/capture.log" 2>&1 \
    || { cat "$work/capture.log"; ci_fail "cov-build failed, its log above"; }
  cat "$work/capture.log"

  ci_stage "Every file of src/rmp was captured"
  # cov-build ends well with none of them, and lists the ones it could not read too.
  grep -q 'Emitted [1-9][0-9]* C/C++ compilation units (100%) successfully' "$work/capture.log" \
    || ci_fail "Coverity could not read every file: what it says of each is above"
  if grep -q 'Recoverable errors were encountered' "$work/capture.log"; then
    ci_fail "Coverity read a file with errors, and would analyse it without what it did not understand"
  fi
  cov-manage-emit --dir "$work/cov-int" list > "$work/units"
  missing=
  captured=0
  find src/rmp -name '*.c' -o -name '*.cpp' > "$work/sources"
  while IFS= read -r source; do
    if grep -q "/$source\$" "$work/units"; then
      captured=$((captured + 1))
    else
      missing="$missing $source"
    fi
  done < "$work/sources"
  [ -z "$missing" ] || ci_fail "Coverity did not capture$missing"
  [ "$captured" -gt 0 ] || ci_fail "src/rmp has no source to capture"
  tar -C "$work" -czf "$archive" cov-int
  ready_to_analyse
  echo "Captured $captured files of src/rmp in $archive"
}

submit() {
  ci_stage "Submit the capture to Coverity Scan"
  : "${COVERITY_SCAN_TOKEN:?Set COVERITY_SCAN_TOKEN}"
  : "${COVERITY_SCAN_EMAIL:?Set COVERITY_SCAN_EMAIL}"
  [ -s "$archive" ] || ci_fail "Run rmp ci coverity first"
  ready_to_analyse
  revision=${GITHUB_SHA:-${CI_COMMIT_SHA:-$(git rev-parse HEAD)}}
  # Its words and then its status, on a line of its own. No -f, which keeps to
  # itself what a refusal says.
  answer=$(curl -sS --retry 3 --retry-connrefused --connect-timeout 15 --max-time 300 \
    -w '\n%{http_code}' --form-string "token=$COVERITY_SCAN_TOKEN" \
    --form-string "email=$COVERITY_SCAN_EMAIL" --form-string "version=$revision" \
    --form-string "description=RMP $revision" --form "file=@$archive" \
    'https://scan.coverity.com/builds?project=rmp') || ci_fail "the upload to Coverity did not end"
  status=$(printf '%s\n' "$answer" | tail -n 1)
  printf '%s\n' "$answer" | head -n 20
  case $status in
    2??) ;;
    *) ci_fail "Unexpected response from Coverity: $status" ;;
  esac
  # A refusal, a spent quota for one, can come with a good status too.
  case $answer in
    *"Build successfully submitted"*) ;;
    *) ci_fail "Coverity did not say that it took the build; what it said is above" ;;
  esac
  ci_summary "Submitted $revision to [Coverity Scan](https://scan.coverity.com/projects/rmp)."
}

case "$*" in
  "") capture ;;
  submit) submit ;;
  *) echo "usage: rmp ci coverity [submit]"; exit 2 ;;
esac
