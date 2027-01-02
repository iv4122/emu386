#!/bin/bash
# The M3 check: does the app on the phone do what it should? Run in Git Bash, phone unlocked. About two minutes.
# Usage: tools/phone_app.sh [no-install]
# It works with its own images, called test-..., and deletes them at the end. Other images in the app are not touched.
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."
adb="${ADB:-$LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe}"
app=org.emu386.app; files=/sdcard/Android/data/$app/files; out=build/phone-app; mkdir -p $out
# Someone may be using the app right now. Installing or stopping it would be a power cut for the PC that is running there
in_use() { "$adb" shell "am broadcast -n $app/.TestReceiver --es do status" 2> /dev/null | grep -q 'paused.:false'; }
in_use && { echo "A PC is running in the app on the phone. Go back to the list there first, which keeps its session."; exit 1; }
failed=0
ok() { echo "ok    $1"; }
bad() { echo "FAIL  $1"; failed=$((failed + 1)); "$adb" exec-out screencap -p > "$out/fail-$failed.png"; }
check() { if [ "$1" = "$2" ]; then ok "$3"; else bad "$3: '$1' instead of '$2'"; fi; }
sh() { "$adb" shell "$@"; }
test_() { sh "am broadcast -n $app/.TestReceiver --es do $*" | sed -n '/data=/,$p' | sed 's/^.*data="//; $s/"$//'; }
wslpath_() { echo "/mnt/$(cygpath -m "$PWD/$1" | sed 's/^\(.\):/\L\1/')"; }
# wait_for SECONDS TEXT: until this is on the PC's screen (looks on the phone itself, which is faster)
wait_for() { sh "n=0; while [ \$n -lt $(($1 * 5)) ]; do am broadcast -n $app/.TestReceiver --es do text | grep -qF '$2' && exit 0; sleep 0.1; n=\$((n + 1)); done; exit 1"; }
# The same for a line that has nothing else in it, so the command "echo TEXT>file" doesn't count
wait_line() { sh "n=0; while [ \$n -lt $(($1 * 5)) ]; do am broadcast -n $app/.TestReceiver --es do text | grep -q '^$2 *\$' && exit 0; sleep 0.1; n=\$((n + 1)); done; exit 1"; }
open_() { sh "am start -W -f 0x04000000 -n $app/.MainActivity --es open $1 $2" > /dev/null; }
line() { sh "input text '$(echo "$1" | sed 's/ /%s/g')'; input keyevent 66"; }  # types a line
# boot IMAGE [ENTRY]: starts FreeDOS, normally with entry 4 of its menu, faster with 5 (without drivers)
boot() { open_ "$1" "--ez fresh true"; wait_for 8 'Load FreeDOS (normal)' && sh "input text ${2:-5}; input keyevent 66" && wait_for 12 'C:\>' && sleep 0.3; }
back() { sh "input keyevent 4; n=0; while [ \$n -lt 20 ]; do am broadcast -n $app/.TestReceiver --es do status | grep -qF '(not running)' && exit 0; sleep 0.1; n=\$((n + 1)); done; exit 1" || bad "the PC did not close"; }
paused() { test_ list | grep -o "{[^}]*\"folder\":\"$1\"[^}]*}" | grep -o '"paused":[a-z]*' | cut -d: -f2; }

[ "$1" = no-install ] || { "$adb" install -r app/build/outputs/apk/debug/app-debug.apk 2>&1 | tail -1; }
sh "am force-stop $app; logcat -c; am start -W -n $app/.MainActivity" > /dev/null
[ -n "$(test_ list | grep freedos-1-4)" ] || sleep 5  # the first start unpacks FreeDOS
for i in $(test_ list | grep -o '"folder":"test-[^"]*"' | cut -d'"' -f4); do test_ delete --es image $i > /dev/null; done  # from an earlier run
sh "rm -rf $files/check; mkdir -p $files/check"
python tools/make_test_media.py $out && "$adb" push $out/test-floppy.img $out/test-cd.iso $files/check/ > /dev/null

# --- three images: one shipped with the app, one from a .zip, one from an .img
sh "cp $files/images/freedos-1-4/disk.img $files/check/test.img"
check "$(test_ export --es image freedos-1-4 --es file $files/check/a.zip)" ok "export"
check "$(test_ import --es file $files/check/a.zip)" freedos-1-4-2 "import a .zip"
check "$(test_ duplicate --es image freedos-1-4-2)" freedos-1-4-copy "duplicate"
check "$(test_ import --es file $files/check/test.img --es name test-c)" test-c "import an .img"
check "$(test_ import --es file $files/check/test.img --es name test-a)" test-a "import a second time"
check "$(test_ import --es file $files/check/test.img --es name test-b)" test-b "import a third time"
for i in freedos-1-4-2 freedos-1-4-copy; do test_ delete --es image $i > /dev/null; done
check "$(test_ list | grep -o '"folder"' | wc -l)" "$(($(sh ls $files/images | wc -l)))" "delete two images"

# --- each one gets its own mark, then they are started in another order
for i in a b c; do
    boot test-$i 4 && line "cls" && line "echo THIS-IS-$i>who.txt" && line "type who.txt" && wait_line 5 "THIS-IS-$i" || bad "write a mark on test-$i"
done
for i in b c a; do
    boot test-$i && line "type who.txt" && wait_for 5 "THIS-IS-$i" && ok "the chosen image starts: test-$i" || bad "start test-$i"
done

# --- the session survives: back to the list, app killed while it is away, app stopped by force
line "cls" && line "echo half" && sh "input text 'echo%sone-'" && sleep 0.3 && back
check "$(paused test-a)" true "back to the list pauses the PC"
sh "am force-stop $app"; sleep 0.3
start=$(date +%s%N); open_ test-a; wait_for 5 'C:\>echo one-' && ok "the session goes on after the app was stopped, $((($(date +%s%N) - start) / 1000000)) ms" || bad "session after a stop"
line "two"; wait_for 5 "one-two" && ok "and the PC still works" || bad "typing after the session was restored"
sh "input keyevent 3"; sleep 1.5; pid=$(sh pidof $app); sh "am kill $app"; sleep 0.5
[ -n "$(sh pidof $app)" ] && [ "$(sh pidof $app)" = "$pid" ] && sh "am force-stop $app"
open_ test-a; wait_for 5 "one-two" && ok "the session goes on after Android ended the app in the background" || bad "session after a kill"
line "copy who.txt new.txt"; sleep 4; sh "am force-stop $app; am start -W -n $app/.MainActivity --es open test-a" > /dev/null; sleep 1.5
sh "uiautomator dump /sdcard/Android/data/$app/files/check/ui.xml > /dev/null; cat $files/check/ui.xml" | grep -q "the hard disk is not the same as when the state was saved" && ok "an outdated session is refused with a message" || bad "outdated session"
sh "input keyevent 4"
boot test-a && line "type new.txt" && wait_for 5 "THIS-IS-a" && ok "what was written 4 s before the stop is on the disk" || bad "disk after a forced stop"
back

# --- floppy while running
name=$(test_ medium --es drive floppy --es file $files/check/test-floppy.img)
open_ test-a; wait_for 5 "THIS-IS-a"; check "$(test_ insert --es drive floppy --es name $name)" ok "insert a floppy"
line "cls"; line "type a:hello.txt"; wait_for 10 "Hello from the floppy" && ok "read the floppy" || bad "read the floppy"
test_ insert --es drive floppy > /dev/null; back

# --- second hard disk and CD, a session with both, and the guest switches itself off
cd=$(test_ medium --es drive cd --es file $files/check/test-cd.iso)
test_ set --es image test-c --es name second --es value test-b > /dev/null; test_ set --es image test-c --es name cd --es value $cd > /dev/null
boot test-c 4; line "cls"; line "type d:who.txt"; wait_for 5 "THIS-IS-b" && ok "second hard disk" || bad "second hard disk"
line "type e:hello.txt"; wait_for 8 "Hello from the CD" && ok "read the CD" || bad "read the CD"
line "copy c:who.txt d:from-c.txt"; sleep 0.5; back; open_ test-c; line "cls"; line "dir d:from-c.txt"; wait_for 5 "FROM-C" && ok "session with two disks and a CD" || bad "session with two disks and a CD"
line "halt"; sh "n=0; while [ \$n -lt 110 ]; do am broadcast -n $app/.TestReceiver --es do status | grep -qF '(not running)' && exit 0; sleep 0.1; n=\$((n + 1)); done; exit 1" && ok "the PC switches itself off" || bad "switching off"
check "$(paused test-c)" false "and is off in the list"

# --- USB stick: there from the start, written to, in a session, pulled out and back again
stick=$(test_ medium --es drive usb --es file $files/check/test.img)
for c in "usb uhci" "stick $stick"; do test_ set --es image test-a --es name ${c% *} --es value ${c#* } > /dev/null; done
boot test-a; line "cls"; line "copy who.txt d:stick.txt"; line "type d:stick.txt"; wait_line 8 "THIS-IS-a" && ok "USB stick" || bad "USB stick"
back; open_ test-a; line "cls"; line "fc /b kernel.sys d:kernel.sys"; wait_for 10 "no differences" || wait_for 1 "No differences" && ok "session with a USB stick" || bad "session with a USB stick"
back; boot test-a; line "cls"; line "type d:stick.txt"; wait_line 8 "THIS-IS-a" && ok "the stick keeps what was written" || bad "the stick keeps what was written"
test_ insert --es drive usb > /dev/null; test_ status | grep -q '"running":true\|"paused":false' && ok "pull out the stick" || bad "pull out the stick"
back

# --- other cards, and sound: every part of the sound card plays for a second, and the phone must always have got the next piece in time
if MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu-24.04 -e nasm -f bin -o /dev/stdout "$(wslpath_ tests/sound/sound.asm)" > $out/sound.com 2> /dev/null; then
    for c in "video cirrus" "sound sb16"; do test_ set --es image test-b --es name ${c% *} --es value ${c#* } > /dev/null; done
    python tools/make_test_media.py $out $out/sound.com && "$adb" push $out/test-floppy.img $files/check/sound.img > /dev/null
    sound=$(test_ medium --es drive floppy --es file $files/check/sound.img); test_ set --es image test-b --es name floppy --es value $sound > /dev/null
    sh "logcat -c"; boot test-b 4
    gaps() { test_ status | sed 's/.*sound_gaps[^:]*:\([0-9]*\).*/\1/'; }
    # How many waves of the microphone's tone a recording of a second has. Nobody listens to the room: the app makes the tone itself
    heard() { line cls; line "a:sound $1"; wait_for 10 done || bad "recording $1"; test_ text | sed -n "s/.*$2\([0-9A-F][0-9A-F]\) \([0-9A-F][0-9A-F]\) 0. 0. done.*/\1\2/p" | head -1; }
    near() { local n=$((16#${1:-0})); [ $n -ge $(($2 - 4)) ] && [ $n -le $(($2 + 4)) ] && ok "$3" || bad "$3: $n waves instead of $2"; }
    for n in "1 the speaker" "2 the FM synthesizer" "3 8-bit sound" "4 16-bit sound in stereo" "5 sound without DMA"; do
        line cls; before=$(gaps); line "a:sound ${n%% *}"; wait_for 10 done || bad "sound: ${n#* }"
        check "$(($(gaps) - before))" 0 "sound without a gap: ${n#* }"
    done
    card="22 00 C0 "
    check "$(heard b "$card")" 0000 "recording without a microphone is silent"
    test_ microphone --ei hertz 700 > /dev/null
    near "$(heard b "$card")" 700 "recording 16-bit sound"
    near "$(heard c "$card")" 693 "recording 8-bit sound"
    near "$(heard d "$card")" 690 "recording without DMA"
    test_ microphone --ez on false > /dev/null; check "$(heard b "$card")" 0000 "silent again after switching it off"
    back; test_ set --es image test-b --es name sound --es value ac97 > /dev/null; boot test-b 4   # the card for Windows 2000
    for n in "6 AC'97, 44100 Hz in stereo" "7 AC'97, 8000 Hz, and recording"; do
        line cls; before=$(gaps); line "a:sound ${n%% *}"; wait_for 10 done || bad "sound: ${n#* }"
        check "$(($(gaps) - before))" 0 "sound without a gap: ${n#* }"
    done
    test_ microphone --ei hertz 700 > /dev/null; line cls; line "a:sound a"; wait_for 10 done || bad "recording with AC'97"
    near "$(test_ text | sed -n 's/.*83 84 07 07 \([0-9A-F][0-9A-F]\) \([0-9A-F][0-9A-F]\) done.*/\1\2/p' | head -1)" 700 "recording with AC'97"
    sh "logcat -d -s emu386" | grep -q "speaker: AAUDIO_OK" && ok "the phone plays it" || bad "the phone does not play it"
    sh "logcat -d -s emu386" | grep -q "microphone:" && bad "the phone's microphone was opened" || ok "the phone's own microphone stayed closed"
    sleep 5; check "$(sh dumpsys media.audio_flinger | tr -d '\r' | grep -c " yes  *$(sh pidof $app)/")" 0 "no sound output is open while it is silent"
    back; sh "rm -f $files/media/$sound $files/media/$sound.changes"
else echo "skip  sound: nasm not found in WSL"; fi

# --- a new PC for Windows 2000 gets the newer hardware, and the power button reaches it
new=$(test_ create --es name test-new --es system win2000 --ei mb 100)
json=$(sh "cat $files/images/$new/machine.json" | tr -d ' \r\n'); right=0
for want in '"profile":"nt"' '"ram_mb":512' '"sound":"ac97"' '"video":"cirrus"' '"usb":"uhci"'; do case $json in *$want*) right=$((right + 1));; esac; done
check $right 5 "a new PC for Windows 2000 has the newer hardware"
open_ $new; wait_for 20 "No bootable device" && ok "it starts and finds its empty disk" || bad "start of the newer PC"
check "$(test_ power)" ok "its power button"; back; test_ delete --es image $new > /dev/null

# --- reset, export
check "$(test_ reset --es image test-b)" ok "reset to clean"
boot test-b && line "type who.txt" && sleep 1 && ! test_ text | grep -q THIS-IS-b && ok "the mark is gone after the reset" || bad "reset"
back
test_ export --es image test-c --es file $files/check/c.zip > /dev/null; new=$(test_ import --es file $files/check/c.zip)
boot $new && line "type who.txt" && wait_for 5 "THIS-IS-c" && ok "an exported image keeps its changes" || bad "export with changes"
back

for i in test-a test-b test-c $new; do test_ delete --es image $i > /dev/null; done
sh "rm -rf $files/check $files/media/$name $files/media/$name.changes $files/media/$cd $files/media/$stick $files/media/$stick.changes"
sh "logcat -d" | grep -E "FATAL EXCEPTION|E AndroidRuntime|F DEBUG" | grep -v uiautomator | head -5 > $out/crash.txt; check "$(cat $out/crash.txt)" "" "no crash"
[ $failed = 0 ] && echo "The app: all passed" || { echo "$failed failed, pictures in $out"; exit 1; }
