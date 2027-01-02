#!/bin/bash
# Starts an image with Windows 98, 2000 or XP, waits for the desktop and shuts it down, again and again:
#   boots.sh EMU386 IMAGE_FOLDER [TIMES [PICTURES]]
# Every shutdown must switch the PC off and leave a disk that is marked clean and has no errors. Works on a copy of the changes.
# Needs root, see check_disk.sh.
emu=$1; image=$2; times=${3:-10}; pictures=$4
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
[ -z "$pictures" ] || mkdir -p "$pictures"
setting() { local v; v=$(sed -n "s/.*\"$1\": *\"\{0,1\}\([^\",]*\).*/\1/p" "$image/machine.json"); echo "${v:-$2}"; }
disk=$image/$(setting disk disk.img); hardware="--ram $(setting ram_mb 64) --video $(setting video vga) --sound $(setting sound none) --network $(setting network none) --usb $(setting usb none) --profile $(setting profile win98)"
[ -f "$image/changes.emu" ] && cp "$image/changes.emu" "$work/changes.emu"
system=$(setting system win98); off=90; [ $system = win98 ] || off=120
# As Windows 2000 leaves its setup, it waits for somebody to sign in (the password is empty), and then opens a window
log_in=(); [[ $system = win2000 && $(setting name) = *clean* ]] && log_in=('key ctrl+alt+delete' 'run 3' 'idle 30' 'key enter' 'run 20' 'idle 240' 'key alt+f4' 'run 3')
# Ctrl+Esc opens the start menu, U is "Shut Down...", Enter accepts what was chosen the last time: "Shut down"
shut_down=('key ctrl+esc' 'run 1' 'type u' 'run 2' 'key enter'); start=('run 15' 'idle 120')
# XP has a large button for that, "Turn Off". It is quiet for some seconds while it signs in, and it refuses to work in the year 1999,
# where the emulator's clock begins
[ $system = winxp ] && { shut_down=('key ctrl+esc' 'run 2' 'type u' 'run 3' 'type u'); start=('run 60' 'idle 240'); hardware+=" --date 2008-07-01"; }
bad=0
for ((n = 1; n <= times; n++)); do
    picture=${pictures:-$work}/boot-$n.png
    if printf '%s\n' "${start[@]}" "${log_in[@]}" "shot $picture" "${shut_down[@]}" "off $off" status |
        $emu "$disk" --changes "$work/changes.emu" $hardware --boot c --firmware "$src/firmware" --commands > "$work/log" 2>&1 &&
        python3 -I "$src/tests/win98/desktop.py" "$picture"
    then echo "ok    start $n: $(grep -o 'guest time [0-9.]* s' "$work/log" | tail -1), $(grep -o 'in [0-9.]* s of real.*' "$work/log" | tail -1)"
    else echo "FAIL  start $n"; tail -5 "$work/log"; bad=1; break; fi
done
bash "$src/tests/$system/check_disk.sh" "$emu" "$disk" "$work/changes.emu" || bad=1
exit $bad
