#!/bin/bash
# Makes the ready-to-boot FreeDOS image: runs the FreeDOS installer inside the emulator, on an empty 256 MB disk.
#   tools/make_freedos_image.sh [NEW_FOLDER]      default: images/freedos in the project
# Needs tools/get_freedos.sh, a finished x64 build (tools/test.sh), and the packages mtools and dosfstools.
set -e
src=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$src/images/freedos}
emu=${EMU386:-$HOME/build/emu386/x64/emu386}
cd_image=${FREEDOS_DIR:-$HOME/ext/freedos}/LegacyCD/FD14LGCY.iso
[ -e "$out" ] && { echo "$out exists already"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

"$emu" new "$work/freedos" 256 "FreeDOS 1.4" freedos
"$emu" "$work/freedos" --cd "$cd_image" --boot d --firmware "$src/firmware" --commands > "$work/log" <<'END' || { cat "$work/log"; exit 1; }
wait 30 preferred language
run 1
key enter
wait 20 Do you want to proceed
run 1
key enter
wait 20 Do you want to partition
run 1
key up
key enter
wait 30 Please reboot now
run 1
key enter
gone 20 Please reboot now
wait 40 preferred language
run 1
key enter
wait 20 Do you want to proceed
run 1
key enter
wait 20 Do you want to format
run 1
key up
key enter
wait 60 Press a key
key enter
wait 20 keyboard layout
run 1
key enter
wait 20 What FreeDOS packages
run 1
key up
key up
key up
key up
key enter
wait 20 Do you want to install now
run 1
key up
key enter
wait 600 Installation of FreeDOS 1.4 is now complete
run 5
END

# Start without a JEMM memory manager: faster, and few programs need one. Entry 4 becomes the normal way to start:
# DOS in high memory, power saving, mouse and CD drive. BLASTER tells games where the Sound Blaster is.
"$emu" save "$work/freedos" "$work/disk.img"
part="$work/disk.img@@32256"   # the partition starts at sector 63
mcopy -i "$part" ::FDCONFIG.SYS ::FDAUTO.BAT "$work/"
python3 -I - "$work" <<'END'
import re, sys
def edit(name, changes):
    path = f"{sys.argv[1]}/{name}"
    text = open(path, encoding="cp858", newline="").read()
    for old, new in changes:
        text, n = re.subn(old, lambda m: new.replace("\n", "\r\n"), text, flags=re.S | re.M)
        assert n == 1, (name, old, n)
    open(path, "w", encoding="cp858", newline="").write(text)
edit("FDCONFIG.SYS", [(r"^MENUDEFAULT=[^\r]*", "MENUDEFAULT=4,3"), (r"^MENU 4 [^\r]*", "MENU 4 - Load FreeDOS (normal)"), (r"^123\?DOS=HIGH", "1234?DOS=HIGH")])
edit("FDAUTO.BAT", [(r"^:DOSLOW\r\n.*?^goto CONFIGS", ":DOSLOW\nset BLASTER=A220 I5 D1 H5 T6\nfdapm APMDOS\nctmouse\nif exist %DOSDIR%\\BIN\\CDROM.BAT call %DOSDIR%\\BIN\\CDROM.BAT\ngoto CONFIGS")])
END
mcopy -o -i "$part" "$work/FDCONFIG.SYS" "$work/FDAUTO.BAT" ::

# An independent check of the file system the guest made
dd if="$work/disk.img" of="$work/part.img" bs=512 skip=63 conv=sparse status=none
fsck.vfat -n "$work/part.img"

mkdir -p "$out"
cp --sparse=always "$work/disk.img" "$out/disk.img"
cp "$work/freedos/machine.json" "$out/"
(cd "$out" && sha256sum disk.img > disk.sha256)
echo "Made $out"
