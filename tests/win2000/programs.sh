#!/bin/bash
# The CPU-Z check, the list of devices, sound and Windows' own disk check in a Windows 2000 image:
#   programs.sh EMU386 IMAGE_FOLDER PICTURES
# The pictures in PICTURES have to be looked at: numbers 1 and 2 must show about 500 MHz. Changes nothing in the image.
# For XP, the environment gives another folder of Windows, place of the shortcut, day, and time for the start in seconds.
emu=$1; image=$2; pictures=$3
src=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$pictures"
steps() {
    printf '%s\n' "run ${START:-30}" "idle 240" "shot $pictures/00-desktop.png"
    read -r x y <<< "${ICON:-112 18}"   # the shortcut
    printf '%s\n' "touch 300 300 0 -1" "run 0.3"   # a click must still work after the wheel
    printf '%s\n' "touch $x $y" "run 0.1" "touch $x $y 1" "run 0.1" "touch $x $y" "run 0.1" "touch $x $y 1" "run 0.1" "touch $x $y" "run 20" "idle 120"
    printf '%s\n' "shot $pictures/01-cpu.png" "run 5" "shot $pictures/02-cpu.png"
    for page in 03-mainboard 04-memory 05-spd 06-graphics 07-bench; do printf '%s\n' "key right" "run 3" "shot $pictures/$page.png"; done
    printf '%s\n' "key alt+f4" "run 3" "shot $pictures/08-closed.png"
    printf '%s\n' "key win+r" "run 2" "type sndrec32 /play /close c:\\\\${WINDOWS:-winnt}\\\\media\\\\ding.wav\\n" "run 5" "idle 30"
    printf '%s\n' "key win+r" "run 2" 'type devmgmt.msc\n' "run 8" "idle 60" "shot $pictures/09-devices.png" "key alt+f4" "run 2"
    printf '%s\n' "key win+r" "run 2" 'type cmd /k chkdsk c:\n' "run 20" "idle 300" "shot $pictures/10-chkdsk.png" "status"
}
steps | $emu "$image" --temporary ${DATE:+--date $DATE} --wav "$pictures/sound.wav" --firmware "$src/firmware" --commands > "$pictures/log.txt" 2>&1 || { grep -v '^ok$' "$pictures/log.txt" | tail; exit 1; }
python3 -I "$src/tests/win98/desktop.py" "$pictures/08-closed.png" && echo "ok    CPU-Z opened and closed, the disk check ran. Now look at the pictures in $pictures"
