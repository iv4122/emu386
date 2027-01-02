#!/bin/bash
# Does Windows XP install the USB camera by itself and show its picture? camera.sh EMU386 IMAGES_FOLDER PICTURES
# About two minutes. Changes nothing in the image. The camera shows colored bars and a white square that moves.
emu=$1; images=$2; pictures=$3
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "$pictures"
printf '%s\n' "run 90" "stick camera" "run 240" "key win+r" "run 3" 'type ::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\n' "run 20" "shot $pictures/camera-found.png" \
    "touch 317 467" "run 0.2" "touch 317 467 1" "run 0.06" "touch 317 467" "run 0.06" "touch 317 467 1" "run 0.06" "touch 317 467" "run 15" "shot $pictures/camera-1.png" usb "run 10" "shot $pictures/camera-2.png" usb \
    "key alt+f4" "run 3" usb "stick none" "run 5" "shot $pictures/camera-gone.png" |
    "$emu" "$images/winxp-ready" --temporary --firmware "$src/firmware" --commands --date 2008-06-03 > "$work/log" 2>&1
python3 -I - "$work/log" "$pictures" <<'PY' || { grep -v '^ok$' "$work/log"; exit 1; }
import re, struct, sys, zlib
def read(name):  # a PNG with 3 bytes for each pixel
    with open(f'{sys.argv[2]}/{name}.png', 'rb') as f: data = f.read()
    w, h = struct.unpack('>II', data[16:24])
    at, packed = 8, b''
    while at < len(data):
        size, kind = struct.unpack('>I4s', data[at:at + 8])
        if kind == b'IDAT': packed += data[at + 8:at + 8 + size]
        at += size + 12
    raw, rows, before = zlib.decompress(packed), [], bytearray(3 * w)
    for y in range(h):
        kind, row = raw[y * (3 * w + 1)], bytearray(raw[y * (3 * w + 1) + 1:(y + 1) * (3 * w + 1)])
        for n in range(3 * w):
            if kind == 1: row[n] = row[n] + (row[n - 3] if n > 2 else 0) & 255
            elif kind == 2: row[n] = row[n] + before[n] & 255
            elif kind: sys.exit(f'PNG filter {kind}')
        rows.append(row); before = row
    return lambda x, y: tuple(rows[y][3 * x:3 * x + 3])
failed = 0
def check(ok, what):
    global failed
    print('ok   ' if ok else 'FAIL ', what); failed += not ok
with open(sys.argv[1]) as f: states = re.findall(r'socket 2: camera, in use, address \d+, (.*), (\d+) pictures sent', f.read())
check(len(states) == 3, 'Windows XP has a driver for the camera')
if len(states) < 3: sys.exit(1)
count = int(states[1][1]) - int(states[0][1])
check(states[1][0] == 'sends 320x240 JPEG' and 290 <= count <= 310, f'a window of Windows shows it: {states[1][0]}, {count} pictures in 10 s')
check(states[2][0] == 'off', 'off when the window is closed')
bars = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0), (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]
places = []
for name in 'camera-1', 'camera-2':
    at = read(name)
    left = min(x for x in range(250, 500) if at(x, 200) != (255, 255, 255) or at(x, 170) != (255, 255, 255))  # the white bar is not quite white
    seen = [at(left + 20 + 40 * n, 170) for n in range(8)]
    check(all(max(abs(a - b) for a, b in zip(s, b_)) < 8 for s, b_ in zip(seen, bars)), f'the eight colors in {name}.png')
    places.append([x - left for x in range(left + 41, left + 320) if min(at(x, 277)) > 240])
check(places[0] != places[1] and 20 < len(places[0]) < 45, f'the square has moved from {places[0][:1]} to {places[1][:1]}')
sys.exit(failed > 0)
PY
