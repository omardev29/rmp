#!/bin/sh
# try.sh whole | stale | gcc: the real script, as it is and in the two ways it has to be red
set -u
cd rmp || exit 1
git config --global --add safe.directory '*'
case $1 in
  whole) ;;
  # one object is there already, so it is not compiled and not captured
  stale) sed -i 's|^  cov-configure --config.*|  cmake --build "$work/release" --target CMakeFiles/rmp.dir/src/rmp/ads/ads.cpp.o\n&|' tools/ci/coverity.sh ;;
  # gcc, whose capture has recoverable errors in one file
  gcc) sed -i 's|CC=clang CXX=clang++|CC=gcc CXX=g++|; s|--clang$|--gcc|' tools/ci/coverity.sh ;;
esac
git diff --stat
./rmp ci coverity > /tmp/log 2>&1; code=$?
grep -vE '^\\[[0-9]+/[0-9]+\\]' /tmp/log | tail -25
ls -la build/coverity
echo "CASE $1 ended with $code"
if [ "$1" = whole ]; then exit "$code"; fi
[ "$code" -ne 0 ]
