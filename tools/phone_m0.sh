#!/bin/sh
# Installs the app on the phone, runs the speed test from M0 (only in debug builds) and saves the report. Run in Git Bash.
# Usage: tools/phone_m0.sh [seconds]    0 = quick test (default), 600 = with the heat test
set -e
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."
adb="${ADB:-$LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe}"
secs=${1:-0}
app=org.emu386.app
"$adb" install -r app/build/outputs/apk/debug/app-debug.apk
"$adb" shell am force-stop $app
"$adb" logcat -c
"$adb" shell am start -n $app/.SpeedTestActivity --ei seconds "$secs"
limit=$((secs + 90))
while [ $limit -gt 0 ]; do
    "$adb" logcat -d -s EMU386 | grep -qE 'DONE|FAILED' && break
    sleep 3; limit=$((limit - 3))
done
"$adb" logcat -d -v raw -s EMU386 | grep -v '^REPORT'
mkdir -p out
"$adb" exec-out cat /sdcard/Android/data/$app/files/m0-report.json > out/m0-report.json
echo "saved out/m0-report.json ($(wc -c < out/m0-report.json) bytes)"
