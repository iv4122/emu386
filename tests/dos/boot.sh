#!/bin/bash
# Boots FreeDOS in every supported way. boot.sh EMU386 [all|quick]
# Needs tools/get_freedos.sh and tools/make_freedos_image.sh. Guest speed is set low to keep the test short.
emu=$1; mode=${2:-all}
src=$(cd "$(dirname "$0")/../.." && pwd)
media=${FREEDOS_DIR:-$HOME/ext/freedos}
image=$src/images/freedos
[ -f "$image/disk.img" ] || { echo "Run tools/make_freedos_image.sh first."; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
floppy=$media/FloppyEdition/144m/x86BOOT.img
legacy=$media/LegacyCD/FD14LGCY.iso
live=$media/LiveCD/FD14LIVE.iso
hd=$work/hd; mkdir "$hd"; cp "$image/machine.json" "$hd/"; cp --sparse=always "$image/disk.img" "$hd/disk.img"

run() {  # run NAME EXPECTED_TEXT ARGUMENTS...: boots until the text is on the screen
    local name=$1 text=$2; shift 2
    if printf 'wait 90 %s\n' "$text" | $emu "$@" --firmware "$src/firmware" --mips 25 --commands > "$work/$name.log" 2>&1
    then echo "ok    $name"; else echo "FAIL  $name"; cat "$work/$name.log"; fi
}
choose() {  # choose ORDER DRIVE_NAME: the same three drives, a different choice. The BIOS log says what it started
    if printf 'wait 90 FreeDOS\nrun 8\n' | $emu "$work" --temporary --fda "$floppy" --cd "$legacy" --boot "$1" --firmware "$src/firmware" --mips 25 --bios-log --commands > "$work/$1.log" 2>&1 &&
        grep -a 'Booting from [A-Z]' "$work/$1.log" | head -1 | grep -q "$2"
    then echo "ok    boot order $1 starts $2"; else echo "FAIL  boot order $1"; cat "$work/$1.log"; fi
}
jemm() {  # jemm ENTRY: a start menu entry with a memory manager, which runs DOS in virtual 8086 mode with paging
    if printf '%s\n' 'wait 30 Load FreeDOS (normal)' "key $1" 'key enter' 'wait 90 C:\>' 'run 0.5' 'type cls\n' 'type mem\n' 'wait 20 Total Expanded (EMS)' 'type halt\n' 'off 20' |
        $emu "$image" --temporary --firmware "$src/firmware" --mips 25 --commands > "$work/jemm$1.log" 2>&1
    then echo "ok    memory manager, entry $1"; else echo "FAIL  memory manager, entry $1"; cat "$work/jemm$1.log"; fi
}
stick() {  # starts from a USB stick, and uses one as a second disk
    cp --sparse=always "$image/disk.img" "$work/stick.img"
    if printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 90 C:\>' 'run 0.5' 'type echo stick > c:\\here.txt\n' 'run 1' 'type cls\n' 'type type c:\\here.txt\n' 'run 1' 'wait 5 stick' usb 'type halt\n' 'off 20' |
        $emu --usb uhci --stick "$work/stick.img" --boot u --firmware "$src/firmware" --mips 25 --commands > "$work/stick.log" 2>&1 &&
        grep -q 'stick, .* read, [1-9][0-9]* written' "$work/stick.log"
    then echo "ok    USB stick"; else echo "FAIL  USB stick"; cat "$work/stick.log"; fi
    if printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 90 C:\>' 'run 0.5' 'type cls\n' 'type copy /b c:\\kernel.sys d:\\new.sys\n' 'run 3' 'type fc /b c:\\kernel.sys d:\\new.sys\n' 'run 4' 'wait 5 No differences' 'type halt\n' 'off 20' |
        $emu "$image" --temporary --usb uhci --stick "$work/stick.img" --firmware "$src/firmware" --mips 25 --commands > "$work/stick2.log" 2>&1
    then echo "ok    USB stick as drive D"; else echo "FAIL  USB stick as drive D"; cat "$work/stick2.log"; fi
}
ten_boots() {  # each boot adds a line to a file, then switches off
    local last=10; [ "$mode" = quick ] && last=2
    for ((n = 1; n <= last; n++)); do
        printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 90 C:\>' 'run 0.5' "type echo boot $n >> c:\\\\count.txt\\n" 'type cls\n' 'type find /c "boot" count.txt\n' 'run 2' 'text' 'type halt\n' 'off 20' |
            $emu "$hd" --firmware "$src/firmware" --mips 25 --commands > "$work/boot$n.log" 2>&1 || { echo "FAIL  hard disk, boot $n"; cat "$work/boot$n.log"; return; }
        grep -A1 'COUNT.TXT$' "$work/boot$n.log" | grep -qx "|$n" || { echo "FAIL  hard disk, boot $n: wrong count"; cat "$work/boot$n.log"; return; }
    done
    echo "ok    hard disk, $last boots in a row"
}
{
    run floppy 'Do you want to proceed' --fda "$floppy" --boot a &
    ten_boots &
    jemm 3 &
    if [ "$mode" = all ]; then
        jemm 1 &
        jemm 2 &
        stick &
        run floppy-720k 'FreeDOS 1.4' --fda "$media/FloppyEdition/720k/x86BOOT.img" --boot a &
        run floppy-1200k 'FreeDOS 1.4' --fda "$media/FloppyEdition/120m/x86BOOT.img" --boot a &
        run cd-floppy-emulation 'preferred language' --cd "$legacy" --boot d &
        run cd-no-emulation 'Welcome to FreeDOS 1.4 (LiveCD)' --cd "$live" --boot d &
        wait
        cp "$image/machine.json" "$work/"; ln -s "$image/disk.img" "$work/disk.img"
        choose cda 'Hard Disk' &
        choose dca 'DVD/CD' &
        choose acd 'Floppy' &
        run nothing-to-boot 'No bootable device' --boot cda &
    fi
    wait
    (cd "$image" && sha256sum --quiet -c disk.sha256) && cmp "$image/disk.img" "$hd/disk.img" && echo "ok    original image unchanged" || echo "FAIL  the original image changed"
} | tee "$work/result"
! grep -q FAIL "$work/result"
