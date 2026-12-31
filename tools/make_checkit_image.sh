#!/bin/bash
# Makes images/freedos-checkit: the FreeDOS image with CheckIt 3.0, installed by CheckIt's own installer in the emulator,
# with colour switched on.
#   tools/make_checkit_image.sh [CHECKIT_ARCHIVE]      default: files/CheckIt 3.0*.7z
# CheckIt was a paid program. It comes from your own copy, and this image is only for your own use.
# Needs tools/make_freedos_image.sh, a finished x64 build (tools/test.sh), and the package p7zip-full.
set -e
src=$(cd "$(dirname "$0")/.." && pwd)
out=$src/images/freedos-checkit
emu=${EMU386:-$HOME/build/emu386/x64/emu386}
archive=${1:-$(ls "$src"/files/CheckIt\ 3.0*.7z | head -1)}
[ -e "$out" ] && { echo "$out exists already"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

7z e -y -o"$work" "$archive" -r disk01.img disk02.img > /dev/null
mkdir "$work/hd"
cp "$src/images/freedos/disk.img" --sparse=always "$work/hd/"
sed 's/"name": "[^"]*"/"name": "FreeDOS 1.4 with CheckIt 3.0"/' "$src/images/freedos/machine.json" > "$work/hd/machine.json"

"$emu" "$work/hd" --fda "$work/disk01.img" --firmware "$src/firmware" --mips 25 --commands > "$work/log" <<END || { cat "$work/log"; exit 1; }
wait 30 Load FreeDOS (normal)
key enter
wait 60 C:\>
run 0.5
type a:\n
run 1
type install\n
wait 60 Press a key to continue
run 1
key enter
wait 20 User Name
run 1
type Emulator user\n
wait 20 Company Name
run 1
type Home\n
wait 20 names correct
run 1
key enter
wait 20 MAIN SELECTION
run 1
key enter
wait 20 SELECT A DRIVE
run 1
type c
run 1
key enter
wait 20 INSTALLATION DIRECTORY
run 1
key enter
wait 20 continue with above
run 1
key enter
wait 20 Estimate time
run 1
key enter
wait 300 DISK 2
run 1
fda $work/disk02.img
run 1
key enter
wait 300 Install to fixed disk completed
run 1
key enter
wait 20 Installation completed
run 1
type c:\ncd \\\\\n
type echo @cd \\\\checkit > checkit.bat\n
type echo @checkit.exe %1 >> checkit.bat\n
type echo @cd \\\\ >> checkit.bat\n
run 1
type checkit\n
wait 30 Press Any Key
run 1
key enter
wait 60 Checks Complete
run 1
key enter
wait 10 SysInfo
run 1
key right
key right
key right
key right
run 1
key enter
wait 10 Color is currently turned ON
key right
run 1
key enter
gone 10 SysInfo
run 1
type halt\n
off 20
END

"$emu" save "$work/hd" "$work/disk.img"
dd if="$work/disk.img" of="$work/part.img" bs=512 skip=63 conv=sparse status=none
fsck.vfat -n "$work/part.img"
mdir -b -i "$work/part.img" ::CHECKIT
mtype -i "$work/part.img" ::CHECKIT.BAT

mkdir -p "$out"
cp --sparse=always "$work/disk.img" "$out/disk.img"
cp "$work/hd/machine.json" "$out/"
(cd "$out" && sha256sum disk.img > disk.sha256)
echo "Made $out. Type checkit to start it."
