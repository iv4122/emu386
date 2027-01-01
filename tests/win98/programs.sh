#!/bin/bash
# The CPU-Z check and Windows' own disk check in a Windows 98 image: programs.sh EMU386 IMAGE_FOLDER PICTURES
# Opens CPU-Z with a double-click on its desktop shortcut, looks at every page, closes it, then runs ScanDisk on drive C.
# The pictures in PICTURES have to be looked at: numbers 1 and 2 must show the same clock speed. Changes nothing in the image.
emu=$1; image=$2; pictures=$3
src=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$pictures"
steps() {
    printf '%s\n' "run 15" "idle 120" "shot $pictures/00-desktop.png" "run 0.1" "shot $pictures/ready"
    while [ ! -s "$pictures/ready" ]; do sleep 0.2; [ -d /proc/$$ ] || exit; done
    width=$(od -An -tu1 -j18 -N2 "$pictures/00-desktop.png" | awk '{ print $1 * 256 + $2 }'); rm "$pictures/ready"
    x=112; y=243; grep -q '"video": "vga"' "$image/machine.json" && y=168   # the shortcut. There is one icon less without a network card
    if grep -q uhci "$image/machine.json"; then
        printf '%s\n' "touch 300 300 0 -1" "run 0.3"   # a click must still work after the wheel
        printf '%s\n' "touch $x $y" "run 0.1" "touch $x $y 1" "run 0.1" "touch $x $y" "run 0.1" "touch $x $y 1" "run 0.1" "touch $x $y" "run 20"
    else   # from the middle of the screen, in steps of 1 because Windows makes fast movements longer
        right=$((width / 2 - x)); down=$((width * 3 / 8 - y))
        for ((up = 0, k = 1; k <= right; k++)); do
            dy=$((-down * k / right)); echo "mouse -1 $((dy - up))"; echo "run 0.02"; up=$dy
        done
        printf '%s\n' "run 0.3" "mouse 0 0 1" "run 0.05" "mouse 0 0 0" "run 0.1" "mouse 0 0 1" "run 0.05" "mouse 0 0 0" "run 20"
    fi
    printf '%s\n' "shot $pictures/01-cpu.png" "run 5" "shot $pictures/02-cpu.png"
    for page in 03-caches 04-mainboard 05-memory 06-spd 07-graphics; do printf '%s\n' "key right" "run 2" "shot $pictures/$page.png"; done
    printf '%s\n' "key alt+f4" "run 2" "shot $pictures/08-closed.png"
    printf '%s\n' "key win+r" "run 2" 'type scandskw c:\n' "run 4" "key enter" "run 30" "idle 200" "shot $pictures/09-scandisk.png" "status"
}
steps | $emu "$image" --temporary --firmware "$src/firmware" --commands > "$pictures/log.txt" 2>&1 || { grep -v '^ok$' "$pictures/log.txt" | tail; exit 1; }
python3 -I "$src/tests/win98/desktop.py" "$pictures/02-cpu.png" cpu-z && python3 -I "$src/tests/win98/desktop.py" "$pictures/08-closed.png" && echo "ok    CPU-Z opened and closed, ScanDisk ran. Now look at the pictures in $pictures"
