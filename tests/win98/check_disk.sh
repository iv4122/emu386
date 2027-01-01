#!/bin/bash
# Was Windows 98 shut down cleanly, and are there errors on its disk? check_disk.sh EMU386 DISK.img CHANGES.emu
# Looks at the original plus the changes. Needs root, to look into the disk image without copying it again.
emu=$1; disk=$(realpath "$2"); here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir "$work/vm"; ln -s "$disk" "$work/vm/disk.img"; cp "$3" "$work/vm/changes.emu"
echo '{"name": "check", "disk": "disk.img"}' > "$work/vm/machine.json"
$emu save "$work/vm" "$work/after.img" > "$work/fsck" 2>&1 && start=$(python3 -I "$here/fat32.py" "$work/after.img") && loop=$(losetup -r -f --show -o "$start" "$work/after.img") &&
    fsck.vfat -n "$loop" > "$work/fsck" 2>&1 && echo "ok    disk marked clean, no errors: $(tail -1 "$work/fsck")" || { echo "FAIL  disk check: $start"; tail -20 "$work/fsck"; bad=1; }
for f in 'WINDOWS/WIN.COM' 'Program Files/CPU-Z/cpuz_w9x.exe' 'WINDOWS/Desktop/CPU-Z.lnk'; do
    [ -n "$loop" ] && { mdir -b -i "$loop" "::/$f" > /dev/null 2>&1 || { echo "FAIL  missing: $f"; bad=1; }; }
done
[ -n "$loop" ] && losetup -d "$loop"
exit ${bad:-0}
