#!/bin/bash
# What the simulator does with the app our CI built: every runtime of this machine, one iPhone each.
set -u
out=$PWD/out; mkdir -p "$out"
app=$(find "$PWD/app" -name '*.app' -maxdepth 3 -type d | head -1)
id=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$app/Info.plist")
exe=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$app/Info.plist")
{ sw_vers; xcodebuild -version; xcode-select -p; ls -d /Applications/Xcode*; sysctl -n hw.ncpu hw.memsize
  xcrun simctl list runtimes; echo "app $app $id"; lipo -info "$app/$exe"
  /usr/libexec/PlistBuddy -c 'Print :MinimumOSVersion' "$app/Info.plist"; } 2>&1 | tee "$out/machine.txt"
# limit SECONDS COMMAND...: macOS has no timeout
limit() { local n=$1; shift; perl -e 'alarm shift; exec @ARGV or die' "$n" "$@"; }
xcrun simctl list devices available -j | python3 -c '
import json, sys
seen = json.load(sys.stdin)["devices"]
for key in sorted(seen, reverse=True):
    if "iOS" in key:
        phones = [d for d in seen[key] if d["name"].startswith("iPhone")]
        if phones: print(key.split(".")[-1], phones[0]["udid"], phones[0]["name"].replace(" ", "_"))' > "$out/devices.txt"
cat "$out/devices.txt"
while read -r runtime udid name; do
  echo "::group::$runtime $name"
  t=$SECONDS
  xcrun simctl boot "$udid"; echo "boot: $?"
  limit 480 xcrun simctl bootstatus "$udid" -b 2>&1 | tail -5; echo "bootstatus: ${PIPESTATUS[0]} after $((SECONDS - t)) s"
  xcrun simctl list devices | grep "$udid"
  for try in 1 2 3; do
    limit 120 xcrun simctl install "$udid" "$app"; r=$?; echo "install, try $try: $r after $((SECONDS - t)) s"
    [ $r = 0 ] && break; sleep 20
  done
  if [ $r = 0 ]; then
    SIMCTL_CHILD_RAY_TEST_MAX_FRAMES=60 limit 120 xcrun simctl launch --console-pty "$udid" "$id" > "$out/$runtime.log" 2>&1 < /dev/null
    echo "launch: $? after $((SECONDS - t)) s"
    tail -60 "$out/$runtime.log"
    limit 60 xcrun simctl launch "$udid" "$id" < /dev/null; sleep 12
    limit 60 xcrun simctl io "$udid" screenshot "$out/$runtime.png"
  fi
  limit 60 xcrun simctl spawn "$udid" log show --last 3m --style compact --predicate "process == \"$exe\"" 2>/dev/null | tail -200 > "$out/$runtime.system.log"
  xcrun simctl shutdown "$udid"
  echo "::endgroup::"
done < "$out/devices.txt" 2>&1 | tee "$out/all.log"
cp ~/Library/Logs/DiagnosticReports/*.ips "$out/" 2>/dev/null
ls -la "$out"
