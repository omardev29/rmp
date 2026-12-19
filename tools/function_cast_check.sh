#!/usr/bin/env bash
# No function in raylib is called through a pointer of another type (Omar,
# 2026-12-19). In C that is undefined behaviour, and UBSan's function check
# (clang's -fsanitize=function, part of "undefined") stops the program at the
# call: raylib registered RGFW_cb_keyfunc(const RGFW_keyEvent *) with a cast to
# RGFW_genericFunc, which RGFW calls with a const RGFW_event *, so a debug game
# on the RGFW backend died at the first key it was given. Nothing in CI saw it:
# no job presses a key on a window, and gcc has no such check.
#
# clang's -Wcast-function-type-strict names every cast from one function type
# to another, so this compiles raylib's modules with each desktop backend and
# reads what it says. A cast where either side is `void (*)(void)` -- the
# generic function pointer an OpenGL, EGL, GLX or Vulkan loader hands back, cast
# to the function's real type before the call -- is the loader idiom and
# correct, and passes. Any other cast fails, with where it is: give the
# function the type it is called through instead (thirdparty/raylib/PATCHES.md
# has the two this found).
#
# clang ships in the build image. On a machine without it this says so and
# exits 0; RMP_REQUIRE_CLANG=1, which CI sets, makes that a failure. A module
# that does not compile fails too: a check that read nothing passed nothing.
#
# Usage:
#   tools/function_cast_check.sh           raylib's modules, both backends
#   tools/function_cast_check.sh FILE...   exactly those files, with the same
#                                          flags -- the tests' probes

set -uo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)" || exit 1

SRC=thirdparty/raylib/src
CLANG=${CLANG:-clang}
BACKENDS="PLATFORM_DESKTOP_GLFW PLATFORM_DESKTOP_RGFW"
MODULES="rcore.c rshapes.c rtextures.c rtext.c rmodels.c raudio.c"
GENERIC='void (*)(void)'

if ! command -v "$CLANG" > /dev/null 2>&1 ||
   ! "$CLANG" -fsyntax-only -Werror=unknown-warning-option -Wcast-function-type-strict \
       -x c /dev/null < /dev/null > /dev/null 2>&1; then
  if [ "${RMP_REQUIRE_CLANG:-0}" = 1 ]; then
    echo "FAIL  no $CLANG with -Wcast-function-type-strict (clang 16 or later), and RMP_REQUIRE_CLANG=1"
    exit 1
  fi
  echo "skip  no $CLANG with -Wcast-function-type-strict here (clang 16 or later): the build image has one, and CI runs this"
  exit 0
fi

failed=0
seen=""

# "plain|aka" -> the canonical type: the aka when there is one.
canonical() {
  local pair=$1
  if [ -n "${pair#*|}" ]; then printf '%s' "${pair#*|}"; else printf '%s' "${pair%%|*}"; fi
}

# One cast warning: passes when either side is the generic function pointer.
judge() {
  local line=$1 where from to
  where=${line%%: warning:*}
  from=$(canonical "$(printf '%s\n' "$line" |
    sed -E "s/.*cast from '([^']*)'( \(aka '([^']*)'\))? to '.*/\1|\3/")")
  to=$(canonical "$(printf '%s\n' "$line" |
    sed -E "s/.* to '([^']*)'( \(aka '([^']*)'\))? converts to incompatible.*/\1|\3/")")
  if [ "$from" = "$GENERIC" ] || [ "$to" = "$GENERIC" ]; then
    return 0
  fi
  case " $seen " in *" $where "*) return 0 ;; esac
  seen="$seen $where"
  echo "FAIL  $where: a cast from $from to $to: the function is called through a type that is not its own"
  failed=1
}

check() {
  local backend=$1 file=$2 out status
  # GLFW is read for X11, the protocol a desktop Linux build speaks by
  # default ([linux] protocol); Wayland's code needs headers the build
  # generates, and calls through no pointer of its own.
  out=$("$CLANG" -std=gnu99 -fsyntax-only -Wno-everything -Wcast-function-type-strict \
          -D"$backend" -DGRAPHICS_API_OPENGL_33 -D_GNU_SOURCE -D_GLFW_X11 \
          -I"$SRC" -I"$SRC/external/glfw/include" "$file" < /dev/null 2>&1)
  status=$?
  if [ "$status" -ne 0 ]; then
    echo "FAIL  $file did not compile with $backend, so nothing in it was read:"
    printf '%s\n' "$out" | grep -E "error:" | sed -n '1,5s/^/        /p'
    failed=1
    return
  fi
  while IFS= read -r line; do
    [ -n "$line" ] && judge "$line"
  done < <(printf '%s\n' "$out" | grep -E "warning: cast from .* converts to incompatible function type")
}

if [ "$#" -gt 0 ]; then
  for file in "$@"; do
    for backend in $BACKENDS; do check "$backend" "$file"; done
  done
else
  for backend in $BACKENDS; do
    for module in $MODULES; do check "$backend" "$SRC/$module"; done
  done
  # GLFW itself, which only the GLFW backend builds.
  check PLATFORM_DESKTOP_GLFW "$SRC/rglfw.c"
fi

if [ "$failed" -ne 0 ]; then
  echo "FAIL: raylib does not pass the function-cast check (above)"
  exit 1
fi
echo "PASS: no function in raylib is called through a pointer of another type"
