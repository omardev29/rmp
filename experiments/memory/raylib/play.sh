#!/bin/bash
# In the image: every script's program linked again with the checker around raylib, and played.
cd /work/build/examples-check; mkdir -p /out/bin /out/log
clang -c -g -I/work/thirdparty/raylib/src /rl/rlcheck.c -o /out/rlcheck.o || exit 1
one() { t=$1; c=$(ninja -t commands $t 2>/dev/null | tail -1); c=${c#*-- }; c=${c% && :}; c=${c/ -o $t / -o \/out\/bin\/$t \/out\/rlcheck.o @\/rl\/wrap.txt }
  eval "$c" > /out/log/$t.link 2>&1 || { echo "$t: does not link: $(grep -m1 error /out/log/$t.link)"; return; }
  cd /work; RLCHECK_STACK=${STACK:-} RMP_E2E_COMPARE=1 timeout 900 /out/bin/$t < /dev/null > /out/log/$t.log 2>&1; r=$?; cd - > /dev/null
  echo "$t exit=$r $(grep -c '^RLCHECK' /out/log/$t.log) lines; $(grep 'RLCHECK DONE' /out/log/$t.log | tail -1) $(grep -c 'E2E PASS' /out/log/$t.log) pass"; }
export -f one; for t in ${ONLY:-$(ninja -t targets all | grep -oE "^(e2e_[a-z0-9_]+):" | tr -d : | sort -u)}; do echo $t; done | xargs -P 4 -I{} bash -c "one {}"
