#!/bin/bash
# Plays tones on every part of the PC that makes sound, records them and checks frequency, length and purity. Also saves the PC
# in the middle of a tone and lets another one go on. run.sh EMU386 [FOLDER]
emu=$1
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
out=${2:-$work}; mkdir -p "$out"
nasm -f bin -o "$work/sound.com" "$src/tests/sound/sound.asm" && mformat -C -f 1440 -i "$work/a.img" :: && mcopy -i "$work/a.img" "$work/sound.com" :: || exit 1
# For the microphone: a tone of 700 Hz, and one of 16000 Hz that is too high for these recordings and must not be heard. The programs
# count 2 or 3 waves more than there are, because the filter swings a little when the sound begins
python3 - "$work/spoken.wav" <<'PY'
import math, struct, sys, wave
with wave.open(sys.argv[1], 'wb') as f:
    f.setparams((1, 2, 48000, 0, 'NONE', ''))
    f.writeframes(b''.join(struct.pack('<h', round(12000 * math.sin(2 * math.pi * 700 * n / 48000) + 4000 * math.sin(2 * math.pi * 16000 * n / 48000))) for n in range(4800)))
PY
card() { case $1 in 6|7|a) echo ac97;; *) echo sb16;; esac; }
one() {  # N TEXT SECONDS LEFT RIGHT PURITY [LEVEL]. TEXT: what the program prints
    { printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 60 C:\>' 'run 0.5' "type a:sound $1\\n" "wait 20 $2done" text |
        $emu "$src/images/freedos" --temporary --sound "$(card $1)" --microphone "$work/spoken.wav" --wav "$out/$1.wav" --fda "$work/a.img" --firmware "$src/firmware" --mips 50 --commands > "$work/$1.log" 2>&1 &&
        python3 "$src/tests/sound/check.py" "$out/$1.wav" "$3" "$4" "$5" "$6" $7 > "$work/$1.txt"; } && echo "ok    $1: $(cat "$work/$1.txt")" || { echo "FAIL  $1: $(cat "$work/$1.txt")"; tail -12 "$work/$1.log"; }
}
again() {  # N SECONDS LEFT RIGHT PURITY: saved after a part of the tone, SECONDS are left
    { printf '%s\n' 'wait 30 Load FreeDOS (normal)' 'key enter' 'wait 60 C:\>' 'run 0.5' "type a:sound $1" 'key enter' 'run 0.45' "state $work/$1.emu" |
        $emu "$src/images/freedos/disk.img" --changes "$work/$1.changes" --ram 64 --sound "$(card $1)" --fda "$work/a.img" --firmware "$src/firmware" --mips 50 --commands > "$work/s$1.log" 2>&1 &&
        printf '%s\n' 'wait 20 done' text | $emu "$src/images/freedos/disk.img" --changes "$work/$1.changes" --ram 64 --sound "$(card $1)" --state "$work/$1.emu" --wav "$out/s$1.wav" \
            --fda "$work/a.img" --firmware "$src/firmware" --mips 50 --commands >> "$work/s$1.log" 2>&1 &&
        python3 "$src/tests/sound/check.py" "$out/s$1.wav" "$2" "$3" "$4" "$5" > "$work/s$1.txt"; } && echo "ok    $1 saved and continued: $(cat "$work/s$1.txt")" || { echo "FAIL  $1 saved and continued: $(cat "$work/s$1.txt")"; tail -12 "$work/s$1.log"; }
}
card='AA 04 05 02 22 00 C0 '
one 1 "$card" 0.97 1000 1000 0.80 > "$work/1.out" &    # a square wave has 81% of its power in the first harmonic
one 2 "$card" 0.97 440 440 0.995 > "$work/2.out" &
one 3 "${card}01 01 " 0.99 1010.1 1010.1 0.98 > "$work/3.out" &
one 4 "${card}17 02 " 1.04 441 882 0.995 > "$work/4.out" &
one 5 "$card" 1.0 499.99 499.99 0.80 > "$work/5.out" &
one 6 "00 01 83 84 03 01 AF 01 00 00 55 " 1.2 441 882 0.995 > "$work/51.out" &
one 7 "00 01 83 84 03 01 AF 07 02 01 55 " 2.15 200 400 0.995 > "$work/52.out" &
wait
one a "00 01 83 84 07 07 02 BF " 1.0 700 700 0.995 8485 > "$work/53.out" &
one b "${card}02 BE 02 02 " 1.0 700 700 0.995 8485 > "$work/54.out" &
one c "${card}02 B8 02 01 " 0.99 700 700 0.995 8485 > "$work/55.out" &
one d "${card}03 0F 01 01 " 0.99 697.5 697.5 0.88 > "$work/56.out" &   # hears the high tone too: a card does not know how often a program asks
wait
again 2 0.6 440 440 0.995 > "$work/6.out" &
again 3 0.6 1010.1 1010.1 0.98 > "$work/7.out" &
again 4 0.68 441 882 0.995 > "$work/8.out" &
again 7 1.7 200 400 0.995 > "$work/9.out" &
wait
cat "$work"/*.out
[ "$(cat "$work"/*.out | grep -c '^ok ')" = 15 ]
