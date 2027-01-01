#!/bin/sh
# Builds and tests the core three ways at the same time: for this PC, for ARM64 (under qemu),
# and with memory checks. The slower two run a part of the single-step tests; "full" runs all of them everywhere.
# From Windows: wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh [full]
# Build files go to the Linux home folder because /mnt/c is slow.
src=$(cd "$(dirname "$0")/.." && pwd)
out=${EMU386_BUILD:-$HOME/build/emu386}
part=20; programs=100; jit=1000; dos=quick; points=8; x87=2000; linux=none; usb=1000
[ "$1" = full ] && { part=1; jit=5000; dos=all; points=60; x87=20000; linux=quick; usb=5000; }
[ -d "${SST386_DIR:=$HOME/ext/sst386}" ] || { echo "Run tools/get_sst386.sh first."; exit 1; }
[ -d "$HOME/ext/test386" ] || { echo "Run tools/get_test386.sh first."; exit 1; }
[ -d "$HOME/ext/linux" ] || { echo "Run tools/get_linux.sh first."; exit 1; }
[ -d "$HOME/ext/freedos" ] || { echo "Run tools/get_freedos.sh first."; exit 1; }
mkdir -p "$out"
one() {
    name=$1; shift
    { cmake -S "$src" -B "$out/$name" -G Ninja -DSST386_DIR="$SST386_DIR" "$@" && cmake --build "$out/$name" && ctest --test-dir "$out/$name" -j 4 -V; } > "$out/$name.log" 2>&1
}
one x64 -DCMAKE_CXX_COMPILER=clang++ & a=$!
one arm64 -DCMAKE_TOOLCHAIN_FILE="$src/tools/aarch64-linux.cmake" -DSST386_EVERY=$part -DRANDOM_PROGRAMS=$programs -DJIT_PROGRAMS=$jit -DDOS_TEST=$dos -DSTATE_POINTS=$points -DX87_TESTS=$x87 -DLINUX_TEST=$linux -DUSB_PACKETS=$usb & b=$!
one checked -DCMAKE_CXX_COMPILER=clang++ -DEMU_CHECKED=ON -DSST386_EVERY=$part -DRANDOM_PROGRAMS=$programs -DJIT_PROGRAMS=$jit -DDOS_TEST=$dos -DSTATE_POINTS=$points -DX87_TESTS=$x87 -DLINUX_TEST=$linux -DUSB_PACKETS=$usb & c=$!
rc=0
wait $a || rc=1
wait $b || rc=1
wait $c || rc=1
for n in x64 arm64 checked; do
    echo "== $n"
    grep -E 'warning:|error:|ERROR|FAIL|random programs|all equal|saved states|finished writes|: ok |[0-9]+ files|tests passed|x87:|lines of results|passed after' "$out/$n.log" || tail -20 "$out/$n.log"
done
exit $rc
