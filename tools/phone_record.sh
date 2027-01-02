#!/bin/bash
# Does Sound Recorder in the app on the phone record what the microphone hears? Run in Git Bash, phone unlocked, app installed (debug build).
#   tools/phone_record.sh IMAGE...      folder names in the app, for example windows-98-se windows-2000 windows-xp. They need USB. About a minute each
# Nobody listens to the room: the app makes a tone of 700 Hz instead. Works with copies of the images and deletes them at the end.
# First it records with the microphone switched off, which must give silence, then with the tone, and then it plays that.
cd "$(dirname "$0")/.."
source tools/phone_lib.sh
out=build/phone-record; mkdir -p $out
point() { test_ point --ei x $(($1 * 32767 / 799)) --ei y $(($2 * 32767 / 599)) --ei buttons ${3:-0} > /dev/null; }
click() { point $1 $2; point $1 $2 1; point $1 $2; sleep 0.3; }
# wave PICTURE: how high the wave in the recorder's small window is, in pixels. 1 or 2: silence
wave() { python -c "
import sys
from PIL import Image
a = Image.open('$out/$1.png').convert('RGB').crop(($x + 65, $y - 90, $x + 185, $y - 40))
print(max(sum(g > 180 and r < 90 and b < 90 for r, g, b in (a.getpixel((i, j)) for j in range(a.height))) for i in range(a.width)))"; }
sh "logcat -c; mkdir -p $files/check; am start -W -n $app/.MainActivity" > /dev/null
for image in "$@"; do
    kind "$image"; copy_of "$image"
    case $system in win98) x=145 y=241;; win2000) x=123 y=219;; winxp) x=58 y=168;; esac   # the first button of the recorder
    open_ "--ez fresh true"; desktop $patience $system-desktop || { bad "$name does not start"; continue; }
    test_ status | grep -q '"pointer":true' || { bad "$name: this PC has no USB, so the buttons can't be pressed"; sh "input keyevent 4"; sleep 3; test_ delete --es image $vm; continue; }
    press r; sh "sleep 1.5; input text sndrec32; input keyevent 66"; sleep 4
    click $((x + 204)) $y; sleep 1; shot $system-off; click $((x + 153)) $y
    high=$(wave $system-off); [ "$high" -ge 1 ] && [ "$high" -le 2 ] && ok "$name: silence while the microphone is off" || bad "$name: the wave is $high high while the microphone is off"
    test_ status | grep -q '"recording":false' || bad "$name: the app thinks that the PC listens"
    test_ microphone --ei hertz 700 > /dev/null
    click $((x + 204)) $y; sleep 2; shot $system-on
    test_ status | grep -q '"recording":true,"microphone_open":false' && ok "$name: the PC listens, and the phone's own microphone is closed" || bad "$name: $(test_ status)"
    click $((x + 153)) $y; click $x $y; click $((x + 102)) $y; sleep 2.7; shot $system-plays   # the silence comes first, about 2 s
    for p in on plays; do high=$(wave $system-$p); [ "$high" -ge 5 ] && ok "$name: it $([ $p = on ] && echo records || echo plays) the tone, the wave is $high high" || bad "$name: no wave, $high high ($p)"; done
    sleep 1.5; test_ status | grep -q '"recording":false' && ok "$name: it does not listen any more" || bad "$name: it still listens"
    test_ status | sed 's/.*\("sound_gaps[^,]*\).*/\1/'
    sh "input keyevent 4"; for ((n = 0; n < 40; n++)); do test_ status | grep -qF '(not running)' && break; sleep 0.3; done
    [ "$(test_ delete --es image $vm)" = ok ] || bad "$vm could not be deleted"
done
sh "logcat -d -s emu386" | grep "microphone:" && bad "the phone's microphone was opened"
sh "rm -rf $files/check"
[ $failed = 0 ] && echo "recording on the phone: all passed" || { echo "$failed failed, pictures in $out"; exit 1; }
