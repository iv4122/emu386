#!/bin/bash
# The check of Windows 98 or 2000 in the app on the phone. Run in Git Bash, phone unlocked, app installed (debug build). About 5 minutes.
#   tools/phone_windows.sh IMAGE [TIMES]      IMAGE: folder name in the app, for example windows-98-se. TIMES: starts in a row, 10
# It turns the screen of the phone once, and puts the setting for that back. It works with a copy of the image and deletes it at the end. Pictures go to build/phone-win98 or -win2000; look at 05-cpu-z.png.
# The copy goes back to the original disk of the image first, so it doesn't matter what has been done in the image since.
# It must come from images/win98-ready or win2000-ready (or DISK=...), because the disk check at the end needs the original.
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."
adb="${ADB:-$LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe}"
app=org.emu386.app; files=/sdcard/Android/data/$app/files
system=$("$adb" shell "cat $files/images/$1/machine.json" | sed -n 's/.*"system": *"\([^"]*\)".*/\1/p')
case $system in
    win98) name="Windows 98"; patience=60; icon1="112 243"; icon2="115 240";;
    win2000) name="Windows 2000"; patience=180; icon1="112 18"; icon2="115 15";;
    *) echo "$1 is not an image with Windows 98 or 2000"; exit 1;;
esac
out=build/phone-$system; rm -rf $out; mkdir -p $out
original=${DISK:-images/$system-ready/disk.img}
# Someone may be using the app right now. Installing or stopping it would be a power cut for the PC that is running there
in_use() { "$adb" shell "am broadcast -n $app/.TestReceiver --es do status" 2> /dev/null | grep -q 'paused.:false'; }
in_use && { echo "A PC is running in the app on the phone. Go back to the list there first, which keeps its session."; exit 1; }
failed=0
ok() { echo "ok    $1"; }
bad() { echo "FAIL  $1"; failed=$((failed + 1)); "$adb" exec-out screencap -p > "$out/fail-$failed.png"; }
sh() { "$adb" shell "$@"; }
test_() { sh "am broadcast -n $app/.TestReceiver --es do $*" | sed -n '/data=/,$p' | sed 's/^.*data="//; $s/"$//'; }
open_() { sh "am start -W -f 0x04000000 -n $app/.MainActivity --es open $vm $1" > /dev/null; }
shot() { test_ shot --es file $files/check/now.png > /dev/null; "$adb" exec-out cat $files/check/now.png > "$out/$1.png"; }
press() { sh "input keycombination 113 111; sleep 1.2; input text $1"; }   # Ctrl+Esc opens the Start menu, then a letter in it
# desktop SECONDS PICTURE: until the guest has had almost nothing to do for 2 seconds (looks on the phone itself), then it must be the desktop.
# Windows 2000 is quiet for a moment while somebody signs in, too. Then it goes on waiting
desktop() {
    local from=$(sh 'read u r < /proc/uptime; echo ${u%.*}${u#*.}') why
    while quiet $1 $from && shot "$2"; do
        why=$(python tests/win98/desktop.py "$out/$2.png") && return 0
        [ $system = win98 ] && break
    done
    echo "$why"; return 1
}
quiet() {
    time=$(sh "up() { read u r < /proc/uptime; u=\${u%.*}\${u#*.}; }; b=$2; up; l=\$((u - b)); q=0; while [ \$q -lt 5 ]; do up; [ \$((u - b)) -gt ${1}00 ] && exit 1
        s=\$(am broadcast -n $app/.TestReceiver --es do status | sed -n 's/.*busy\":\([0-9]*\),\"guest_ms\":\([0-9]*\).*/\1 \2/p'); set -- \$s
        if [ \"\${2:-0}\" -gt 4000 ] && [ \"\$1\" -lt 12 ]; then q=\$((q + 1)); else q=0; l=\$((u - b)); fi; sleep 0.3; done; echo \$((l / 100)).\$((l / 10 % 10))")
}
shut_down() { press u; sleep 2.2; shot before-shutdown; sh "input keyevent 66; n=0; while [ \$n -lt $((patience * 5 / 2)) ]; do am broadcast -n $app/.TestReceiver --es do status | grep -qF '(not running)' && exit 0; sleep 0.2; n=\$((n + 1)); done; exit 1"; }
same() { python - "$out/$1.png" "$out/$2.png" <<'PY'
import sys
from PIL import Image, ImageChops
a, b = (Image.open(f).convert('L') for f in sys.argv[1:])
sys.exit(a.size != b.size or sum(ImageChops.difference(a, b).histogram()[40:]) > 0.005 * a.width * a.height)
PY
}

# Going back to the original disk would leave an empty one if Windows was installed in the app
[ "$(sh "du -k $files/images/$1/disk.img" | cut -f1)" -gt 10000 ] || { echo "$1 was installed in the app, this test needs an image that was made on the PC"; exit 1; }
sh "am force-stop $app; mkdir -p $files/check; am start -W -n $app/.MainActivity" > /dev/null
vm=$(test_ duplicate --es image "$1"); case $vm in *-copy*) ;; *) echo "can't copy $1: $vm"; exit 1;; esac
[ "$(test_ reset --es image $vm)" = ok ] || { echo "can't reset $vm"; exit 1; }

for ((n = 1; n <= ${2:-10}; n++)); do
    open_ "--ez fresh true"
    desktop $patience start-$n && ok "start $n: desktop after $time s" || { bad "start $n"; break; }
    gaps=$(test_ status | sed 's/.*sound_gaps.*:\([0-9]*\).*/\1/')   # Windows plays its start sound while it still loads the desktop
    [ "$gaps" = 0 ] || bad "start $n: the sound had $gaps gaps"
    shut_down || { bad "shutdown $n"; break; }
done

# --- the session survives the end of the app, in the middle of a word
open_; desktop $patience 01-before || bad "start for the session test"
press r; sh "sleep 1.5; input text note"; sleep 0.5; shot 02-half
sh "input keyevent 3; n=0; while [ ! -f $files/images/$vm/state.emu ] && [ \$n -lt 100 ]; do sleep 0.1; n=\$((n + 1)); done; am kill $app; sleep 1"
[ -z "$(sh pidof $app)" ] || sh "am force-stop $app"
start=$(date +%s%N); open_; sh "until am broadcast -n $app/.TestReceiver --es do status | grep -q 'paused.:false'; do sleep 0.05; done"; time=$((($(date +%s%N) - start) / 1000000))
shot 03-back; same 02-half 03-back && ok "the app was ended, the session goes on where it was, after $time ms" || bad "session after a kill"
sh "input text pad; input keyevent 66"; sleep 4; shot 04-notepad; same 03-back 04-notepad && bad "typing after the kill" || ok "the word is finished, Notepad opens"
sh "input keycombination 57 134"; sleep 1.5

# --- the pointer is where the finger is: taps the glass and looks for the arrow in the picture of the PC
width=$(python -c "from PIL import Image; print(Image.open('$out/01-before.png').width)"); height=$((width * 3 / 4))
# finger X Y: this pixel of the PC's screen as a place on the glass. The picture is in the middle of the view
finger() { python -c "
l, t, r, b, x, y = map(int, '$left $top $right $bottom $1 $2'.split()); w = min(r - l, (b - t) * 4 / 3); h = w * 3 / 4
print(round((l + r - w) / 2 + (x + .5) * w / $width), round((t + b - h) / 2 + (y + .5) * h / $height))"; }
arrow_check() {  # arrow_check HOW
    sleep 1.5; read -r left top right bottom < <(sh "uiautomator dump $files/check/ui.xml > /dev/null; cat $files/check/ui.xml" | grep -o 'class="android.view.SurfaceView"[^>]*' | sed 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/' | head -1)
    sh "input tap $(finger $((width - 10)) $((height - 10)))"; sleep 1; shot arrow-away
    local wrong=0
    for place in "300 60" "333 431" "401 300" "478 97" "512 420" "566 222" "603 438" "615 45" "540 333" "$((width - 56)) $((height - 120))"; do
        sh "input tap $(finger $place)"; sleep 0.5; shot arrow
        python - $out/arrow-away.png $out/arrow.png $place <<'PY' || wrong=$((wrong + 1))
import sys
from PIL import Image, ImageChops
a, b = (Image.open(f).convert('RGB') for f in sys.argv[1:3])
a, b = (i.crop((250, 0, i.width, i.height - 35)) for i in (a, b))  # without the icons and the taskbar
x, y = map(int, sys.argv[3:])
box = ImageChops.difference(a, b).getbbox()
found = box and (box[0] + 250, box[1])
if not found or abs(found[0] - x) > 1 or abs(found[1] - y) > 1: sys.exit(f'finger at {x}, {y}, arrow at {found}')
PY
    done
    [ $wrong = 0 ] && ok "the arrow is where the finger is, at all 10 places, $1" || bad "the arrow was wrong at $wrong of 10 places, $1"
}
if test_ status | grep -q '"pointer":true'; then
    turning=$(sh "settings get system accelerometer_rotation; settings get system user_rotation" | tr -d '\r' | tr '\n' ' ')
    sh "settings put system accelerometer_rotation 0; settings put system user_rotation 1"; arrow_check "phone on its side"; "$adb" exec-out screencap -p > $out/side.png
    sh "settings put system user_rotation 0"; arrow_check "phone upright"
    test_ fingers --ei x 400 --ei y 300 --ei dy -12 --ei steps 12 > /dev/null   # two fingers turn the wheel. A click must still work after that
    sh "input tap $(finger $icon1); input tap $(finger $icon2)"; sleep 10   # CPU-Z, with two taps that don't hit the same place
    sh "settings put system user_rotation ${turning#* }; settings put system accelerometer_rotation ${turning%% *}"; echo "turning the screen: as before ($turning)"
else
    press r; sh "sleep 1.5; input text 'c:\\\\windows\\\\desktop\\\\cpu-z.lnk'; input keyevent 66"; sleep 10
fi
# --- CPU-Z from its shortcut on the desktop
shot 05-cpu-z
python tests/win98/desktop.py $out/05-cpu-z.png cpu-z && ok "CPU-Z has started, now look at $out/05-cpu-z.png" || bad "CPU-Z"

# --- like a power cut: the app ends while Windows runs. Windows checks its disk and starts
sh "am force-stop $app"; sleep 0.5; open_ "--ez fresh true"; sleep 2
desktop $((patience + 30)) 06-after-power-cut && ok "start after a power cut: desktop after $time s" || bad "start after a power cut"
shut_down || bad "the last shutdown"
"$adb" pull $files/images/$vm/changes.emu $out/changes.emu > /dev/null
wsl.exe -d Ubuntu-24.04 -u root -- bash tests/$system/check_disk.sh "${EMU386:-/root/build/emu386/x64/emu386}" $original $out/changes.emu > $out/disk.txt 2>&1 || failed=$((failed + 1))
cat $out/disk.txt   # written directly, WSL would overwrite our own output
test_ delete --es image $vm > /dev/null; sh "rm -rf $files/check"
[ $failed = 0 ] && echo "$name on the phone: all passed" || { echo "$failed failed, pictures in $out"; exit 1; }
