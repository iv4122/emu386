#!/bin/bash
# Does our ARM64 assembler write the same machine code as the GNU assembler? Argument: the program test_a64.
set -e
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
$1 > "$d/ours" || { tail -1 "$d/ours"; exit 1; }
cut -d' ' -f2- "$d/ours" > "$d/text.s"
aarch64-linux-gnu-as -o "$d/text.o" "$d/text.s"
aarch64-linux-gnu-objcopy -O binary -j .text "$d/text.o" "$d/theirs.bin"
od -An -v -tx4 -w4 "$d/theirs.bin" | tr -d ' ' > "$d/theirs"
cut -d' ' -f1 "$d/ours" | paste -d' ' - "$d/theirs" "$d/text.s" | awk '$1 != $2 { print "wrong: " $0; bad++ } END { print NR " instructions, " bad + 0 " wrong"; exit bad > 0 }'
