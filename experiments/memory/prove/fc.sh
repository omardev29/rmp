#!/bin/bash
# fc.sh NAME SECONDS "FRAMA-C ARGUMENTS": Eva, and what it could not prove
S=${STUDY:?where the study was unpacked}; n=$1; s=$(date +%s.%N)
timeout $2 podman run --rm --init -v $S/fc:/w:ro -w /w --entrypoint "" docker.io/framac/frama-c:34.0 bash -lc "frama-c $3" > $S/fc/$n.log 2>&1; r=$?
printf "%-22s %6.1fs %s | %s%s\n" $n $(echo "$(date +%s.%N) - $s" | bc) "$(grep -oE '[0-9]+ alarms generated' $S/fc/$n.log | tail -1)" "$(grep -E 'coverage of statements|functions analyzed|preconditions|valid|User Error|syntax error' $S/fc/$n.log | tail -4 | sed 's/  */ /g' | tr '\n' ';' | cut -c1-260)" "$([ $r = 124 ] && echo ' TIMEOUT')"
