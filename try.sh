#!/bin/sh
# try.sh clang | gcc
set -u
kind=$1; cd rmp || exit 1
git config --global --add safe.directory '*'
case $kind in clang) CC=clang CXX=clang++ type=clang ;; gcc) CC=gcc CXX=g++ type=gcc ;; esac
export CC CXX
$CXX --version | sed -n 1p; cov-build --version 2>&1 | sed -n 1p
python3 tools/configure.py > /dev/null 2>&1
b=$PWD/build/cov-$kind; w=$PWD/build/cov-work-$kind; mkdir -p "$w"
cmake -S . -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DPRODUCTION_BUILD=ON -DCCACHE_PROGRAM= -DRMP_PCH=OFF > "$w/configure.log" 2>&1 || { tail -30 "$w/configure.log"; exit 1; }
grep -E "=== C|WARNING" "$w/configure.log"
cmake --build "$b" --target raylib > "$w/raylib.log" 2>&1 || { tail -30 "$w/raylib.log"; exit 1; }
for t in template plain; do
  c=$w/$t.xml
  if [ $t = template ]; then
    cov-configure --config "$c" --template --compiler "$CXX" --comptype $([ $kind = clang ] && echo clangcxx || echo gxx) > "$w/$t.conf.log" 2>&1
    echo "$t C++: $?"
    cov-configure --config "$c" --template --compiler "$CC" --comptype $([ $kind = clang ] && echo clangcc || echo gcc) >> "$w/$t.conf.log" 2>&1
    echo "$t C: $?"
  else
    [ $kind = gcc ] && { cov-configure --config "$c" --gcc > "$w/$t.conf.log" 2>&1; echo "$t: $?"; } || { cov-configure --config "$c" --clang > "$w/$t.conf.log" 2>&1; echo "$t: $?"; }
  fi
  tail -4 "$w/$t.conf.log"
  cmake --build "$b" --target rmp --clean-first > /dev/null 2>&1
  find "$b" -path '*rmp.dir*' -name '*.o' -delete
  echo "::group::cov-build $kind $t"
  cov-build --config "$c" --dir "$w/$t" cmake --build "$b" --target rmp 2>&1 | tail -25
  echo "::endgroup::"
  echo "RESULT $kind $t: $(cov-manage-emit --dir "$w/$t" list 2>/dev/null | grep -c 'src/rmp/') lines name src/rmp; $(find src/rmp -name '*.cpp' | wc -l) .cpp there"
  cov-manage-emit --dir "$w/$t" list 2>&1 | sed -n 1,6p
  grep -hE "error( #[0-9]+)?:|catastrophic|\[ERROR\]" "$w/$t/build-log.txt" | sed 's/^.*rmp\/rmp\///' | sort | uniq -c | sort -rn | sed -n 1,20p | cut -c1-260
done
