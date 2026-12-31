#!/usr/bin/env bash
# CI's rmp_new job, the framework's alone: every game starts as `rmp new`, and
# what it copies is a list in tools/rmp.py. A file a game needs and the list
# leaves out is a game that does not build -- and the framework never notices,
# because the framework has the file. So a game is made from this commit,
# here, and has to pass what its own CI runs: actionlint, the workflows
# agreeing with each other, and its `rmp test` -- the configuration, a frame
# drawn in software, a boot.
#
#   rmp ci rmp_new    in the build image (tools/dev_shell.sh ./rmp ci rmp_new),
#                     from the framework's checkout, which `rmp new` copies
#
# The game is made in $GAME, which must not exist yet; without it, in a new
# folder under the system's temporary one. A game gets no copy of this script
# (FRAMEWORK_ONLY in tools/rmp.py): it has no `rmp new` to check.

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
ci_trap

FRAMEWORK=$PWD
[ "$(python3 tools/rmp.py --mode)" = framework ] \
  || ci_fail "rmp ci rmp_new checks what the framework's rmp new makes; this is a game"
SCRATCH=$(mktemp -d)
GAME=${GAME:-$SCRATCH/ci_game}

# ---------------------------------------------------------------------------
ci_stage "rmp new"
./rmp new "$GAME"
cd "$GAME"
[ "$(python3 tools/rmp.py --mode)" = game ] || ci_fail "the game says it is the framework"
# The framework's own things stay behind. tests/rmp_test.py checks the whole
# tree; these are the ones that would change what the game's CI does.
for f in tests/configure_test.py examples CLAUDE.md .claude tools/lint.sh \
         LICENSE tools/naming_check.sh .github/workflows/canary.yml \
         tests/deep.cmake tests/fuzz tests/property tests/mutation \
         thirdparty/rapidcheck .github/workflows/deep.yml tools/fuzz.sh \
         tools/mutation.sh tools/ci/rmp_new.sh; do
  if [ -e "$f" ]; then ci_fail "$f reached the game"; fi
done
case "$(git ls-files -s thirdparty/raylib-ios)" in
  "160000 "*) echo "  ok    raylib-iOS is a submodule, pinned" ;;
  *) ci_fail "thirdparty/raylib-ios is not a gitlink in the game" ;;
esac
case "$(git ls-files -s rmp)" in
  "100755 "*) echo "  ok    rmp is executable in the game's index" ;;
  *) ci_fail "rmp is not executable in the game's index" ;;
esac

# ---------------------------------------------------------------------------
ci_stage "The game's workflows lint clean"
actionlint -color
bash "$FRAMEWORK/tools/workflow_check.sh" "$GAME"
echo "PASS: the game's workflows"

# ---------------------------------------------------------------------------
ci_stage "rmp test, in the game"
./rmp test config
# The presets a game gets all configure in it -- `lint` asks for the tests and
# examples a game does not have, and stopped at "No SOURCES given to target"
# until the targets were guarded.
cmake --preset lint > /dev/null
# And none of the framework's deep tests: CMakeLists.txt includes
# tests/deep.cmake OPTIONAL, and a game has no such file. The list is read
# whole first, never piped: under pipefail, a `grep -q` that stops at the
# first match leaves ninja writing into a closed pipe, and once the list
# outgrows the pipe's 64 KB (the framework's is 63 KB) its 141 turns a match
# into "not there" -- and a ninja that failed would have read as "not there"
# too. `rmp: phony` is the proof the list is the game's build and not an
# empty one.
targets=$(ninja -C build/lint -t targets all)
case "$targets" in
  *"rmp: phony"*) ;;
  *) ci_fail "ninja listed no rmp target in build/lint: the check below would see nothing" ;;
esac
if grep -E '^(fuzz_|property_test|rapidcheck)' <<< "$targets" > /dev/null; then
  ci_fail "the game's build has the framework's deep test targets"
fi
# A game has no golden frame: the boot, the pixels and a clean exit.
OUT=$(./rmp test render 2>&1) || { printf '%s\n' "$OUT"; ci_fail "rmp test render, in the game"; }
printf '%s\n' "$OUT"
grep -q "no golden hash" <<< "$OUT" \
  || ci_fail "the game compared a golden frame it should not have"
xvfb-run -a -s "-screen 0 1280x720x24" ./rmp test smoke

# ---------------------------------------------------------------------------
# What makes the next build short (cmake/build_speed.cmake), in games as rmp new
# leaves them: the precompiled headers are there and used, a second game takes
# the framework from the first through ccache, and a new title compiles a handful
# of files. PLATFORM=Memory, which needs no display.
ci_stage "Precompiled headers, and ccache shared by two games"
CCACHE_DIR=$(mktemp -d "$SCRATCH/ccache.XXXXXX")
export CCACHE_DIR
speed_build() {  # speed_build FOLDER [CMAKE OPTION...]: builds the game there, and starts it
  local dir=$1 name; shift
  name=$(python3 tools/configure.py --print-name)
  cmake --preset memory -B "$dir" "$@" > /dev/null
  cmake --build "$dir" --target "$name" > "$SCRATCH/speed.log" || { cat "$SCRATCH/speed.log"; ci_fail "$dir did not build"; }
  [ "$(find "$dir/CMakeFiles/$name.dir" -name 'cmake_pch.hxx.[pg]ch' | wc -l)" = 1 ] \
    || ci_fail "the game has no precompiled header in $dir"
  RAY_TEST_MAX_FRAMES=10 "$dir/$name" < /dev/null > "$SCRATCH/speed_run.log" 2>&1 \
    || { cat "$SCRATCH/speed_run.log"; ci_fail "$dir/$name did not run"; }
  ci_boot_check "$SCRATCH/speed_run.log"
}
FAST=build/memory  # inside the game, where a build is: ccache sees the paths from there
rm -rf "$FAST"  # `rmp test render` built it above, and what is built is not put in this cache
library_pch() { find "$1/CMakeFiles/rmp.dir" -name 'cmake_pch.hxx.[pg]ch' | wc -l; }
speed_build "$FAST"
[ "$(library_pch "$FAST")" = 0 ] || ci_fail "with ccache, the framework's library has a precompiled header"
speed_build "$SCRATCH/alone" -DCCACHE_PROGRAM=OFF
[ "$(library_pch "$SCRATCH/alone")" = 1 ] || ci_fail "with no ccache, the framework's library has none"
# The other half of `pch`: what forgot an #include compiles with it, and a build without says so.
printf 'Vector2 planted() { return { 1.0f, 2.0f }; }\n' > src/planted.cpp
cmake --build "$FAST" > /dev/null || ci_fail "a file does not start from the precompiled header"
if cmake --preset memory -B "$SCRATCH/off" -DRMP_PCH=OFF > /dev/null \
  && cmake --build "$SCRATCH/off" > /dev/null 2>&1; then ci_fail "RMP_PCH=OFF still has a precompiled header"; fi
rm src/planted.cpp
sed 's/^title  *=.*/title = "Another"/' rmp.toml > "$SCRATCH/rmp.toml" && cp "$SCRATCH/rmp.toml" rmp.toml
cmake --build "$FAST" > "$SCRATCH/speed.log" || { cat "$SCRATCH/speed.log"; ci_fail "a new title did not build"; }
COUNT=$(grep -c 'Building CXX' "$SCRATCH/speed.log" || true)
if [ "$COUNT" -lt 1 ] || [ "$COUNT" -gt 10 ]; then ci_fail "a new title compiled $COUNT files, not a handful"; fi
git checkout -q rmp.toml
rm -rf "$FAST" "$SCRATCH/alone" "$SCRATCH/off"
"$FRAMEWORK/rmp" new "$SCRATCH/ci_game_two" > /dev/null
ccache --zero-stats > /dev/null
(cd "$SCRATCH/ci_game_two" && speed_build "$FAST")
ccache --print-stats > "$SCRATCH/ccache.txt"
HITS=$(awk '$1 == "direct_cache_hit" || $1 == "preprocessed_cache_hit" {n += $2} END {print n + 0}' "$SCRATCH/ccache.txt")
MISSES=$(awk '$1 == "cache_miss" {print $2}' "$SCRATCH/ccache.txt")
echo "  the second game: $HITS files from the first, $MISSES compiled"
if [ "$HITS" -lt 60 ] || [ "$MISSES" -gt 12 ]; then ci_fail "the second game compiled the framework again"; fi
rm -rf "$SCRATCH/ci_game_two" "$CCACHE_DIR"
unset CCACHE_DIR
echo "PASS: a game's builds are short, and what they make starts"

# ---------------------------------------------------------------------------
# [project] cpp_version = 23: the game's files have std::expected, the framework's are C++20 as
# they always are, and it starts. A compiler that has not got it is said in the configure, with
# nothing built: the image's Clang is one, beside its GCC's library.
ci_stage "A game in C++23"
cp rmp.toml "$SCRATCH/cpp20.toml"
in_cpp23() {  # in_cpp23 COMPILER: rmp.toml, in C++23 with that [dev] compiler
  sed -e 's/^cpp_version *=.*/cpp_version = 23/' -e "s/^compiler *=.*/compiler = \"$1\"/" \
      -e '0,/^disabled *=.*/s//disabled = ["netbsd-x64"]/' "$SCRATCH/cpp20.toml" > rmp.toml
}
cat > src/cpp23.cpp <<'CPP'
#include <rmp/scene.h>
#include <rmp/ui.h>
#include <expected>
#include <string>
static_assert(__cplusplus > 202002L);
std::expected<int, std::string> lives(int asked) {
    if (asked < 1) return std::unexpected("none");
    return asked;
}
CPP
in_cpp23 gcc
speed_build "$SCRATCH/cpp23" -DRMP_PCH=ON
python3 - "$SCRATCH/cpp23/compile_commands.json" <<'PY' || ci_fail "the game's files and the framework's are not in the C++ they should"
import json, re, sys
said = {"game": set(), "framework": set()}
for one in json.load(open(sys.argv[1])):
    file, standard = one["file"], re.search(r"-std=gnu\+\+(\w+)", one["command"])
    whose = "framework" if "/rmp.dir/" in one["output"] else "game"
    if not standard or (whose == "game" and not re.search(r"/(src/(?!rmp/)|tests/game/)", file)):
        continue
    said[whose].add({"2a": "20", "2b": "23"}.get(standard[1], standard[1]))
print(f"  {said}")
sys.exit(said != {"game": {"23"}, "framework": {"20"}})
PY
in_cpp23 clang
if OUT=$(cmake --preset memory -B "$SCRATCH/no23" 2>&1); then
  printf '%s\n' "$OUT"; ci_fail "a compiler with no std::expected was let by"
fi
grep -q 'has not all of C++23' <<< "$OUT" || {
  printf '%s\n' "$OUT"; ci_fail "it was not said that the compiler has not got C++23"; }
rm -rf src/cpp23.cpp "$SCRATCH/cpp23" "$SCRATCH/no23"
cp "$SCRATCH/cpp20.toml" rmp.toml
git diff --quiet || ci_fail "the game is not as it was"
echo "PASS: a game is built in the C++ it says, or is told why not"

# ---------------------------------------------------------------------------
# A warning is not a mistake: a game whose .toml sets off every one it can is built for release,
# under its own name, and starts. The name was read together with the warnings once, and then
# `rmp build release` built nothing.
ci_stage "A game whose .toml warns, built for release"
"$FRAMEWORK/rmp" new "$SCRATCH/ci_warned" > /dev/null
export SRC_RMP=$PWD/src/rmp  # this game has one, and so has the next; asked before the cd
(
  cd "$SCRATCH/ci_warned"
  python3 - <<'PY'
import re
text = open("rmp.toml", encoding="utf-8").read()
for section, key, value in (("window", "wait", '"sleep"'), ("raylib", "gestures", "false"),
                            ("raylib.formats", "audio", '["wav", "ogg", "flac"]'),
                            ("raylib.batch", "quads", "4096"), ("raylib.shaders", "textures", "12"),
                            ("ci", "gitlab_paid_runners", "true"),
                            ("upx", "enabled", '["linux-riscv64-glibc"]')):
    head, rest = re.split(rf"(?m)^(?=\[{re.escape(section)}\]$)", text, maxsplit=1)
    rest, times = re.subn(rf"(?m)^{key}\s*=.*$", lambda _: f"{key} = {value}", rest, count=1)
    assert times == 1, (section, key)
    text = head + rest
open("rmp.toml", "w", encoding="utf-8").write(text)
PY
  echo 'message(STATUS "a line of the game'"'"'s own")' > game.cmake
  python3 tools/configure.py --print-config > /dev/null 2> "$SCRATCH/warned.txt"
  WARNED=$(grep -c "configure: warning:" "$SCRATCH/warned.txt" || true)
  echo "  its .toml sets off $WARNED warnings"
  if [ "$WARNED" -lt 7 ]; then ci_fail "the .toml that warns set off $WARNED warnings, not 7 or more"; fi
  ./rmp build release
  [ -x build/release/ci_warned ] || ci_fail "rmp build release made no build/release/ci_warned"
  RAY_TEST_MAX_FRAMES=10 xvfb-run -a -s "-screen 0 1280x720x24" build/release/ci_warned \
    < /dev/null > "$SCRATCH/warned.log" 2>&1 || { cat "$SCRATCH/warned.log"; ci_fail "it did not run"; }
  ci_boot_check "$SCRATCH/warned.log"
  # And with nothing changed the next one does nothing: it linked the game again
  # each time, because each configure wrote again a file that everything links.
  for KIND in release debug; do
    if [ "$KIND" = debug ]; then BUILD=(./rmp build); else BUILD=(./rmp build release); fi
    "${BUILD[@]}" > "$SCRATCH/again.log" 2>&1 || { cat "$SCRATCH/again.log"; ci_fail "rmp build, $KIND"; }
    "${BUILD[@]}" > "$SCRATCH/again.log" 2>&1 || { cat "$SCRATCH/again.log"; ci_fail "rmp build, $KIND, again"; }
    grep -q "ninja: no work to do" "$SCRATCH/again.log" \
      || { cat "$SCRATCH/again.log"; ci_fail "a $KIND build with nothing changed built something"; }
    if grep -q "Configuring done" "$SCRATCH/again.log"; then ci_fail "a $KIND build with nothing changed configured again"; fi
    cmake --preset "$KIND" > /dev/null
    cmake --build --preset "$KIND" --target ci_warned > "$SCRATCH/again.log"
    grep -q "ninja: no work to do" "$SCRATCH/again.log" \
      || { cat "$SCRATCH/again.log"; ci_fail "configuring $KIND again made ninja build something"; }
  done
  # game.cmake is the game's, and so is whatever it includes: a change in either is built.
  echo 'include(more.cmake)' >> game.cmake
  for DEFINE in ONE TWO; do
    echo "target_compile_definitions(\${RMP_GAME_TARGET} PRIVATE $DEFINE=1)" >> more.cmake
    ./rmp build > "$SCRATCH/again.log" 2>&1 || { cat "$SCRATCH/again.log"; ci_fail "rmp build, with $DEFINE"; }
    grep -q "Building CXX object CMakeFiles/ci_warned.dir/src/main.cpp" "$SCRATCH/again.log" \
      || { cat "$SCRATCH/again.log"; ci_fail "what game.cmake includes changed, and the game was not built"; }
  done
  # A game whose C is tcc's has the sanitizers it asks for: they were left out, because the
  # program that asks the compiler for them did not link with what tcc writes.
  sed 's/^sanitize *=.*/sanitize = ["address", "undefined"]/' rmp.toml > "$SCRATCH/rmp.toml" && cp "$SCRATCH/rmp.toml" rmp.toml
  cmake --preset debug > "$SCRATCH/again.log" 2>&1 || { cat "$SCRATCH/again.log"; ci_fail "a game with sanitizers did not configure"; }
  grep -q "=== C compiler: .*tcc" "$SCRATCH/again.log" || ci_fail "tcc is not this game's C compiler, so the next line asks nothing"
  grep -q "=== SANITIZERS: address, undefined ===" "$SCRATCH/again.log" \
    || { cat "$SCRATCH/again.log"; ci_fail "a game with tcc went without its sanitizers"; }
)
unset SRC_RMP
rm -rf "$SCRATCH/ci_warned"
echo "PASS: a game whose .toml warns is built and starts"

# ---------------------------------------------------------------------------
# A release made here is the one CI makes: `rmp deploy --local`, whole, with a real git, and
# the binary in the archive held to [linux] glibc, which this image's own glibc is not. In
# the same game `rmp build release` stays this machine's.
ci_stage "rmp deploy --local, and the glibc its binary asks for"
"$FRAMEWORK/rmp" new "$SCRATCH/ci_shipped" > /dev/null
git init -q --bare "$SCRATCH/ci_origin.git"
export SRC_RMP=$PWD/src/rmp  # this game has one, and so has the next; asked before the cd
(
  cd "$SCRATCH/ci_shipped"
  sed -e 's/com\.example\./com.rmptest./' -e 's/^local_targets = .*/local_targets = ["machine"]/' \
    -e 's/^destinations = .*/destinations = ["local"]/' rmp.toml > rmp.toml.new
  mv rmp.toml.new rmp.toml
  export GIT_AUTHOR_NAME=ci GIT_AUTHOR_EMAIL=ci@localhost GIT_COMMITTER_NAME=ci GIT_COMMITTER_EMAIL=ci@localhost
  git add -A && git commit -qm "A game to ship" && git branch -M main
  git remote remove origin 2> /dev/null || true
  git remote add origin "$SCRATCH/ci_origin.git" && git push -qu origin main
  ./rmp deploy 1.0.0 --local < /dev/null
  [ "$(git tag)" = v1.0.0 ] || ci_fail "rmp deploy --local did not tag v1.0.0"
  [ -z "$(git ls-remote --tags origin)" ] || ci_fail "rmp deploy --local pushed its tag"
  cd build/deploy/v1.0.0
  sha256sum -c SHA256SUMS
  python3 -m zipfile -e ./*.zip "$SCRATCH/shipped"
)
SHIPPED=$(find "$SCRATCH/shipped" -type f -name ci_shipped)
[ -n "$SHIPPED" ] || ci_fail "no ci_shipped in the archive rmp deploy --local made"
UNPACKED="$SCRATCH/ci_shipped/build/release-deploy/ci_shipped"
bash tools/glibc_check.sh "$UNPACKED" "$(python3 tools/configure.py --print-glibc)"
chmod +x "$SHIPPED"
(
  cd "$(dirname "$SHIPPED")"
  RAY_TEST_MAX_FRAMES=10 xvfb-run -a -s "-screen 0 1280x720x24" ./ci_shipped \
    < /dev/null > "$SCRATCH/shipped.log" 2>&1 || { cat "$SCRATCH/shipped.log"; ci_fail "it did not run"; }
)
ci_boot_check "$SCRATCH/shipped.log"
unset SRC_RMP
rm -rf "$SCRATCH/ci_shipped" "$SCRATCH/ci_origin.git" "$SCRATCH/shipped"
echo "PASS: a release made here asks for the glibc CI's does, and starts"

# ---------------------------------------------------------------------------
# The game's own tests, both ways. The one rmp new writes builds with the
# game's src/ and passes -- under `rmp test unit` and under the stage of the
# game's own CI that runs it, the game's copy of tools/ci/lint.sh. With
# tests/game/ deleted both have nothing to run and say so, and the lint preset
# still configures.
ci_stage "The game's own tests, with tests/game/ and without"
RAN='^\[doctest\] test cases: *[1-9][0-9]* \| *[1-9][0-9]* passed \| *0 failed'
OUT=$(./rmp test unit 2>&1) || { printf '%s\n' "$OUT"; ci_fail "rmp test unit, in the game"; }
grep -Eq "$RAN" <<< "$OUT" || {
  printf '%s\n' "$OUT"; ci_fail "rmp test unit ran no test of the game"; }
OUT=$(bash tools/ci/lint.sh game_tests 2>&1) || {
  printf '%s\n' "$OUT"; ci_fail "the game's CI failed its own tests"; }
grep -Eq "$RAN" <<< "$OUT" || {
  printf '%s\n' "$OUT"; ci_fail "the game's CI ran no test of the game"; }
echo "  ok    tests/game/ runs, under rmp test unit and in the game's CI"
mv tests/game "$SCRATCH/ci_game_tests"
OUT=$(./rmp test unit 2>&1) || { printf '%s\n' "$OUT"; ci_fail "rmp test unit, with no tests/game/"; }
grep -q 'skip  nothing matches tests/game/' <<< "$OUT" || {
  printf '%s\n' "$OUT"; ci_fail "rmp test unit did not say there was nothing"; }
OUT=$(bash tools/ci/lint.sh game_tests 2>&1) || {
  printf '%s\n' "$OUT"; ci_fail "the game's CI failed with no tests/game/"; }
grep -q 'skip  no tests/game' <<< "$OUT" || {
  printf '%s\n' "$OUT"; ci_fail "the game's CI did not say there was nothing"; }
cmake --preset lint > /dev/null
mv "$SCRATCH/ci_game_tests" tests/game
echo "PASS: a game's tests run when it has them, and nothing asks when it has none"

# ---------------------------------------------------------------------------
# The same game with no comment in it: rmp strip takes them out of the
# framework's part, the .toml and the game's own code, and it configures, builds,
# draws its frame and passes its tests. Then every file is as it was, which git
# says and nothing of rmp's does.
ci_stage "rmp strip, in the game"
BEFORE=$(git status --porcelain)
./rmp strip all src tests/game save
for f in src/rmp/app/app.cpp include/rmp/scene.h rmp.toml; do
  [ -f "thirdparty/rmp/comments/$f.txt" ] || ci_fail "rmp strip all save kept no copy of $f"
done
./rmp test config
OUT=$(./rmp test render 2>&1) || {
  printf '%s\n' "$OUT"; ci_fail "rmp test render, in the game without comments"; }
OUT=$(./rmp test unit 2>&1) || {
  printf '%s\n' "$OUT"; ci_fail "rmp test unit, in the game without comments"; }
grep -Eq "$RAN" <<< "$OUT" || {
  printf '%s\n' "$OUT"; ci_fail "rmp test unit ran no test of the game without comments"; }
./rmp strip all src tests/game back
[ "$(git status --porcelain)" = "$BEFORE" ] || {
  git status --porcelain; ci_fail "rmp strip back left the game another one"; }
echo "PASS: a game without comments is the same game, and they come back"

# ---------------------------------------------------------------------------
# The game's code read for mistakes, as its own CI asks: what rmp new writes
# has none, by either tool, and one planted in it is found by both -- where a
# mistake in the framework's part of the game is nobody's here.
ci_stage "rmp analyze, in the game"
bash tools/ci/lint.sh analyze
mkdir -p src/objects
cat > src/objects/planted.cpp <<'CPP'
#include <raylib.h>
int planted(int asked) {
    int slots[3] = { 1, 2, 3 };
    if (asked == 7) return slots[asked];
    return asked;
}
CPP
cp src/objects/planted.cpp src/rmp/app/planted.cpp
OUT=$(bash tools/ci/lint.sh analyze 2>&1) && {
  printf '%s\n' "$OUT"; ci_fail "rmp analyze passed an index past the end of an array"; }
for said in 'src/objects/planted.cpp:4.*arrayIndexOutOfBounds' \
            'src/objects/planted.cpp:4.*clang-analyzer-' \
            'cppcheck and tidy found something in your code'; do
  grep -q "$said" <<< "$OUT" || {
    printf '%s\n' "$OUT"; ci_fail "rmp analyze did not say: $said"; }
done
if grep -q 'src/rmp/app/planted.cpp' <<< "$OUT"; then
  printf '%s\n' "$OUT"; ci_fail "rmp analyze read the framework's part of the game"
fi
rm -r src/objects src/rmp/app/planted.cpp
echo "PASS: rmp analyze reads the game's code, and nothing else"

# ---------------------------------------------------------------------------
# What a game's author claims, proved, by the command and by the game's CI.
# With nothing claimed the CI goes on, and the command shows a first proof: that
# one, as it is shown, fails over a function with the mistake it is about --
# more armour than the blow has power, and the blow heals -- with the numbers
# that show it, and holds once the mistake is gone.
ci_stage "rmp analyze esbmc, in the game"
OUT=$(bash tools/ci/lint.sh prove 2>&1) || {
  printf '%s\n' "$OUT"; ci_fail "the game's CI failed with nothing to prove"; }
grep -q 'skip  no tests/prove' <<< "$OUT" || {
  printf '%s\n' "$OUT"; ci_fail "the game's CI did not say there was nothing to prove"; }
OUT=$(./rmp analyze esbmc 2>&1) && {
  printf '%s\n' "$OUT"; ci_fail "rmp analyze esbmc passed with nothing to prove"; }
mkdir -p src/objects tests/prove
sed -n '/tests\/prove\/health.cpp/,/^ *}$/p' <<< "$OUT" | sed 's/^          //' > tests/prove/health.cpp
grep -q '^void prove_a_hit_never_heals() {' tests/prove/health.cpp || {
  printf '%s\n' "$OUT"; ci_fail "rmp analyze esbmc showed no first proof"; }
life_after() {
  printf '%s\n' '#include <algorithm>' 'int life_after(int life, int power, int armour) {' \
    "    const int hurt = $1;" '    return std::max(life - hurt, 0);' '}' > src/objects/health.cpp
}
life_after 'power - armour'
OUT=$(bash tools/ci/lint.sh prove 2>&1) && {
  printf '%s\n' "$OUT"; ci_fail "a blow that heals was proved never to"; }
for said in 'never heals \[64 bits.*a hit gives no life (tests/prove/health.cpp:11), with life = .*left = ' \
            'never heals \[32 bits.*a hit gives no life' \
            'not everything in tests/prove/ is proved'; do
  grep -q "$said" <<< "$OUT" || {
    printf '%s\n' "$OUT"; ci_fail "rmp analyze esbmc did not say: $said"; }
done
life_after 'std::max(power - armour, 0)'
bash tools/ci/lint.sh prove
rm -r src/objects tests/prove
echo "PASS: what the game claims is proved, and what is not so is shown"

# ---------------------------------------------------------------------------
# The way out of the framework, followed as documented: the recipe at the top
# of examples/plain_c/src/main.c, read out of that file and run in a copy of
# the game, then the game's own render check -- built, booted, its asset
# found, a frame drawn, a clean exit. The recipe once stopped CMake at "No
# SOURCES given to target: rmp", and nothing ran it.
ci_stage "A game in plain C, made the way examples/plain_c says"
EXAMPLE="$FRAMEWORK/examples/plain_c/src/main.c"
RECIPE=$(sed -n 's|^//     \(rm src/main\.cpp .*\)$|\1|p' "$EXAMPLE")
[ -n "$RECIPE" ] || ci_fail "no recipe at the top of $EXAMPLE"
cp -r "$GAME" "$SCRATCH/ci_game_c"
# Its builds are the other game's: CMake refuses a cache made in another folder.
rm -rf "$SCRATCH/ci_game_c/build"
(
  cd "$SCRATCH/ci_game_c"
  echo "  $RECIPE"
  sh -c "$RECIPE"
  cp "$EXAMPLE" src/
  # The recipe takes tests/game/ with the scenes it tests.
  [ ! -e tests/game ] || ci_fail "the recipe left tests/game/ behind"
  # C is read as C++ is, by the same step of its CI.
  bash tools/ci/lint.sh analyze
  OUT=$(./rmp test render 2>&1) || { printf '%s\n' "$OUT"; ci_fail "rmp test render, in plain C"; }
  printf '%s\n' "$OUT" | tail -5
  # And its release: the example's main() moves into the executable's folder
  # itself, and only when resources/ is there -- so it starts from another
  # folder and from the project folder alike.
  sh tools/shipped_check.sh Ninja "" "$(python3 tools/configure.py --print-name)"
)

# ---------------------------------------------------------------------------
# [ci] on_push writes the push and pull_request triggers of a game's ci.yml
# and the rules of its .gitlab-ci.yml, and nothing else in either. Turned off
# in the game made above: its configure.py rewrites both blocks (outside CI --
# inside, every run only compares), each file is the framework's outside the
# markers, the workflows still lint and --check passes. Then the red, on every
# commit: each of the framework's files put back under that .toml is refused,
# at the line of the .toml that says so.
ci_stage "[ci] on_push = false, in the game"
sed 's/^on_push = true$/on_push = false/' rmp.toml > rmp.toml.new
mv rmp.toml.new rmp.toml
grep -qx 'on_push = false' rmp.toml \
  || ci_fail "the game's .toml has no 'on_push = true' line to turn off"
env -u GITHUB_ACTIONS -u GITLAB_CI python3 tools/configure.py > /dev/null
CHANGED=$(git diff --name-only | tr '\n' ' ')
if [ "$CHANGED" != ".github/workflows/ci.yml .gitlab-ci.yml rmp.toml " ]; then
  ci_fail "on_push = false changed [$CHANGED], not the .toml, ci.yml and .gitlab-ci.yml alone"
fi
BLOCK='/# BEGIN generated by tools\/configure.py from \[ci\] on_push/,/# END generated from \[ci\] on_push/d'
for f in .github/workflows/ci.yml .gitlab-ci.yml; do
  if ! diff <(sed "$BLOCK" "$FRAMEWORK/$f") <(sed "$BLOCK" "$f"); then
    ci_fail "the game's $f differs from the framework's outside the generated block"
  fi
done
if grep -qE '^  pull_request:|^    branches:' .github/workflows/ci.yml; then
  ci_fail "on_push = false left a branch or pull_request trigger in ci.yml"
fi
if grep -qE 'merge_request_event|CI_COMMIT_BRANCH' .gitlab-ci.yml; then
  ci_fail "on_push = false left a branch or merge request rule in .gitlab-ci.yml"
fi
actionlint -color
bash "$FRAMEWORK/tools/workflow_check.sh" "$GAME"
python3 tools/configure.py --check
for f in .github/workflows/ci.yml .gitlab-ci.yml; do
  cp "$FRAMEWORK/$f" "$f"
  if OUT=$(python3 tools/configure.py --check 2>&1); then
    ci_fail "--check passed a $f whose triggers the .toml does not ask for"
  fi
  grep -q 'rmp.toml:[0-9]*: on_push = false' <<< "$OUT" || {
    printf '%s\n' "$OUT"; ci_fail "the refusal of $f does not point at [ci] on_push"; }
  echo "  ok    a $f the .toml does not ask for is refused at its line"
  # Written again from the .toml, so the next file is the only one wrong.
  env -u GITHUB_ACTIONS -u GITLAB_CI python3 tools/configure.py > /dev/null
done
git checkout -- rmp.toml .github/workflows/ci.yml .gitlab-ci.yml
echo "PASS: [ci] on_push writes the triggers, and nothing else"

ci_stage_end
echo "PASS: a game made from this commit passes its own CI (in $GAME)"
