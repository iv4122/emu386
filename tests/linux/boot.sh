#!/bin/bash
# Boots Linux to a shell and lets it work: paging, processes, floating point, reading a CD. boot.sh EMU386 all|quick|none
# Needs tools/get_linux.sh.
emu=$1; mode=${2:-all}
src=$(cd "$(dirname "$0")/../.." && pwd)
media=${LINUX_DIR:-$HOME/ext/linux}
[ "$mode" = none ] && { echo "skipped"; exit 0; }
[ -f "$media/Core-15.0.iso" ] || { echo "Run tools/get_linux.sh first."; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

sorted=$(seq 1 5000 | md5sum | cut -c1-32)
numbers='3.14159265358979 2.71828182845905 1.4142135623731 0.841470984807897'
boot() {
    local iso=$media/$1 log=$work/$1.log sum
    sum=$(7z x -so "$iso" boot/core.gz 2>/dev/null | md5sum | cut -c1-32)
    printf '%s\n' 'wait 60 boot:' 'key enter' 'wait 200 tc@box' \
        "type clear; awk 'BEGIN { printf \"%.15g %.15g %.15g %.15g\\\\n\", 4*atan2(1,1), exp(1), sqrt(2), sin(1) }'\\n" "wait 20 $numbers" \
        'type clear; seq 1 5000 | sort -rn | sort -n | md5sum\n' "wait 60 $sorted" \
        'type clear; sudo mount /mnt/sr0; md5sum /mnt/sr0/boot/core.gz\n' "wait 60 $sum" \
        'type clear; echo $(dmesg | grep -ciE "oops|call trace|bug:|segfault|protection fault|kernel panic") problems\n' 'wait 20 0 problems' \
        text status | $emu --cd "$iso" --boot d --ram 128 --firmware "$src/firmware" --commands > "$log" 2>&1
    if [ $? = 0 ]; then echo "ok    $1: $(grep 'real time' "$log" | tail -1)"; else echo "FAIL  $1"; tail -40 "$log"; fi
}
{
    boot Core-15.0.iso &
    [ "$mode" = all ] && boot Core-16.2.iso &
    wait
} | tee "$work/result"
! grep -q FAIL "$work/result"
