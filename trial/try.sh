#!/bin/bash
# try.sh NAME: the library, every test and the game with $CC/$CXX and $FLAGS, then C++23.
set -u
name=$1
export PATH=$HOME/.local/bin:$PATH
python=$(command -v python3.12 || command -v python3)
$CXX --version | head -1
if [ -n "${PYBIN:-}" ]; then export PATH=$PYBIN:$PATH; fi
cmake -S . -B b -G Ninja -DPLATFORM=Memory -DBUILD_TESTS=ON -DRMP_DEV_TOOLCHAIN=OFF \
  -DRMP_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Debug ${ARGS:-} "-DCMAKE_CXX_FLAGS=${FLAGS:-}" > conf.log 2>&1 || { tail -30 conf.log; echo "RESULT $name configure-failed"; }
if ninja -C b -k 0 rmp ${WHAT:-unit_test} ${GAME:-ray_test} > build.log 2>&1; then
  echo "RESULT $name cpp20 BUILDS"
  timeout 600 ./b/unit_test '-tse=audio: device' > run.log 2>&1; echo "RESULT $name cpp20 tests exit $?"; grep "\[doctest\]" run.log | tail -3; grep -A3 "ERROR: CHECK\|ERROR: REQUIRE" run.log | head -30
else
  echo "RESULT $name cpp20 FAILS"; grep -E "undefined|FAILED" build.log | cut -c1-200 | head -20; grep -E "error" build.log | grep -v ' -D' | cut -c1-260 | sort | uniq -c | sort -rn | head -25
fi
inc="-Iinclude -Ithirdparty -Ithirdparty/raylib/src -Ithirdparty/clay -Ithirdparty/cjson -Ithirdparty/cute_headers -Icmake/generated"
for std in c++20 c++23 c++2b; do
  if $CXX -std=$std ${FLAGS:-} $inc -DRMP_RESOURCES_PATH='"./r/"' -DRMP_PRODUCTION_BUILD=0 -fsyntax-only trial/heads.cpp > h.log 2>&1; then echo "RESULT $name headers $std ok"; else echo "RESULT $name headers $std NO: $(grep -m2 error h.log | tr '\n' ' ')"; fi
done
for std in c++23 c++2b; do for what in EXPECTED MONADIC THIS PRINT MDSPAN; do
  if $CXX -std=$std ${FLAGS:-} -DTRY_$what -fsyntax-only trial/new.cpp > h.log 2>&1; then echo "RESULT $name $std $what ok"; else echo "RESULT $name $std $what no"; fi
done; done
