#!/bin/sh
# The stack running out is said, on this machine: tests/stack_canary.cpp runs out of it
# in each way, and crashes in others, and what it printed is read.
#
#   tools/stack_check.sh PROGRAM [RUNNER...]
#
# PROGRAM is the canary (`cmake --build TREE --target stack_canary`). RUNNER is what
# starts it where the machine cannot by itself: `xcrun simctl spawn UDID` for iOS's
# simulator, wine for a Windows one.
#
# POSIX sh, and no temporary file: the BSDs run it, and Git's shell on Windows.

set -eu

[ "$#" -ge 1 ] || { echo "usage: tools/stack_check.sh PROGRAM [RUNNER...]"; exit 2; }
PROGRAM=$1
shift
NOTICE='the stack ran out'
failed=0

run() { # run HOW [N]: $out is what it said, $status how it ended
    status=0
    if [ -n "$RUNNER" ]; then
        # shellcheck disable=SC2086 # a command and its arguments, as they were given
        out=$($RUNNER "$PROGRAM" "$@" 2>&1 < /dev/null) || status=$?
    else
        out=$("$PROGRAM" "$@" 2>&1 < /dev/null) || status=$?
    fi
}

bad() {
    failed=1
    echo "  FAIL  $1"
    printf '%s\n' "$out" | sed -n '1,12p' | sed 's/^/          /'
}

RUNNER="$*"

for how in deep array thread; do
    run "$how"
    if [ "$status" -eq 0 ]; then bad "$how: it ran out of stack and ended with status 0"
    elif ! printf '%s\n' "$out" | grep -q "$NOTICE"; then bad "$how: nothing said that the stack ran out (status $status)"
    else echo "  ok    $how: said, and still a crash (status $status)"; fi
done
for how in wild sent unwatched; do
    run "$how"
    if [ "$status" -eq 0 ]; then bad "$how: it crashed and ended with status 0"
    elif printf '%s\n' "$out" | grep -q "$NOTICE"; then bad "$how: it was called a stack overflow, and is not one"
    else echo "  ok    $how: not called one (status $status)"; fi
done

# And how much was used, measured: about what it was asked to use. ASan keeps the locals
# of a function somewhere else, so a build with it is only held to have measured.
run used 100000
used=$(printf '%s\n' "$out" | sed -n 's/^used=\([0-9]*\) .*/\1/p')
least=100000
case $out in *sanitized*) least=1 ;; esac
if [ "$status" -eq 0 ] && [ -n "$used" ] && [ "$used" -ge "$least" ] && [ "$used" -le 160000 ]; then
    echo "  ok    used 100000: measured as $used"
else
    bad "used 100000: measured as ${used:-nothing} (status $status)"
fi

[ "$failed" -eq 0 ] || { echo "FAIL: the stack's end is not said as it has to be here"; exit 1; }
echo "PASS: the stack running out is said, and nothing else is called that"
