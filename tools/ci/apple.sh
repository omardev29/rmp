#!/usr/bin/env bash
# The macOS and iOS jobs, on a Mac with Xcode: what GitHub's macOS runners
# run, and what anybody runs the same way on their own Mac.
#
#   rmp ci apple macos   the universal release (arm64 and x86_64): what it is,
#                        the macOS it declares, a start with no GPU from
#                        another folder, rmp under zsh and its scripts under
#                        bash 3.2, and the archive it ships (macos-build.zip),
#                        held to its size budget and to rmp.toml
#   rmp ci apple ios     raylib's xcframework and the game's app for the
#                        simulator, unsigned: what is in the bundle, what
#                        rmp.toml says of it, ios-app-simulator.zip, and a
#                        start in the simulator
#   rmp ci apple simulator APP
#                        that start alone, of an app that is built: its log
#                        and its picture in build/ci/ios/
#
# The tools are pinned in thirdparty/FROZEN_VERSIONS.md. The workflow hands
# them (XCODE_VERSION, NINJA_VERSION, NINJA_MAC_SHA256, XCODEGEN_VERSION,
# XCODEGEN_SHA256; the canary hands "latest" and no sha256), and run anywhere
# else the job reads them there. Ninja and XcodeGen are downloaded into
# build/ci/tools/ and checked against their sha256; Xcode is chosen for this
# job alone, through DEVELOPER_DIR, never for the machine (no xcode-select).
#
# bash 3.2, like everything under tools/: it is the bash a Mac has.

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
ci_trap

TOOLS=build/ci/tools

# A pin of thirdparty/FROZEN_VERSIONS.md, by its name.
pin() {
  local found
  found=$(sed -n "s/^$1  *\([^ ]*\).*/\1/p" thirdparty/FROZEN_VERSIONS.md)
  [ -n "$found" ] || ci_fail "thirdparty/FROZEN_VERSIONS.md pins no $1"
  printf '%s\n' "$found"
}

# Checks FILE against SHA256, or, where none is pinned (a floating version,
# the canary's), says what it was.
verify() {
  local file=$1 sha=$2 what=$3 got
  got=$(shasum -a 256 "$file" | cut -d' ' -f1)
  if [ -n "$sha" ]; then
    [ "$got" = "$sha" ] || ci_fail "$what sha256 mismatch: expected $sha, got $got"
  else
    # Not an oversight: a floating version cannot have a pinned hash, and
    # failing here would stop the canary before it tested anything.
    ci_warning "$what" "$what sha256 not pinned; observed $got"
  fi
}

# Both jobs pin the runner image AND choose Xcode explicitly: `macos-latest`
# moved from macOS 15 to macOS 26 within a few months, taking the default
# Xcode with it, which is exactly the kind of drift an iOS build trips over
# first. On a developer's Mac with no version asked for, the Xcode it has.
select_xcode() {
  ci_stage "Select Xcode"
  local version=${XCODE_VERSION:-} app
  if [ -z "$version" ] && [ "$(ci_provider)" = local ]; then
    echo "  the Xcode this Mac has selected (thirdparty/FROZEN_VERSIONS.md pins $(pin xcode)):"
  else
    version=${version:-$(pin xcode)}
    if [ "$version" = latest ]; then
      # Canary mode: whatever the runner image ships today. With none, the
      # pattern itself is what is left, and the check below says so.
      app=$(printf '%s\n' /Applications/Xcode_*.app | sort -V | tail -n 1)
    else
      app="/Applications/Xcode_${version}.app"
    fi
    if [ ! -d "$app" ]; then
      echo "Available:"
      printf '  %s\n' /Applications/Xcode*.app
      ci_fail "Xcode $version is not installed on this machine. Update the 'xcode' pin in thirdparty/FROZEN_VERSIONS.md."
    fi
    DEVELOPER_DIR="$app/Contents/Developer"
    export DEVELOPER_DIR
  fi
  xcodebuild -version
  # A contract line the canary's triage greps for. Deliberately not a regex
  # over `xcodebuild -version` output, which would work today and break
  # silently the day Apple reformats it. The key matches the pin name in
  # FROZEN_VERSIONS.md so the diff lines up.
  echo "CANARY_OBSERVED xcode=$(xcodebuild -version | awk 'NR == 1 { print $2 }')"
  echo "runner image: ${ImageOS:-unknown} ${ImageVersion:-unknown}"
}

# `brew install ninja` was a network call to an unversioned formula whose
# macOS requirements move on Homebrew's schedule, not ours.
pinned_ninja() {
  ci_stage "Install Ninja (pinned)"
  local version=${NINJA_VERSION:-} sha=${NINJA_MAC_SHA256:-}
  if [ -z "$version" ]; then
    version=$(pin ninja_mac)
    sha=$(pin ninja_mac_sha256)
  fi
  local dir="$TOOLS/ninja-$version"
  rm -rf "$dir"
  mkdir -p "$dir"
  curl -fsSL --proto '=https' --proto-redir '=https' -o "$dir/ninja-mac.zip" \
    "https://github.com/ninja-build/ninja/releases/download/v${version}/ninja-mac.zip"
  verify "$dir/ninja-mac.zip" "$sha" ninja
  unzip -o -q "$dir/ninja-mac.zip" -d "$dir"
  chmod +x "$dir/ninja"
  PATH="$PWD/$dir:$PATH"
  export PATH
  ninja --version
}

# Kept with its bin/ and share/: xcodegen finds its SettingPresets beside
# the binary, so a bare copy of bin/xcodegen breaks.
pinned_xcodegen() {
  ci_stage "Install XcodeGen (pinned)"
  local version=${XCODEGEN_VERSION:-} sha=${XCODEGEN_SHA256:-}
  if [ -z "$version" ]; then
    version=$(pin xcodegen)
    sha=$(pin xcodegen_sha256)
  fi
  local dir="$TOOLS/xcodegen-$version"
  rm -rf "$dir"
  mkdir -p "$dir"
  curl -fsSL --proto '=https' --proto-redir '=https' -o "$dir/xcodegen.zip" \
    "https://github.com/yonaskolb/XcodeGen/releases/download/${version}/xcodegen.zip"
  verify "$dir/xcodegen.zip" "$sha" xcodegen
  unzip -o -q "$dir/xcodegen.zip" -d "$dir"
  PATH="$PWD/$dir/xcodegen/bin:$PATH"
  export PATH
  xcodegen --version
}

is_framework() {
  [ "$(python3 tools/rmp.py --mode)" = framework ]
}

# What counts the heap for `rmp run perf --verbose` stands in front of malloc() in a way
# of macOS's own (tools/heap_count.c), and only a Mac can show it. The framework's alone:
# a game has not got its test.
heap_counter() {
  is_framework || return 0
  ci_stage "The heap a program asks for, counted"
  python3 -m unittest -v tests.rmp_test.HeapCounterTest
}

# The one-liner a Mac user pastes, `curl -fsSL .../install.sh | sh`, under
# both shells it meets here: /bin/sh (bash 3.2 in POSIX mode) and zsh, each
# into a temporary HOME. The script arrives on stdin, as it does through
# curl, with a line after it that must still print: a command in it that
# read stdin would have eaten that line. Run twice, the second run changes
# nothing. The source is this commit as a fresh one-commit repository: a
# blobless clone of the shallow checkout itself loops in git's promisor
# fetch and never finishes. The framework's alone: a game has no installer.
install_sh() {
  is_framework || return 0
  ci_stage "install.sh under /bin/sh and zsh, into a temporary HOME"
  local temp src out shell login rc home run link clone help
  temp=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/rmp-install.XXXXXX")
  src="$temp/rmp-source"
  out="$temp/install.txt"
  mkdir -p "$src"
  git archive -o "$temp/rmp-source.tar" HEAD
  tar -xf "$temp/rmp-source.tar" -C "$src"
  git -C "$src" init -q -b main
  git -C "$src" add -A
  git -C "$src" -c user.name=ci -c user.email=ci@localhost commit -q -m source
  # The shell that reads the script, $SHELL, and the file it gets.
  for shell in /bin/sh zsh; do
    if [ "$shell" = zsh ]; then login=/bin/zsh rc=.zshrc; else login=/bin/bash rc=.bash_profile; fi
    home=$(mktemp -d "$temp/home.XXXXXX")
    for run in 1 2; do
      if ! { cat tools/install.sh; echo 'echo RMP_INSTALL_TAIL'; } |
        env -u ZDOTDIR HOME="$home" SHELL="$login" RMP_INSTALL_SOURCE="$src" "$shell" -s > "$out"; then
        cat "$out"
        ci_fail "install.sh under $shell failed (run $run)"
      fi
      cat "$out"
      [ "$(tail -n 1 "$out")" = RMP_INSTALL_TAIL ] \
        || ci_fail "$shell never reached the line after install.sh: something read its stdin"
      if [ "$run" = 1 ]; then cp "$home/$rc" "$temp/rc-first"; fi
    done
    link="$home/.local/bin/rmp"
    clone=$(cd "$home/.local/share/rmp" && pwd -P)
    [ "$(readlink "$link")" = "$clone/rmp" ] \
      || ci_fail "$link points at $(readlink "$link"), not $clone/rmp"
    help=$("$link" help)
    case $help in
      "usage: rmp"*) ;;
      *) ci_fail "$link help printed: $help" ;;
    esac
    [ "$(grep -c 'added by rmp install' "$home/$rc")" = 1 ] \
      || ci_fail "the temporary HOME's $rc does not hold exactly one rmp block"
    cmp "$home/$rc" "$temp/rc-first" || ci_fail "the second run changed ~/$rc"
    grep -q 'up to date' "$out" || ci_fail "the second run did not update the clone"
    echo "PASS: install.sh under $shell (SHELL=$login) linked rmp and wrote ~/$rc once"
  done
}

macos() {
  local name bin
  name=$(ci_project_name)
  bin="build/release/$name"
  select_xcode
  pinned_ninja

  # Universal binary: the runners are Apple Silicon, so an arm64-only build
  # left every Intel Mac user with nothing.
  ci_stage "Configure"
  cmake --preset release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
  ci_stage "Build"
  cmake --build --preset release
  ci_stage "Pack resources (AES rres)"
  cmake --build --preset release --target pack_resources

  ci_stage "Test (static) -- binary is a universal Mach-O with both slices"
  [ -f "$bin" ] || ci_fail "$bin not found"
  [ -x "$bin" ] || ci_fail "$bin not executable"
  file "$bin"
  grep -qi "Mach-O" <<< "$(file "$bin")" || ci_fail "not a Mach-O binary"
  local slices
  slices=$(lipo -info "$bin")
  echo "$slices"
  grep -q "arm64" <<< "$slices" || ci_fail "no arm64 slice"
  grep -q "x86_64" <<< "$slices" || ci_fail "no x86_64 slice"
  echo "PASS: universal Mach-O (arm64 + x86_64)"

  # Every slice says which macOS it needs, and a Mac older than that will not
  # open it. Without a deployment target both slices said 26.0 -- the
  # runner's own macOS -- and this job, running on macOS 26, could not notice.
  # The target is read back from the CMake cache rather than repeated here:
  # CMakeLists.txt is the one place it lives, and an empty read fails the
  # check instead of passing it.
  ci_stage "Test (static) -- every slice runs on the macOS the build declares"
  local min_os
  min_os=$(sed -n 's/^CMAKE_OSX_DEPLOYMENT_TARGET:[A-Z]*=//p' build/release/CMakeCache.txt)
  python3 tools/binary_check.py macos "$bin" --min-os "$min_os"

  # macOS shipped for years proving only that it COMPILES, which is the
  # weaker half of what CI is for: the segfault-at-shutdown from phase 3
  # compiled cleanly on all seventeen targets and was caught by a runtime
  # test that only Linux had. PLATFORM=Memory is what makes running possible
  # without a display: raylib's software renderer rasterises into a plain
  # buffer, so there is no GPU, no window and no window server to be logged
  # into. Single-slice on purpose: this one is never shipped, it is run. The
  # same tools/render_check.sh the BSD jobs and a laptop run.
  ci_stage "Test (runtime) -- boot and render with no GPU"
  sh tools/render_check.sh Ninja "" "$name"

  # The release, next to its resources/resources.rres the way the zip ships
  # it, started from a folder with no resources/ in it -- the way a player
  # starts it from Finder.
  ci_stage "Test (runtime) -- the release starts from any folder"
  sh tools/shipped_check.sh Ninja "" "$name"

  # `rmp` where a Mac user types it: zsh is the login shell, and the scripts
  # `rmp test config` hands on must run under the bash Apple ships, 3.2,
  # forever. The Linux jobs have bash 5 and cannot notice a bash-4 feature --
  # versions_check.sh shipped one, `declare -A`, and nothing said so. The
  # runner may put a newer bash first on PATH, so /bin/bash is named.
  ci_stage "rmp under zsh, and its scripts under bash 3.2"
  local by_sh by_zsh
  by_sh=$(sh ./rmp help)
  by_zsh=$(zsh ./rmp help)
  case $by_zsh in
    "usage: rmp"*) ;;
    *) ci_fail "zsh ./rmp help printed no usage" ;;
  esac
  [ "$by_sh" = "$by_zsh" ] || ci_fail "zsh and sh print different help"
  /bin/bash -c 'echo "bash $BASH_VERSION"'
  /bin/bash tools/versions_check.sh
  zsh ./rmp test config

  heap_counter
  install_sh

  ci_stage "Package"
  rm -rf package macos-build.zip
  mkdir -p package/resources
  # LICENSES.txt: the full notice of everything vendored, generated by
  # tools/configure.py from the licence files in thirdparty/. Absent when
  # [deploy] licenses = false, which is why this is not a hard cp.
  if [ -f cmake/generated/LICENSES.txt ]; then
    cp cmake/generated/LICENSES.txt package/
  fi
  cp "$bin" package/
  sh tools/ship_resources.sh package   # the pack
  (cd package && zip -qr ../macos-build.zip .)
  echo "  packed macos-build.zip"

  # The binary as linked and the copy that ships, each held to its line in
  # tools/size_budget.txt (past 1.5% a warning, past 10% a failure). The
  # measured line is printed either way, so this log is all it takes to
  # update the file.
  ci_stage "Within its size budget"
  python3 tools/size_check.py macos "$bin" "package/$name"

  # What rmp.toml says, read back out of what ships (tools/toml_check.py): the
  # backend, the title, the modules left out and UPX.
  ci_stage "The binary is what rmp.toml says"
  python3 tools/toml_check.py macos "$bin" "package/$name"
}

ios() {
  local name app bundle_id
  name=$(ci_project_name)
  app="ios/dd/Build/Products/Debug-iphonesimulator/$name.app"
  select_xcode

  # rmp.toml becomes gradle.properties, the XcodeGen spec, the launcher icons
  # and the CMake config. CMake runs this itself, but XcodeGen never invokes
  # CMake, so it is spelled out. No --require-icons: the iOS app icon is a
  # copy of the 1024px source, not a resize, so it needs no image library. And
  # --require-notices: the iOS LICENSES.txt credits the raylib-iOS fork, whose
  # LICENSE is in the submodule; on a laptop without it configure warns and
  # writes no iOS notice, and here that would be a bundle with no third-party
  # notice, so it is a failure.
  ci_stage "Generate configuration"
  python3 tools/configure.py --require-notices

  # ios/project.yml names .../projects/Xcode26/raylib/bridge in its header
  # search path: upstream's folder name, in a submodule pinned to a commit.
  # The day the submodule is bumped past a reorganisation, this says so with
  # an instruction, instead of a wall of "IOSBridge.h not found" from clang.
  ci_stage "Guard -- the raylib-iOS bridge is where project.yml expects"
  local bridge=thirdparty/raylib-ios/projects/Xcode26/raylib/bridge/IOSBridge.h
  if [ ! -f "$bridge" ]; then
    if [ -d thirdparty/raylib-ios/projects ]; then
      echo "Found instead:"
      find thirdparty/raylib-ios/projects -name '*.h' | sed -n '1,20p'
    fi
    ci_fail "$bridge is gone -- the fork reorganised its projects/ layout. Update HEADER_SEARCH_PATHS in ios/project.yml."
  fi
  echo "PASS: bridge header present"

  ci_stage "Build raylib.xcframework (device + simulator)"
  (cd thirdparty/raylib-ios/projects/scripts && chmod +x build-ios-xcframework.sh \
    && ./build-ios-xcframework.sh)

  pinned_xcodegen
  ci_stage "Generate Xcode project"
  (cd ios && xcodegen generate)

  # An explicit derived-data path, so the .app has one known place instead of
  # being hunted for across ~/Library/Developer.
  ci_stage "Build app (simulator, no signing)"
  (cd ios && xcodebuild -project "$name.xcodeproj" -scheme "$name" \
    -destination 'generic/platform=iOS Simulator' \
    -derivedDataPath ./dd \
    CODE_SIGNING_ALLOWED=NO build)

  ci_stage "Test (static) -- xcframework + .app bundle exist"
  [ -d thirdparty/raylib-ios/raylib.xcframework ] || ci_fail "raylib.xcframework missing"
  if [ ! -d "$app" ]; then
    ls -R ios/dd/Build/Products || true
    ci_fail "$app not built"
  fi
  [ -x "$app/$name" ] || ci_fail "app binary missing"
  grep -qi "Mach-O" <<< "$(file "$app/$name")" || ci_fail "not Mach-O"
  # `simctl install` says "Missing bundle ID" both for a malformed bundle and
  # for a simulator that failed to boot, which is not a useful distinction at
  # 2am. Rule out the bundle here, where the error can name the problem.
  if [ ! -f "$app/Info.plist" ]; then
    ls -la "$app"
    ci_fail "no Info.plist in the .app"
  fi
  if ! bundle_id=$(bundle_id_of "$app"); then
    plutil -p "$app/Info.plist"
    ci_fail "Info.plist has no CFBundleIdentifier"
  fi
  echo "bundle id: $bundle_id"
  as_apple_reads_it "$app" "$bundle_id"
  # The assets fix: resources/ must actually be inside the bundle.
  if [ ! -d "$app/_game/resources" ]; then
    ls -la "$app" "$app/_game"
    ci_fail "resources/ not copied into the .app, as _game/resources"
  fi
  ls "$app/_game/resources"
  echo "PASS: iOS artifact checks ($app)"

  # What rmp.toml says, read back out of the .app's Info.plist as Xcode wrote
  # it (tools/toml_check.py): [ios] bundle_id and deployment_target, and
  # [window] orientation.
  ci_stage "The app is what rmp.toml says"
  python3 tools/toml_check.py ios "$app"

  # Before the simulator: an app that does not start is one to look at.
  ci_stage "Package .app"
  rm -f ios-app-simulator.zip
  ditto -c -k --sequesterRsrc --keepParent "$app" ios-app-simulator.zip
  ls -la ios-app-simulator.zip

  simulator "$app"
}

# What the app's Info.plist says, read as a file.
bundle_id_of() {
  python3 -c 'import plistlib, sys; print(plistlib.load(open(sys.argv[1], "rb"))["CFBundleIdentifier"])' "$1/Info.plist"
}

# as_apple_reads_it APP ID: the same id, as Apple's own code reads it, which is
# how anything that installs the app does. The file alone is right in an app that
# no simulator takes: a folder called `resources` at the top of it, in any case,
# makes it another kind of bundle, whose Info.plist is looked for in there.
as_apple_reads_it() {
  local seen path=$1
  case "$path" in /*) ;; *) path=$PWD/$path ;; esac
  seen=$(osascript -l JavaScript -e "ObjC.import('Foundation'); String(ObjC.unwrap(\$.NSBundle.bundleWithPath('$path').bundleIdentifier))")
  if [ "$seen" != "$2" ]; then
    ls -la "$1"
    ci_fail "Apple reads '$seen' as the app's bundle id, and its Info.plist says '$2': is there a folder called resources, contents or support files at the top of the .app?"
  fi
}

# limit SECONDS COMMAND...: macOS has no `timeout`, and every one of simctl's
# waits is without end. A command that is cut ends with 142.
limit() { perl -e 'alarm shift; exec @ARGV or die "$ARGV[0]: $!\n"' "$@"; }

# The app started in the simulator, for real: Apple Silicon's Metal under the
# app's ANGLE (ES3 over Metal). The game says it booted, loaded its files, drew
# and ended, which is what every other target's boot is held to.
#
# What it writes to be looked at is in build/ci/ios/: game.log and picture.png.
#
# A simulator that does not come up is said so, and is not the game's fault:
# GitHub's Macs are virtual, and their first `simctl` takes minutes
# (actions/runner-images #15247 and #13459). `simctl bootstatus` ends its list
# with "Status=4294967295, isTerminal=YES" when all is well.
simulator() {
  local app=${1%/} out=$CI_DIR/ios bundle_id udid launch try
  [ -d "$app" ] || ci_fail "no app at $app"
  bundle_id=$(bundle_id_of "$app")
  as_apple_reads_it "$app" "$bundle_id"
  rm -rf "$out" && mkdir -p "$out"

  ci_stage "The iOS simulator comes up"
  # One the machine already has, of its newest iOS, rather than `simctl create`:
  # a fresh one runs first-boot Data Migration, which took over four minutes.
  udid=$(xcrun simctl list devices available -j | python3 -c '
import json, re, sys
found = []
for key, devices in json.load(sys.stdin)["devices"].items():
    version = re.search(r"\.iOS-([0-9-]+)$", key)
    if version:
        found += [([int(n) for n in version[1].split("-")], d["udid"], d["name"]) for d in devices
                  if d.get("isAvailable", True) and d.get("name", "").startswith("iPhone")]
if found:
    version, udid, name = max(found, key=lambda one: one[0])
    print(udid)
    print("%s, iOS %s" % (name, ".".join(map(str, version))), file=sys.stderr)')
  if [ -z "$udid" ]; then
    xcrun simctl list devices available
    ci_fail "no available iPhone simulator on this machine"
  fi
  echo "simulator: $udid"
  SIMULATOR=$udid
  trap 'code=$?; shutdown_simulator; ci_finish "$code"' EXIT
  for try in 1 2; do
    xcrun simctl boot "$udid" || true      # already-booted is not an error
    if limit 600 xcrun simctl bootstatus "$udid" -b; then break; fi
    [ "$try" = 1 ] || ci_fail "the simulator did not come up, twice: this is the Mac and says nothing of the game. Run the job again."
    echo "the simulator did not come up: once more"
    xcrun simctl shutdown "$udid" || true
  done

  ci_stage "The app starts in it"
  limit 300 xcrun simctl install "$udid" "$app" || ci_fail "the simulator came up and did not take the app: it says why above"
  echo "installed $bundle_id"
  # The launch is put in the background and watched. SIMCTL_CHILD_* reaches the
  # app's process: without the frame budget the app never exits -- UIKit owns
  # the run loop.
  SIMCTL_CHILD_RAY_TEST_MAX_FRAMES=60 \
    xcrun simctl launch --console-pty "$udid" "$bundle_id" > "$out/pty.log" 2>&1 < /dev/null &
  launch=$!
  # A 240 s ceiling, left as soon as the app says it is done: its last line,
  # the count of the game's mistakes the framework reported, printed after
  # RAY_TEST_DONE_FRAMES.
  for _ in $(seq 1 120); do
    grep -q RAY_TEST_REPORTS= "$out/pty.log" && break
    kill -0 "$launch" 2>/dev/null || break
    sleep 2
  done
  kill "$launch" 2>/dev/null || true
  wait "$launch" 2>/dev/null || true
  # The console is a pty, which ends a line with \r\n: the marks are read
  # without it.
  tr -d '\r' < "$out/pty.log" > "$out/game.log"
  rm -f "$out/pty.log"
  echo "--- simulator log ---"
  cat "$out/game.log"
  # texture=0x0 meant the app booted and its assets were not in the bundle,
  # which is what this caught the first time it ran: the marks hold it.
  ci_boot_check "$out/game.log"

  # The same file in the same simulator, as a program of its own.
  if [ -f tests/stack_canary.cpp ]; then
    ci_stage "The stack running out is said"
    xcrun --sdk iphonesimulator clang++ -std=c++20 -O2 \
      -target "$(uname -m)-apple-ios16.0-simulator" \
      src/rmp/app/stack.cpp tests/stack_canary.cpp -o "$out/stack_canary"
    codesign --force --sign - "$out/stack_canary"
    sh tools/stack_check.sh "$out/stack_canary" xcrun simctl spawn "$udid"
    rm -f "$out/stack_canary"
  fi

  # And once more with no budget, to be looked at. The run above is the test:
  # a picture that cannot be taken is not a failure of the game's.
  if limit 60 xcrun simctl launch "$udid" "$bundle_id" < /dev/null; then sleep 5; fi
  if ! limit 60 xcrun simctl io "$udid" screenshot "$out/picture.png"; then
    echo "no picture: simctl did not take it"
  fi
  echo "PASS: iOS simulator boot + render"
}

# The simulator this job booted, shut down however the job ends.
SIMULATOR=""
shutdown_simulator() {
  if [ -n "$SIMULATOR" ]; then
    xcrun simctl shutdown "$SIMULATOR" > /dev/null 2>&1 || true
  fi
}

case "${1:-}" in
  macos) macos ;;
  ios) ios ;;
  simulator) [ -n "${2:-}" ] || { echo "usage: rmp ci apple simulator APP"; exit 2; }; simulator "$2" ;;
  *) echo "usage: rmp ci apple macos | ios | simulator APP"; exit 2 ;;
esac
