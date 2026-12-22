#!/bin/bash
# ik.sh FILE DOMAIN SECONDS [options]: our code as C++20 through clang 14, then IKOS on the bitcode
S=${STUDY:?where the study was unpacked}; cd $S/ik; T=$S/tree/thirdparty; b=$(basename $1); 
X="-std=gnu++20"; C=clang++-14; case $1 in *.c) X="-std=gnu11"; C=clang-14;; esac
$C $X -c -emit-llvm -w -D__IKOS__ -D_FORTIFY_SOURCE=0 -U_GLIBCXX_ASSERTIONS -g -O0 -Xclang -disable-O0-optnone -DRMP_PRODUCTION_BUILD=0 -DPLATFORM_DESKTOP -I$S/tree/include -I$S/tree/tests -I$S/tree/src -isystem $T/cute_aseprite -isystem $T/cute_tiled -isystem $T/cJSON -isystem $T -isystem $T/raylib/src -isystem $T/clay -isystem $T/rres $1 -o $b.bc 2>$b.cc.log || { echo "$b: does not compile: $(grep -m1 error $b.cc.log | cut -c1-150)"; exit; }
s=$(date +%s.%N); timeout $3 /usr/bin/python3.12 /usr/bin/ikos -d=$2 -o $b.$2.db --format no "${@:4}" $b.bc > $b.$2.log 2>&1; r=$?
printf "%-16s %-16s %6.1fs %s%s\n" $b $2 $(echo "$(date +%s.%N) - $s" | bc) "$(grep -E 'Total number of|error' $b.$2.log | sed 's/Total number of //; s/  */ /g' | tr '\n' ';' | cut -c1-170)" "$([ $r = 124 ] && echo ' TIMEOUT')"
