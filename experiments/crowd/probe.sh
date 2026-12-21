#!/usr/bin/env bash
# Times several ways of drawing 100 000 sprites on this machine's GPU:
#   ./probe.sh            the GPU the desktop uses
#   prime-run ./probe.sh  the other one, on a laptop with two
# Needs what the framework needs to build: cmake, ninja, a C compiler.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=${RMP_ROOT:-$(cd "$here/../.." && pwd)}
out=${PROBE_BUILD:-$root/build/crowd-probe}
mkdir -p "$out"
if ! { cmake -S "$root/thirdparty/raylib" -B "$out/raylib" -G Ninja -DCMAKE_BUILD_TYPE=Release \
         -DBUILD_EXAMPLES=OFF -DPLATFORM=Desktop -DGLFW_BUILD_WAYLAND=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.10 &&
       cmake --build "$out/raylib"; } > "$out/build.log" 2>&1; then
  tail -20 "$out/build.log"; echo "raylib did not build: $out/build.log"; exit 1
fi
lib=$(find "$out/raylib" -name libraylib.a | sed -n 1p)
"${CC:-cc}" -O2 -std=gnu11 -Wall -Wextra -o "$out/crowd_probe" "$here/crowd_probe.c" \
  -DPROBE_BUNNY="\"$root/tests/perf/resources/bunny.png\"" \
  -isystem "$root/thirdparty/raylib/src" "$lib" -lGL -lm -lpthread -ldl -lrt -lX11
export vblank_mode=0 __GL_SYNC_TO_VBLANK=0
"$out/crowd_probe" < /dev/null
