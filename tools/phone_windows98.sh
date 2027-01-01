#!/bin/bash
# The M6 check: Windows 98 in the app on the phone. Run in Git Bash, phone unlocked, app installed (debug build). About 5 minutes.
#   tools/phone_windows98.sh IMAGE [TIMES]      IMAGE: folder name in the app, for example windows-98-se. TIMES: starts in a row, 10
# It works with a copy of the image and deletes it at the end. Pictures go to build/phone-w98; look at 05-cpu-z.png.
# The copy goes back to the original disk of the image first, so it doesn't matter what has been done in the image since.
# It must come from images/win98-test, because the disk check at the end needs the original.
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."
adb="${ADB:-$LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe}"
app=org.emu386.app; files=/sdcard/Android/data/$app/files; out=build/phone-w98; rm -rf $out; mkdir -p $out
original=${DISK:-images/win98-test/disk.img}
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
# desktop SECONDS: until the guest has had almost nothing to do for 2 seconds (looks on the phone itself), then it must be the desktop
desktop() {
    time=$(sh "up() { read u r < /proc/uptime; u=\${u%.*}\${u#*.}; }; up; b=\$u; q=0; while [ \$q -lt 5 ]; do up; [ \$((u - b)) -gt ${1}00 ] && exit 1
        s=\$(am broadcast -n $app/.TestReceiver --es do status | sed -n 's/.*busy\":\([0-9]*\),\"guest_ms\":\([0-9]*\).*/\1 \2/p'); set -- \$s
        if [ \"\${2:-0}\" -gt 4000 ] && [ \"\$1\" -lt 12 ]; then q=\$((q + 1)); else q=0; l=\$((u - b)); fi; sleep 0.3; done; echo \$((l / 100)).\$((l / 10 % 10))") || return 1
    shot "$2"; python tests/win98/desktop.py "$out/$2.png"
}
shut_down() { press u; sleep 2.2; shot before-shutdown; sh "input keyevent 66; n=0; while [ \$n -lt 150 ]; do am broadcast -n $app/.TestReceiver --es do status | grep -qF '(not running)' && exit 0; sleep 0.2; n=\$((n + 1)); done; exit 1"; }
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
    desktop 60 start-$n && ok "start $n: desktop after $time s" || { bad "start $n"; break; }
    gaps=$(test_ status | sed 's/.*sound_gaps.*:\([0-9]*\).*/\1/')   # Windows plays its start sound while it still loads the desktop
    [ "$gaps" = 0 ] || bad "start $n: the sound had $gaps gaps"
    shut_down || { bad "shutdown $n"; break; }
done

# --- the session survives the end of the app, in the middle of a word
open_; desktop 60 01-before || bad "start for the session test"
press r; sh "sleep 1.5; input text note"; sleep 0.5; shot 02-half
sh "input keyevent 3; n=0; while [ ! -f $files/images/$vm/state.emu ] && [ \$n -lt 100 ]; do sleep 0.1; n=\$((n + 1)); done; am kill $app; sleep 1"
[ -z "$(sh pidof $app)" ] || sh "am force-stop $app"
start=$(date +%s%N); open_; sh "until am broadcast -n $app/.TestReceiver --es do status | grep -q 'paused.:false'; do sleep 0.05; done"; time=$((($(date +%s%N) - start) / 1000000))
shot 03-back; same 02-half 03-back && ok "the app was ended, the session goes on where it was, after $time ms" || bad "session after a kill"
sh "input text pad; input keyevent 66"; sleep 4; shot 04-notepad; same 03-back 04-notepad && bad "typing after the kill" || ok "the word is finished, Notepad opens"
sh "input keycombination 57 134"; sleep 1.5

# --- CPU-Z from its shortcut on the desktop
press r; sh "sleep 1.5; input text 'c:\\\\windows\\\\desktop\\\\cpu-z.lnk'; input keyevent 66"; sleep 10; shot 05-cpu-z
same 01-before 05-cpu-z && bad "CPU-Z" || ok "CPU-Z has started, now look at $out/05-cpu-z.png"

# --- like a power cut: the app ends while Windows runs. Windows checks its disk and starts
sh "am force-stop $app"; sleep 0.5; open_ "--ez fresh true"; sleep 2
desktop 90 06-after-power-cut && ok "start after a power cut: desktop after $time s" || bad "start after a power cut"
shut_down || bad "the last shutdown"
"$adb" pull $files/images/$vm/changes.emu $out/changes.emu > /dev/null
wsl.exe -d Ubuntu-24.04 -u root -- bash tests/win98/check_disk.sh "${EMU386:-/root/build/emu386/x64/emu386}" $original $out/changes.emu > $out/disk.txt 2>&1 || failed=$((failed + 1))
cat $out/disk.txt   # written directly, WSL would overwrite our own output
test_ delete --es image $vm > /dev/null; sh "rm -rf $files/check"
[ $failed = 0 ] && echo "Windows 98 on the phone: all passed" || { echo "$failed failed, pictures in $out"; exit 1; }
