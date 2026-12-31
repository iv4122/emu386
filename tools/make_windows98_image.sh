#!/bin/bash
# Installs Windows 98 SE in the emulator, from your own CD and with your own product key, and makes a ready-to-boot image of it,
# with CPU-Z on the desktop. Takes about 20 minutes.
#   tools/make_windows98_image.sh [NEW_FOLDER [PICTURES]]      default: images/win98-test in the project, no pictures
# By running it you accept the licence page of Windows. THE IMAGE IS PRIVATE: it contains your product key. Never publish it.
# Needs in files/: "Windows 98 Second Edition.iso" and win98se.txt with the key. Also tools/get_cpuz.sh, a finished x64 build
# (tools/test.sh) and the packages mtools and dosfstools.
set -e
src=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$src/images/win98-test}; pictures=$2
emu=${EMU386:-$HOME/build/emu386/x64/emu386}
files=${FILES:-$src/files}
[ -e "$out" ] && { echo "$out exists already"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cp "$files/Windows 98 Second Edition.iso" "$work/cd.iso"   # much faster than reading it from the Windows drive all the time
cp "${CPUZ_DIR:-$HOME/ext/cpuz}/cpuz98.iso" "$work/cpuz98.iso"
mkdir -p "${pictures:=$work/pictures}"

# Prints the product key once, for the emulator only. It is never shown, stored or photographed.
key() { python3 -I -c '
import re, sys
found = set(re.findall(r"\b(?:[A-Za-z0-9]{5}-){4}[A-Za-z0-9]{5}\b", open(sys.argv[1], errors="replace").read()))
if len(found) != 1: sys.exit("there must be exactly one key in " + sys.argv[1])
print("type", found.pop().replace("-", "").upper())' "$files/win98se.txt"; }
key > /dev/null

# The guest's clock counts instructions, so every step takes the same guest time on any computer. The pauses are on the long side.
# picture NAME: the last picture shows where a failed run went wrong.
n=0; picture() { n=$((n + 1)); echo "shot $pictures/$(printf %02d $n)-$1.png"; }
steps() {
    from_cd() { printf '%s\n' "wait 40 Enter your choice" "type 2" "run 0.5" 'type \n' "wait 40 Start Windows 98 Setup" "run 8" 'type 1\n'; }
    # An empty disk: make one large partition, start again
    from_cd
    printf '%s\n' "wait 60 To set up Windows now, press ENTER" "run 1" "key enter" "wait 20 Configure unallocated" "run 1" "key enter" \
        "wait 20 enable large disk support" "run 1" "key down" "run 0.5" "key enter" "wait 30 Setup will restart your computer now" "run 1" "key enter"
    # Formats the disk, checks it, starts the graphical setup
    from_cd
    printf '%s\n' "wait 90 perform a routine check" "run 1" "key enter" "run 25"
    picture welcome; printf '%s\n' "key enter" "run 25"
    picture folder; printf '%s\n' "key enter" "run 28"
    picture kind; printf '%s\n' "key enter" "run 4"
    picture components; printf '%s\n' "key enter" "run 5"
    picture computer-name; printf '%s\n' "type EMU386" "run 0.5" "key enter" "run 4"
    picture country; printf '%s\n' "key enter" "run 10"
    picture before-copying; printf '%s\n' "key enter" "run 425"
    # Setup starts again by itself. Enter chooses "Boot from Hard Disk" in the menu of the CD, without waiting for it
    picture restart; printf '%s\n' "key enter" "run 60"
    picture user; printf '%s\n' "type Emu386" "run 0.5" "key enter" "run 5"
    picture licence; printf '%s\n' "key alt+a" "run 0.5" "key enter" "run 5"
    key; printf '%s\n' "run 0.5" "key enter" "run 6"
    picture after-key; printf '%s\n' "key enter" "run 270"      # looks for hardware, starts again, sets it up
    picture clock; printf '%s\n' "key enter" "run 245"         # settings, start menu, starts again
    picture login; printf '%s\n' "key enter" "run 20" "idle 120"
    picture first-start; printf '%s\n' "key alt+w" "run 1" "key alt+c" "run 5" "cd $work/cpuz98.iso" "run 5"
    printf '%s\n' "key win+r" "run 2" 'type d:\\install.vbs\n' "run 5"
    picture cpu-z; printf '%s\n' "run 10" "idle 60" "cd none" "run 1"
    picture desktop; printf '%s\n' "key ctrl+esc" "run 1" "type u" "run 2"
    picture shutdown; printf '%s\n' "key enter" "off 90" "status"
}
"$emu" new "$work/vm" 4096 "Windows 98 SE" win98
steps | "$emu" "$work/vm" --cd "$work/cd.iso" --boot dc --firmware "$src/firmware" --commands > "$work/log" 2>&1 ||
    { grep -v '^ok$' "$work/log" | tail -30; echo "Setup did not get to the end. Last picture: $(ls "$pictures" | tail -1)"; exit 1; }
grep 'real time' "$work/log" | tail -1

"$emu" save "$work/vm" "$work/disk.img"
start=$(python3 -I "$src/tests/win98/fat32.py" "$work/disk.img") || { echo "The disk: $start"; exit 1; }
for f in 'WINDOWS/WIN.COM' 'Program Files/CPU-Z/cpuz_w9x.exe' 'WINDOWS/Desktop/CPU-Z.lnk'; do
    mdir -b -i "$work/disk.img@@$start" "::/$f" > /dev/null || { echo "missing: $f"; exit 1; }
done
mkdir -p "$out"
cp --sparse=always "$work/disk.img" "$out/disk.img"
cp "$work/vm/machine.json" "$out/"
echo "Made $out. Check it with tests/win98/boots.sh"
