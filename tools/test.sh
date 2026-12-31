#!/bin/sh
# Builds and tests the core for this PC and for ARM64, both at the same time.
# From Windows: wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh
# Build files go to the Linux home folder because /mnt/c is slow.
src=$(cd "$(dirname "$0")/.." && pwd)
out=${EMU386_BUILD:-$HOME/build/emu386}
mkdir -p "$out"
one() {
    name=$1; shift
    { cmake -S "$src" -B "$out/$name" -G Ninja "$@" && cmake --build "$out/$name" && ctest --test-dir "$out/$name" --output-on-failure; } > "$out/$name.log" 2>&1
}
one x64 & a=$!
one arm64 -DCMAKE_TOOLCHAIN_FILE="$src/tools/aarch64-linux.cmake" & b=$!
rc=0
wait $a || rc=1
wait $b || rc=1
for n in x64 arm64; do
    echo "== $n"
    grep -E 'warning:|error:|FAILED|FAIL |[0-9]+% tests' "$out/$n.log" || tail -20 "$out/$n.log"
done
exit $rc
