#!/bin/bash
# Linux finds the USB tablet, the keyboard and the stick, and uses them. usb.sh EMU386 all|quick|none
# Needs tools/get_linux.sh. tsc=reliable: on a PC without ACPI, Linux checks its clock against the PIT and, if that was late once,
# goes on with an interrupt storm that leaves the processor no time.
emu=$1; mode=${2:-all}
src=$(cd "$(dirname "$0")/../.." && pwd)
media=${LINUX_DIR:-$HOME/ext/linux}
[ "$mode" = none ] && { echo "skipped"; exit 0; }
[ -f "$media/Core-15.0.iso" ] || { echo "Run tools/get_linux.sh first."; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cd "$work"
python3 - <<'PY'   # 8 MB of bytes that don't repeat
with open('stick.img', 'wb') as f:
    x = 1
    for _ in range(128):
        part = bytearray()
        for _ in range(8192):
            x = (x * 6364136223846793005 + 1442695040888963407) % 2**64
            part += x.to_bytes(8, 'big')
        f.write(part)
PY
sum=$(md5sum < stick.img | cut -c1-32)
half=$( (head -c 4194304 stick.img; head -c 4194304 /dev/zero) | md5sum | cut -c1-32)
start="$emu --cd $media/Core-15.0.iso --boot d --ram 128 --usb uhci --firmware $src/firmware --commands"
fail() { echo "FAIL  $1"; grep -v '^ok$' "$2" | tail -40; exit 1; }
printf '%s\n' 'wait 60 boot:' 'type microcore loglevel=3 tsc=reliable\n' 'wait 200 tc@box' 'run 2' 'state base.emu' | $start > base.log 2>&1 || fail "start with the controller" base.log
echo "ok    Linux starts with the controller"

# What a finger does arrives as events of the kernel: type 3 = place, 1 = button (110h left), 2 = wheel. The wheel may come from the
# PS/2 mouse, see Machine::point
tablet() {
    printf '%s\n' 'type clear; (for i in /dev/input/event*; do sudo timeout 3 cat $i > e${i##*t} & done; wait); cat e? | od -t x2 -An -w16 -v | cut -c 21- | tr "\\n" "/"; echo end\n' 'run 1' \
        'touch 0 0' 'run 0.05' 'touch 719 399' 'run 0.05' 'touch 360 200 1' 'run 0.05' 'touch 360 200' 'run 0.05' 'touch 360 200 0 -2' \
        'wait 10 end' text | $start --state base.emu > tablet.log 2>&1 || fail tablet tablet.log
    for event in '0003 0000 0016 0000' '0003 0001 0028 0000' '0003 0000 7fe8 0000' '0003 0001 7fd6 0000' '0001 0110 0001 0000' '0001 0110 0000 0000' '0002 0008 fffe ffff'; do
        tr -d '|\n ' < tablet.log | grep -q "${event// /}" || fail "tablet: $event" tablet.log
    done
    echo "ok    tablet: place, button and wheel"
}
# Plugs in the stick, reads all of it, writes half of it, pulls it out
stick() {
    printf '%s\n' 'stick stick.img' 'run 4' 'type clear; sudo md5sum /dev/sda\n' "wait 60 $sum" \
        'type clear; sudo dd if=/dev/zero of=/dev/sda bs=64k seek=64 count=64 conv=fsync; echo 3 | sudo tee /proc/sys/vm/drop_caches; sudo md5sum /dev/sda\n' "wait 60 $half" \
        'stick none' 'run 2' 'type clear; ls /dev/sda; dmesg | grep -ciE "i/o error|reset full-speed"\n' 'wait 5 No such file' 'run 1' text | $start --state base.emu > stick.log 2>&1 || fail stick stick.log
    echo "ok    stick: reads 8 MB, writes 4 MB, can be pulled out"
}
keyboard() {
    printf '%s\n' 'stick keyboard' 'run 4' 'type clear; grep -c emu386 /proc/bus/usb/devices /sys/bus/usb/devices/*/manufacturer; echo Hello, {USB} World 123 | rev\n' 'wait 5 321 dlroW }BSU{ ,olleH' \
        usb 'stick none' 'run 2' 'type clear; echo old keyboard | rev\n' 'wait 5 draobyek dlo' text | $start --state base.emu > keyboard.log 2>&1 || fail keyboard keyboard.log
    grep -q 'keyboard, in use' keyboard.log || fail "keyboard: not in use" keyboard.log
    echo "ok    keyboard: types, and the old one goes on when it is pulled out"
}
{ tablet & [ "$mode" = all ] && stick & [ "$mode" = all ] && keyboard & wait; } | tee result
! grep -q FAIL result
