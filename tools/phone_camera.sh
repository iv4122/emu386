#!/bin/bash
# Does Windows XP in the app on the phone show what the camera sees, and how fast? Run in Git Bash, phone unlocked, app installed (debug build).
#   tools/phone_camera.sh IMAGE      folder name in the app, for example windows-xp. About four minutes
# The phone's camera stays closed: the app makes a picture with a moving square instead. Works with a copy of the image and deletes it at the end.
cd "$(dirname "$0")/.."
source tools/phone_lib.sh
out=build/phone-camera; mkdir -p $out
point() { test_ point --ei x $(($1 * 32767 / 799)) --ei y $(($2 * 32767 / 599)) --ei buttons ${3:-0} > /dev/null; }
click() { point $1 $2; point $1 $2 1; point $1 $2; sleep 0.3; }
double() { point $1 $2; for n in 1 2; do point $1 $2 1; point $1 $2; done; }
number() { sed 's/.*"'$1'":\([0-9a-z]*\).*/\1/' <<< "$now"; }
# wanted true|false WHAT: the PC wants pictures, or not
wanted() { for ((n = 0; n < 40; n++)); do now=$(test_ status); [ "$(number camera_wanted)" = $1 ] && { ok "$2"; return; }; sleep 0.3; done; bad "$2: $now"; }
# speed WHAT LEAST: how many pictures come in a second of the PC's time
speed() {
    sleep 2; now=$(test_ status); local p=$(number pictures) ms=$(number guest_ms); sleep 10; now=$(test_ status)
    local tenths=$((($(number pictures) - p) * 10000 / ($(number guest_ms) - ms)))
    [ $tenths -ge $(($2 * 10)) ] && ok "$1: $((tenths / 10)).$((tenths % 10)) pictures a second, the PC's processor $(number busy)% busy" || bad "$1: only $((tenths / 10)).$((tenths % 10)) pictures a second"
}
# film LEFT TOP WIDTH HEIGHT: two pictures of the screen, one second apart, show the colors of the test picture there, and the square has moved
film() {
    shot film-1; sleep 1; shot film-2
    python - $out/film-1.png $out/film-2.png "$@" <<'PY' && ok "Windows shows the picture, and it moves" || bad "the picture on the screen"
import sys
from PIL import Image
x0, y0, w, h = map(int, sys.argv[3:7])
places = []
for f in sys.argv[1:3]:
    i = Image.open(f).convert('RGB')
    at = lambda x, y: i.getpixel((int(x0 + x * w), int(y0 + y * h)))
    left, right, low = at(.03, .05), at(.97, .05), at(.97, .95)
    if not (left[1] > left[0] + 40 and left[1] > left[2] + 40 and min(right[1:]) > right[0] + 60 and min(low[0], low[2]) > low[1] + 60): sys.exit(f'colors: {left} {right} {low}')
    places.append([x for x in range(100) if sum(at(x / 100, .5)) > sum(at(x / 100, .25)) + 60])
print('      the square:', *(f'{p[0]} to {p[-1]}' if p else 'not there' for p in places))
sys.exit(not places[0] or not places[1] or places[0] == places[1])
PY
}
computer() { press r; sh "sleep 1.5; input text '::{20D04FE0-3AEA-1069-A2D8-08002B30309D}'; sleep 0.5; input keyevent 66; sleep 6"; }   # opens My Computer
sh "logcat -c; mkdir -p $files/check; am start -W -n $app/.MainActivity" > /dev/null
kind "$1"; [ $system = winxp ] || { echo "only Windows XP has a driver for the camera"; exit 1; }
copy_of "$1"; open_ "--ez fresh true"; desktop $patience desktop || { bad "$name does not start"; exit 1; }
now=$(test_ status); [ "$(number pointer)" = true ] || { echo "This PC has no USB."; exit 1; }
[ "$(number camera_wanted) $(number pictures)" = "false 0" ] && ok "no camera at first" || bad "camera at the start: $now"

from=$(sh 'read u r < /proc/uptime; echo ${u%.*}${u#*.}'); test_ camera > /dev/null; sleep 8   # a moment passes before Windows begins
quiet 300 $from && ok "Windows installs its driver, ready after $time s" || bad "the driver"
computer; shot computer; double 317 467; wanted true "a program in the PC opens the camera"
speed "320x240, JPEG" 15; film 345 157 320 239
python tools/phone_shot.py ../../$out/app > /dev/null
sh "input keyevent 3"; wanted false "the app is left: nobody wants pictures"
open_; wanted true "and it goes on when the app is back"; film 345 157 320 239
sh "input keycombination 57 134"; wanted false "the window is closed: nobody wants pictures"

# Windows Movie Maker can choose the size: 640x480
press r; sh "sleep 1.5; input text moviemk; input keyevent 66; sleep 9; input keyevent 66; sleep 6; input keycombination 113 46; sleep 7; input keycombination 57 31; sleep 2; input keycombination 57 50; sleep 4"
click 402 421; sh "input keyevent 20; sleep 0.5; input keyevent 66; sleep 1"; shot size; click 397 466; sleep 2; click 550 375; sleep 1
sh "input keycombination 57 42; sleep 4; input keycombination 57 42; sleep 14; input keycombination 57 42; sleep 8"
wanted true "Movie Maker shows the camera"; speed "640x480, JPEG" 15; film 417 167 240 180

test_ camera --ez on false > /dev/null; wanted false "the camera is pulled out"; sleep 5
sh "input keyevent 111; sleep 2; input keyevent 111; sleep 2"; shot after; computer; shot computer-after
same computer computer-after && bad "the camera is still in My Computer" || ok "the PC goes on without it"
sh "input keyevent 4"; for ((n = 0; n < 40; n++)); do test_ status | grep -qF '(not running)' && break; sleep 0.3; done
[ "$(test_ delete --es image $vm)" = ok ] || bad "$vm could not be deleted"
test_ camera --ei speed 0 > /dev/null   # the real one from now on
sh "logcat -d -s emu386" | grep "camera:" && bad "the phone's camera was opened"
sh "logcat -d" | grep -E "FATAL EXCEPTION|E AndroidRuntime|F DEBUG" | grep -v uiautomator | head -5 | grep . && bad "the app has crashed"
sh "rm -rf $files/check"
[ $failed = 0 ] && echo "camera on the phone: all passed" || { echo "$failed failed, pictures in $out"; exit 1; }
