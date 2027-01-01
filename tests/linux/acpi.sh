#!/bin/bash
# Linux on the PC for Windows 2000 and XP (profile nt): Pentium III, ACPI, power button, switching off. acpi.sh EMU386 all|quick|none
# Needs tools/get_linux.sh.
emu=$1; mode=${2:-all}
src=$(cd "$(dirname "$0")/../.." && pwd)
media=${LINUX_DIR:-$HOME/ext/linux}
[ "$mode" = none ] && { echo "skipped"; exit 0; }
[ -f "$media/Core-15.0.iso" ] || { echo "Run tools/get_linux.sh first."; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
sorted=$(seq 1 5000 | md5sum | cut -c1-32)
log() { echo "type clear; grep -cE '$1' /tmp/d | sed 's/^/found /'\\n"; echo "wait 20 found $2"; }  # how many lines of the kernel's messages
boot() {
    local log=$work/$1.log
    { echo 'wait 60 boot:'; echo 'type microcore loglevel=3\n'; echo 'wait 200 tc@box'
      echo 'type clear; (dmesg; cat /proc/cpuinfo /proc/interrupts; sudo cat /proc/mtrr; ls /sys/bus/pnp/devices) > /tmp/d\n'; echo 'run 2'
      log '^flags.*fpu de pse tsc msr pae mce cx8 sep mtrr pge mca cmov .*mmx fxsr sse' 1
      log 'Refined TSC clocksource calibration: (500.00|499.99)[0-9] MHz' 1
      log 'clocksource: acpi_pm: mask: 0xffffff' 1
      log 'Interrupt link LNK[A-D] (configured for|enabled at) IRQ 1[01]' 4
      log '^ *9: .* acpi$' 1
      log '2048MB, count=1: uncachable' 1
      log '(Power Button \[PWRF\]|ACPI: button: Power Button)' 1
      log 'Oops|Call Trace|BUG:|segfault|protection fault|Kernel panic|ACPI (BIOS )?Error|failed consistency' 0
      echo 'type clear; seq 1 5000 | sort -rn | sort -n | md5sum\n'; echo "wait 60 $sorted"
      echo 'type clear; grep "acpi$" /proc/interrupts | cut -c5-16\n'; echo 'run 2'; echo text
      echo power; echo 'run 1'
      echo 'type clear; [ `grep "acpi$" /proc/interrupts | cut -c5-16` -ge 1 ] && echo button has arri""ved\n'; echo 'wait 20 button has arrived'
      echo "state $work/$1.emu"; echo 'type clear; sudo poweroff\n'; echo 'off 60'; echo status; } > "$work/$1.txt"
    if $emu --profile nt --cd "$media/$1" --boot d --ram 256 --firmware "$src/firmware" --commands < "$work/$1.txt" > "$log" 2>&1 &&
       printf '%s\n' 'type clear; echo and on it go""es\n' 'wait 20 on it goes' | $emu --profile nt --cd "$media/$1" --boot d --ram 256 --firmware "$src/firmware" --state "$work/$1.emu" --commands >> "$log" 2>&1
    then echo "ok    $1: $(grep 'real time' "$log" | tail -1)"; else echo "FAIL  $1"; grep -v '^ok$' "$log" | tail -40; fi
}
{
    boot Core-15.0.iso &
    [ "$mode" = all ] && boot Core-16.2.iso &
    wait
} | tee "$work/result"
! grep -q FAIL "$work/result"
