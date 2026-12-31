#!/bin/bash
# Draws test pictures in seven graphics modes and compares them with checked ones. run.sh EMU386 [all|quick] [FOLDER_FOR_PICTURES]
# After an intended change of the picture: look at the pictures, then write their sums to expected.sha256.
emu=$1; mode=${2:-all}
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
pictures=${3:-$work}
nasm -f bin -o "$work/modes.com" "$src/tests/vga/modes.asm" && mformat -C -f 1440 -i "$work/a.img" :: && mcopy -i "$work/a.img" "$work/modes.com" :: || exit 1
list='1 2 3 4 5 6 7'; speed=100
[ "$mode" = quick ] && { list='6 7'; speed=25; }  # these two draw with few instructions
for n in $list; do
    printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 60 C:\>' 'run 0.5' "type a:modes $n\\n" 'run 7' "shot $pictures/mode$n.png" 'key enter' 'wait 5 C:\>' |
        $emu "$src/images/freedos" --temporary --fda "$work/a.img" --firmware "$src/firmware" --mips $speed --commands > "$work/$n.log" 2>&1 || { echo "FAIL  mode $n"; cat "$work/$n.log"; } &
done
wait
cd "$pictures" && for n in $list; do grep "mode$n.png" "$src/tests/vga/expected.sha256" | sha256sum -c - 2>/dev/null; done | sed 's/^\(.*\): OK/ok    \1/; s/^\(.*\): FAILED.*/FAIL  \1/' | tee "$work/result"
! grep -q FAIL "$work/result" && [ "$(wc -l < "$work/result")" = "$(echo $list | wc -w)" ]
