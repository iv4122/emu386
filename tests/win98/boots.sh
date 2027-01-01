#!/bin/bash
# Starts a Windows 98 image, waits for the desktop and shuts it down, again and again: boots.sh EMU386 IMAGE_FOLDER [TIMES [PICTURES]]
# Every shutdown must switch the PC off and leave a disk that is marked clean and has no errors. Works on a copy of the changes.
# Needs root, see check_disk.sh.
emu=$1; image=$2; times=${3:-10}; pictures=$4
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
[ -z "$pictures" ] || mkdir -p "$pictures"
disk=$image/$(sed -n 's/.*"disk": *"\(.*\)".*/\1/p' "$image/machine.json"); ram=$(sed -n 's/.*"ram_mb": *\([0-9]*\).*/\1/p' "$image/machine.json")
[ -f "$image/changes.emu" ] && cp "$image/changes.emu" "$work/changes.emu"
bad=0
for ((n = 1; n <= times; n++)); do
    picture=${pictures:-$work}/boot-$n.png
    # Ctrl+Esc opens the start menu, U is "Shut Down...", Enter accepts what was chosen the last time: "Shut down"
    if printf '%s\n' 'run 15' 'idle 120' "shot $picture" 'key ctrl+esc' 'run 1' 'type u' 'run 2' 'key enter' 'off 90' status |
        $emu "$disk" --changes "$work/changes.emu" --ram "$ram" --boot c --firmware "$src/firmware" --commands > "$work/log" 2>&1 &&
        python3 -I "$src/tests/win98/desktop.py" "$picture"
    then echo "ok    start $n: $(grep -o 'guest time [0-9.]* s' "$work/log" | tail -1), $(grep -o 'in [0-9.]* s of real.*' "$work/log" | tail -1)"
    else echo "FAIL  start $n"; tail -5 "$work/log"; bad=1; break; fi
done
bash "$src/tests/win98/check_disk.sh" "$emu" "$disk" "$work/changes.emu" || bad=1
exit $bad
