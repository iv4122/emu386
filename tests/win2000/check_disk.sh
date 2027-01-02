#!/bin/bash
# Was Windows 2000 shut down cleanly, and is its disk in order? check_disk.sh DISK.img      or: check_disk.sh EMU386 DISK.img CHANGES.emu
# With changes, it looks at the original plus the changes. Needs root, and the package ntfs-3g. This is only a quick look from outside:
# the thorough check is Windows' own, see programs.sh.
disk=$1; work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
if [ -n "$3" ]; then
    mkdir "$work/vm"; ln -s "$(realpath "$2")" "$work/vm/disk.img"; cp "$3" "$work/vm/changes.emu"
    echo '{"name": "check", "disk": "disk.img"}' > "$work/vm/machine.json"
    disk=$work/after.img; $1 save "$work/vm" "$disk" || exit 1
fi
read -r start size < <(python3 -I - "$disk" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read(512)
kind, (first, sectors) = b[446 + 4], struct.unpack_from('<II', b, 446 + 8)
if b[510:] != b'\x55\xAA' or kind != 7: sys.exit('no NTFS partition')
print(first * 512, sectors * 512)
PY
); [ -n "$size" ] || { echo "FAIL  disk check"; exit 1; }
loop=$(losetup -r -f --show -o "$start" --sizelimit "$size" "$disk") || exit 1
ntfsinfo -m "$loop" > "$work/info" 2>&1 && ! grep -q 'Volume Flags:.*DIRTY' "$work/info" && ntfsfix -n "$loop" > "$work/fix" 2>&1 && ! grep -iq 'corrupt\|failed\|error' "$work/fix" &&
    echo "ok    disk marked clean, $(awk '/Volume Size in Clusters/ { all = $NF } /Free Clusters/ { free = $3 } END { print int((all - free) * 4 / 1024) }' "$work/info") MB used" ||
    { echo "FAIL  disk check"; cat "$work/info" "$work/fix" | tail -30; bad=1; }
there() { ntfsls -f -p "$1" "$loop" 2> /dev/null | grep -qix "$2" || { echo "FAIL  missing: $1/$2"; bad=1; }; }
there "/${WINDOWS:-WINNT}/system32" ntoskrnl.exe; there '/Program Files/CPU-Z' cpuz.exe; there '/Documents and Settings/All Users/Desktop' CPU-Z.lnk
losetup -d "$loop"
exit ${bad:-0}
