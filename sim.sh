#!/bin/bash
# Why the simulator says "Missing bundle ID" of our app: the folder's name, or something else.
set -u
out=$PWD/out; mkdir -p "$out"
src=$(find "$PWD/app" -name '*.app' -maxdepth 3 -type d | head -1)
id=com.example.raytest
limit() { local n=$1; shift; perl -e 'alarm shift; exec @ARGV or die' "$n" "$@"; }
says() { osascript -l JavaScript -e "ObjC.import('Foundation'); var b = \$.NSBundle.bundleWithPath('$1'); 'NSBundle: ' + ObjC.unwrap(b.bundleIdentifier) + ' | resources at ' + ObjC.unwrap(b.resourcePath)"; }
sw_vers; xcodebuild -version
# A: as our CI made it. B: the same, its folder under another name of the same length, in the binary too.
mkdir -p t/A t/B; ditto "$src" t/A/ray_test.app; ditto "$src" t/B/ray_test.app
mv t/B/ray_test.app/resources t/B/ray_test.app/rmp_files_ && mv t/B/ray_test.app/rmp_files_ t/B/ray_test.app/rmp_files
python3 - <<'PY'
from pathlib import Path
for f in Path('t/B/ray_test.app').iterdir():
    if f.is_file() and f.name.startswith('ray_test'):
        b = f.read_bytes(); n = b.count(b'resources/'); print(f.name, 'names resources/', n, 'times')
        f.write_bytes(b.replace(b'resources/', b'rmp_files/'))
PY
# An Intel Mac's simulator is no arm64, which the app asks for: taken out of both, there.
if [ "$(uname -m)" = x86_64 ]; then
  for k in A B; do /usr/libexec/PlistBuddy -c 'Delete :UIRequiredDeviceCapabilities' "t/$k/ray_test.app/Info.plist" && echo "$k: no device capabilities asked for (Intel)"; done
fi
for f in t/B/ray_test.app/ray_test.debug.dylib t/B/ray_test.app/__preview.dylib t/B/ray_test.app/ray_test; do [ -f "$f" ] && codesign -f -s - "$f"; done
for k in A B; do echo "== $k"; says "$PWD/t/$k/ray_test.app"; codesign -dv "t/$k/ray_test.app" 2>&1 | head -4; done
udid=$(xcrun simctl list devices available -j | python3 -c '
import json, sys
seen = json.load(sys.stdin)["devices"]
for key in sorted(seen, reverse=True):
    if "iOS" in key:
        for d in seen[key]:
            if d["name"].startswith("iPhone"): print(d["udid"], key.split(".")[-1], d["name"].replace(" ", "_")); sys.exit()')
echo "$udid"; udid=${udid%% *}
t=$SECONDS; xcrun simctl boot "$udid"; limit 480 xcrun simctl bootstatus "$udid" -b | tail -3; echo "booted after $((SECONDS - t)) s"
for k in A B; do
  echo "== $k"
  limit 150 xcrun simctl install "$udid" "t/$k/ray_test.app"; r=$?; echo "install $k: $r after $((SECONDS - t)) s"
  [ $r = 0 ] || continue
  SIMCTL_CHILD_RAY_TEST_MAX_FRAMES=60 limit 150 xcrun simctl launch --console-pty "$udid" "$id" > "$out/$k.log" 2>&1 < /dev/null
  echo "launch $k: $? after $((SECONDS - t)) s"; tr -d '\r' < "$out/$k.log" | tail -70
  limit 60 xcrun simctl launch "$udid" "$id" < /dev/null; sleep 15
  limit 60 xcrun simctl io "$udid" screenshot "$out/$k.png"
  limit 60 xcrun simctl terminate "$udid" "$id"
done
cp ~/Library/Logs/DiagnosticReports/*.ips "$out/" 2>/dev/null; ls -la "$out"
