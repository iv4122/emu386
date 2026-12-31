#!/bin/bash
# Builds test386.asm (GPL-3, not part of this project) and runs it as a 386 and as a Pentium.
# A third run also tests undefined behaviour of the 386. It must get to test E0h, which is about flags that Intel calls
# undefined; the emulator does not copy those. run.sh "PROGRAM" SOURCES WORKDIR
[ -f "$2/src/test386.asm" ] || { echo "Run tools/get_test386.sh first."; exit 1; }
rm -rf "$3"; mkdir -p "$3"
one() {  # name, model, TEST_UNDEF, last test
    local name=$1 model=$2 undefined=$3 last=$4 d=$work/$1
    cp -r "$sources/src" "$d"
    sed -i -E "s/^POST_PORT equ .*/POST_PORT equ 0x190/; s/^OUT_PORT equ .*/OUT_PORT equ 0xE9/; s/^ROM128 equ .*/ROM128 equ 1/; s/^TEST_UNDEF equ .*/TEST_UNDEF equ $undefined/" "$d/configuration.asm"
    nasm -w-all -i"$d/" -f bin "$d/test386.asm" -l "$d.lst" -o "$d.bin" || return 1
    $program "$d.bin" $model $last "$d.txt" || return 1
    [ $last = FF ] || return 0
    # The arithmetic results of the last part are not judged by the program itself.
    diff --strip-trailing-cr "$d.txt" "$sources/test386-EE-reference.txt" > "$d.diff" || { echo "$name: FAILED, results differ from the reference"; head -20 "$d.diff"; return 1; }
    echo "$name: $(wc -l < "$d.txt") lines of results equal to the reference"
}
program=$1 sources=$2 work=$3 rc=0
one 386 3 0 FF & a=$!
one pentium 5 0 FF & b=$!
one 386-undefined 3 1 E0 & c=$!
for p in $a $b $c; do wait $p || rc=1; done
exit $rc
