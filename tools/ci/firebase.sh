#!/usr/bin/env bash
# The Android build started on a device in Firebase Test Lab: GitHub's job
# alone, with gcloud as the runner has it.
#
#   rmp ci firebase check          whether this run can reach Test Lab: the
#                                  project (PROJECT) and the service account
#                                  (SA). Without them it says what is missing,
#                                  as a warning, and the output ok=false skips
#                                  the rest: a game nobody signed up to Test
#                                  Lab for is not red over it.
#   rmp ci firebase run APK_DIR    Robo on DEVICE with the debug APK in APK_DIR,
#                                  its results in RESULTS_DIR of Test Lab's
#                                  bucket (or BUCKET, when there is one).
#                                  SA_JSON is the service account's JSON.
#
# `run` looks at what came back, for Test Lab passes any game that does not
# close: tools/testlab_report.py reads the game's log and its pictures, and
# leaves them in build/ci/android/, with a report.html that says it all.
#
# And a phone is lent: a day has so many runs, models are retired. When Test
# Lab gives NO result on DEVICE, the game is started on a virtual device
# instead, and the report says so. A game that closed there, or lost its files,
# is a result, and it is never asked again somewhere else.
#
# So the job ends in one of four ways, and says which on the run's page:
#
#   passed          the game, on the phone or on the virtual device
#   failed          the game: red. gcloud ends with 10, or the report found it
#   NOT TESTED      the day's runs are used up, on phones and on virtual ones.
#                   A warning, and green: nothing is known of the game, and
#                   nothing is wrong with it. The next merge asks again
#   no result       Test Lab, the project or the network: red, and it says that
#                   it is not the game

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
ci_trap

usage() {
  echo "usage: rmp ci firebase check | run APK_DIR"
  exit 2
}

check() {
  local missing=""
  ci_stage "Check configuration"
  [ -n "${PROJECT:-}" ] || missing="$missing [deploy.firebase] project_id"
  [ -n "${SA:-}" ] || missing="$missing secrets.GCP_SA_KEY"
  if [ -n "$missing" ]; then
    ci_warning "Firebase Test Lab" "not configured; missing:$missing -- skipping. See TECHNICAL.md."
    ci_output ok false
  else
    ci_output ok true
  fi
}

# What is used when DEVICE says nothing: a Galaxy S25, the default of
# [deploy.firebase] device. And what is used when a phone gives no result.
PHONE=model=pa1q,version=36,locale=en,orientation=portrait
VIRTUAL=model=MediumPhone.arm,version=33,locale=en,orientation=portrait

# start APK DEVICE RESULTS_DIR: Robo there. What gcloud ended with is RC, and
# what it said is in $CI_DIR/testlab.log.
start() {
  local bucket_arg=()
  if [ -n "${BUCKET:-}" ]; then bucket_arg=(--results-bucket="$BUCKET"); fi
  echo "device: $2"
  RC=0
  # --type robo explores the app with no test code. In a game it finds nothing
  # to press, and taps here and there.
  gcloud firebase test android run \
    --type robo \
    --app "$1" \
    --device "$2" \
    --timeout 5m \
    --results-dir "$3" \
    ${bucket_arg[@]+"${bucket_arg[@]}"} \
    --format json 2>&1 > "$CI_DIR/testlab.json" | tee "$CI_DIR/testlab.log" || RC=${PIPESTATUS[0]}
}

# spent: whether the device gave no result because the project has no runs left
# today. Test Lab refuses the matrix before it starts, gcloud ends with 1, and
# the reason is one of the API's own words, TEST_QUOTA_EXCEEDED, or gcloud's
# sentence for it. An HTTP 429 is the same said by Google's front door. What the
# game said is not in this log, so none of it is the game's.
spent() {
  [ "$RC" -ne 0 ] && [ "$RC" -ne 10 ] \
    && grep -qE 'TEST_QUOTA_EXCEEDED|Not enough test quota|RESOURCE_EXHAUSTED|HTTPError 429|[Qq]uota exceeded' "$CI_DIR/testlab.log"
}

# The device as a person says it: "Samsung Galaxy S25, API 36, a real phone".
name_of() {
  local model=${1#*model=} version=${1#*version=}
  model=${model%%,*} version=${version%%,*}
  gcloud firebase test android models describe "$model" --format json 2> /dev/null \
    | python3 -c '
import json, sys
try:
    m = json.load(sys.stdin)
    name = m.get("name", sys.argv[1])
    brand = m.get("brand", "")
    brand = brand if brand[:1].isupper() else brand.capitalize()
    brand = "" if brand.lower() in ("", "generic", *name.lower().split()[:1]) else brand + " "
    kind = "a real phone" if m.get("form") == "PHYSICAL" else "a virtual device"
    print(f"{brand}{name}, API {sys.argv[2]}, {kind}")
except ValueError:
    print(f"{sys.argv[1]}, API {sys.argv[2]}")' "$model" "$version"
}

# collect RESULTS_DIR: that device's folder of the bucket, in $CI_DIR/testlab/.
# The bucket is Test Lab's own unless there is one, and gcloud says which.
collect() {
  local bucket=${BUCKET:-}
  [ -n "$bucket" ] || bucket=$(sed -n 's,.*storage/browser/\([^/]*\)/.*,\1,p' "$CI_DIR/testlab.log" | sed -n 1p)
  rm -rf "$CI_DIR/testlab" && mkdir -p "$CI_DIR/testlab"
  [ -n "$bucket" ] || return 1
  gsutil -q -m cp -r "gs://$bucket/$1/*" "$CI_DIR/testlab/" || return 1
  [ -n "$(find "$CI_DIR/testlab" -name logcat)" ]
}

run() {
  local dir=${1:-} app sa_file note="" crashed=()
  [ -n "$dir" ] || usage
  [ -n "${PROJECT:-}" ] || ci_fail "PROJECT is not set: \`rmp ci firebase check\` says what is missing"
  [ -n "${SA_JSON:-}" ] || ci_fail "SA_JSON is not set: the service account's JSON"
  [ -n "${RESULTS_DIR:-}" ] || ci_fail "RESULTS_DIR is not set: where Test Lab writes this run's results"
  local device=${DEVICE:-$PHONE} results=$RESULTS_DIR

  ci_stage "Robo test in Firebase Test Lab"
  # The DEBUG apk only. Robo crawls the UI and will happily tap an ad;
  # the debug build type in raymob/app/build.gradle shows Google's official
  # test ad units whatever ids the .toml carries, so those taps are harmless. A
  # release build here would generate invalid traffic against the game's real
  # ad units.
  app=$(find "$dir" -name '*.apk' | sed -n 1p)
  [ -n "$app" ] || ci_fail "no APK in $dir"
  case "$app" in
    *debug*) ;;
    *) ci_fail "refusing to run Test Lab on a non-debug APK ($app)" ;;
  esac
  echo "app: $app"

  # Through a file with a private umask, never an argument: arguments are in
  # the runner's process list.
  sa_file=$(umask 077 && mktemp)
  # shellcheck disable=SC2064  # the name is known now, and the trap must keep it
  trap "code=\$?; rm -f '$sa_file'; ci_finish \$code" EXIT
  (umask 077 && printf '%s' "$SA_JSON" > "$sa_file")
  gcloud auth activate-service-account --key-file="$sa_file"
  gcloud config set project "$PROJECT"

  mkdir -p "$CI_DIR"
  start "$app" "$device" "$results"
  # 0 is a game that did not close and 10 one that did. Any other is Test Lab,
  # the project or the network, and says nothing of the game.
  if [ "$RC" -ne 0 ] && [ "$RC" -ne 10 ] && [ "${device%%,*}" != "${VIRTUAL%%,*}" ]; then
    if spent; then
      note="Not on a real phone: today's runs on phones are used up."
    else
      note="Not on the phone that was asked for, ${device%%,*}: Test Lab gave no result there (gcloud exited $RC)."
    fi
    ci_warning "Firebase Test Lab" "$note The game is started on a virtual device instead. $(grep -m 1 '^ERROR' "$CI_DIR/testlab.log" || true)"
    device=$VIRTUAL results=$RESULTS_DIR-virtual
    start "$app" "$device" "$results"
  fi
  if spent; then
    ci_warning "Firebase Test Lab: NOT TESTED" "${note:+$note }Today's runs on virtual devices are used up. This is Test Lab's limit and not a mistake of the game's: nothing is known of it on Android until a later run. Google gives a project with no billing 5 runs a day on phones and 10 on virtual devices."
    return 0
  fi
  case "$RC" in
    0) ;;
    10) crashed=(--crashed) ;;
    *) ci_fail "no result, and it is not the game: Test Lab, the project or the network did not let it start, and says why above (gcloud exited $RC)" ;;
  esac

  ci_stage "What the device showed"
  collect "$results" || ci_fail "the game ran, and its log and its pictures could not be brought from Test Lab's bucket"
  local logcat code=0
  logcat=$(find "$CI_DIR/testlab" -name logcat | sed -n 1p)
  python3 tools/testlab_report.py "$(dirname "$logcat")" "$CI_DIR/android" --device "$(name_of "$device")" \
    --note "$note" ${crashed[@]+"${crashed[@]}"} > "$CI_DIR/android.md" || code=$?
  [ "$code" -le 1 ] || ci_fail "tools/testlab_report.py could not read what the device left (it exited $code)"
  cat "$CI_DIR/android.md"
  ci_summary "$(cat "$CI_DIR/android.md")"
  [ "$code" -eq 0 ] || ci_fail "$(sed -n 's/^- \*\*\(.*\)\*\*$/\1/p' "$CI_DIR/android.md" | paste -sd ';')"
}

case "${1:-}" in
  check) check ;;
  run) shift; run "$@" ;;
  *) usage ;;
esac
