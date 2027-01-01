#!/bin/sh
# What goes in a release archive's resources/: the pack, and nothing else.
#
# The framework's loader reads resources/resources.rres, and plain raylib calls
# reach it through the loader hook.
#
# One file, called by every POSIX packaging step (tools/ci/linux.sh,
# tools/ci/apple.sh, tools/ci/bsd.sh) and by tools/shipped_check.sh; tools/ci/windows_native.ps1
# says the same in PowerShell. Runnable here:
#
#     sh tools/ship_resources.sh package
#
# Usage: ship_resources.sh <package-dir>

set -e

DEST="${1:?usage: ship_resources.sh <package-dir>}"
mkdir -p "$DEST/resources"
test -f resources/resources.rres || {
    echo "FAIL: resources/resources.rres is not there. The pack_resources target"
    echo "      makes it, and a release ships it alone."
    exit 1; }
cp resources/resources.rres "$DEST/resources/"
echo "  ok    $DEST/resources/resources.rres"
