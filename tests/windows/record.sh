#!/bin/bash
# Does Windows' own Sound Recorder record what the microphone hears? record.sh EMU386 IMAGES_FOLDER PICTURES [NAME...]
# A tone of 700 Hz is spoken for 3 s, recorded and played again, and then the sound of the PC is measured. NAME: win98, win2000,
# winxp, default: all of them at the same time. Changes nothing in the images. Then look at the pictures: the recorder shows the wave.
emu=$1; images=$2; pictures=$3; shift 3
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "$pictures"
python3 -I - "$work/spoken.wav" <<'PY'
import math, struct, sys, wave
with wave.open(sys.argv[1], 'wb') as f:
    f.setparams((1, 2, 48000, 0, 'NONE', ''))
    f.writeframes(b''.join(struct.pack('<h', round(12000 * math.sin(2 * math.pi * 700 * n / 48000))) for n in range(4800)))
PY
click() { printf '%s\n' "touch $1 $2" "run 0.2" "touch $1 $2 1" "run 0.1" "touch $1 $2" "run 1"; }
one() {  # NAME, seconds until the desktop, the first button of the recorder, seconds and Hz of the result, emulator options
    local name=$1 start=$2 x=$3 y=$4 seconds=$5 hertz=$6; shift 6
    { printf '%s\n' "run $start" "key win+r" "run 3" 'type sndrec32\n' "run 8"
      click $((x + 204)) "$y"; echo "shot $pictures/$name-records.png"; echo "run 2"; click $((x + 153)) "$y"   # record, stop
      click "$x" "$y"; click $((x + 102)) "$y"                                                                  # to the beginning, play
      printf '%s\n' "shot $pictures/$name-plays.png" "run 4"; } |
        "$emu" "$images/$name-ready" --temporary --firmware "$src/firmware" --commands --microphone "$work/spoken.wav" --wav "$work/$name.wav" "$@" > "$work/$name.log" 2>&1
    python3 -I - "$work/$name.wav" <<'PY'      # only the last 5.5 s: before that, Windows says hello
import sys, wave
with wave.open(sys.argv[1], 'rb') as f: p = f.getparams(); data = f.readframes(p.nframes)[-4 * int(5.5 * 48000):]
with wave.open(sys.argv[1], 'wb') as f: f.setparams(p); f.writeframes(data)
PY
    if python3 "$src/tests/sound/check.py" "$work/$name.wav" $seconds $hertz $hertz 0.98 > "$work/$name.txt"; then echo "ok    $name: $(cat "$work/$name.txt")"; else echo "FAIL  $name: $(cat "$work/$name.txt" "$work/$name.log" | grep -v '^ok$')"; fi
}
# The cards put exactly 700 Hz into the memory of the PC. Windows 98 then adds one sample every 1/16 s, and Windows 2000 makes 222
# samples of 480 where 220.5 would be right, because its driver always records at 48000 Hz and the recorder wants 22050 Hz
for name in ${*:-win98 win2000 winxp}; do
    case $name in
        win98) one $name 60 145 241 3.25 699.5;;
        win2000) one $name 90 123 219 3.25 695.3;;
        winxp) one $name 100 58 168 3.0 700 --date 2008-06-03;;
    esac > "$work/$name.out" 2>&1 &
done
wait
cat "$work"/*.out
! grep -qv '^ok ' "$work"/*.out
