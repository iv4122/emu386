# For phone_windows.sh and phone_switch.sh, which read this file with "source" in the main folder of the project:
# works with the app on the phone. The PC that is meant has its folder name in vm, its kind in system, and pictures go to out.
export MSYS_NO_PATHCONV=1
adb="${ADB:-$LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe}"
app=org.emu386.app; files=/sdcard/Android/data/$app/files
# Someone may be using the app right now. Installing or stopping it would be a power cut for the PC that is running there
in_use() { "$adb" shell "am broadcast -n $app/.TestReceiver --es do status" 2> /dev/null | grep -q 'paused.:false'; }
in_use && { echo "A PC is running in the app on the phone. Go back to the list there first, which keeps its session."; exit 1; }
# kind IMAGE: looks what is in it. patience: how many seconds its desktop may take. icon1 and icon2: two places on the shortcut of CPU-Z
kind() {
    system=$("$adb" shell "cat $files/images/$1/machine.json" | sed -n 's/.*"system": *"\([^"]*\)".*/\1/p'); accept="keyevent 66"
    case $system in
        win98) name="Windows 98"; patience=60; icon1="112 243"; icon2="115 240";;
        win2000) name="Windows 2000"; patience=180; icon1="112 18"; icon2="115 15";;
        winxp) name="Windows XP"; patience=180; icon1="39 18"; icon2="42 15"; accept="text u";;  # it has a large button "Turn Off"
        *) echo "$1 is not an image with Windows 98, 2000 or XP"; exit 1;;
    esac
}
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
# shut_down: with the Start menu. time: from the last key until the PC is off, in seconds (looks on the phone itself)
shut_down() {
    press u; sleep 2.2; shot before-shutdown
    time=$(sh "up() { read u r < /proc/uptime; u=\${u%.*}\${u#*.}; }; up; b=\$u; input $accept; n=0; while [ \$n -lt $((patience * 5)) ]; do
        am broadcast -n $app/.TestReceiver --es do status | grep -qF '(not running)' && { up; l=\$((u - b)); echo \$((l / 100)).\$((l / 10 % 10)); exit 0; }; sleep 0.1; n=\$((n + 1)); done; exit 1")
}
same() { python - "$out/$1.png" "$out/$2.png" <<'PY'
import sys
from PIL import Image, ImageChops
a, b = (Image.open(f).convert('L') for f in sys.argv[1:])
sys.exit(a.size != b.size or sum(ImageChops.difference(a, b).histogram()[40:]) > 0.005 * a.width * a.height)
PY
}
# copy_of IMAGE: works with a copy, which goes back to the original disk first. Its folder name is in vm then.
# If the user has chosen "touchpad" for this PC, a tap doesn't bring the arrow to the finger. The copy gets the normal way
copy_of() {
    vm=$(test_ duplicate --es image "$1"); case $vm in *-copy*) ;; *) echo "can't copy $1: $vm"; exit 1;; esac
    [ "$(test_ reset --es image $vm)" = ok ] || { echo "can't reset $vm"; exit 1; }
    test_ set --es image $vm --es name touch --es value direct > /dev/null
}
# go_on: opens the PC with its session, instead of the one that runs. time: until it goes on, in ms
go_on() {
    local start=$(date +%s%N); open_
    sh "n=0; until am broadcast -n $app/.TestReceiver --es do running | grep -qF '\"$vm\"'; do n=\$((n + 1)); [ \$n -gt 300 ] && exit 1; sleep 0.05; done"
    time=$((($(date +%s%N) - start) / 1000000))
}
