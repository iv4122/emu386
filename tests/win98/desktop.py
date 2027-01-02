"""Is this a picture of the desktop of Windows 98, 2000 or XP with nothing in front of it? desktop.py PICTURE.png (no Pillow needed)
With "cpu-z" after the picture: is the window of CPU-Z in the middle of it, and nothing else?

The background is plain, or dark blue with the words "Windows 98" in a corner: now and then
Windows changes from the first to the second, as it seems by itself.
XP has a picture there, blue sky over a green hill, and is known by its blue taskbar."""
import struct
import sys
import zlib

data = open(sys.argv[1], 'rb').read()
at, packed, palette = 8, b'', b''
while at < len(data):
    size, kind = struct.unpack('>I4s', data[at:at + 8])
    body = data[at + 8:at + 8 + size]
    if kind == b'IHDR': width, height, depth, color = struct.unpack('>IIBB', body[:10])
    if kind == b'PLTE': palette = body
    if kind == b'IDAT': packed += body
    at += size + 12
channels = {2: 3, 3: 1, 6: 4}[color]
raw, stride = zlib.decompress(packed), width * channels
rows, before = [], bytearray(stride)
for y in range(height):
    kind, row = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
    for x in range(stride):
        a = row[x - channels] if x >= channels else 0
        b, c = before[x], before[x - channels] if x >= channels else 0
        p = a + b - c
        near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
        row[x] = (row[x] + (0, a, b, (a + b) // 2, near)[kind]) & 255
    rows.append(row)
    before = row


def pixel(x, y):
    v = rows[y][x * channels:x * channels + channels]
    return tuple(palette[v[0] * 3:v[0] * 3 + 3]) if color == 3 else tuple(v[:3])


BACKGROUNDS = (85, 170, 170), (0, 128, 128), (0, 0, 128), (58, 110, 165)


def near(p, q): return all(abs(a - b) < 24 for a, b in zip(p, q))


def sky(p): return p[2] > p[0] and p[2] >= p[1]
def grass(p): return p[1] >= p[0] and p[1] >= p[2] + 20


if sum(near(pixel(x, height - 14), (33, 93, 222)) for x in range(width * 3 // 5, width - 100, 5)) > 10:  # XP
    if sys.argv[2:] == ['cpu-z']:
        x, y = width // 2, height // 2 - 14
        window = sum(near(pixel(x + side * 196, y + dy), (236, 233, 216)) for side in (-1, 1) for dy in range(-160, 180, 10))
        around = sum(sky(p) or grass(p) for p in (pixel(x + 212, y + dy) for dy in range(-160, 180, 10)))
        ok = window > 64 and around > 30
        if not ok: print(f'not the window of CPU-Z: {window} of 68 points are in the window, {around} of 34 around it')
        sys.exit(0 if ok else 1)
    columns = range(width // 2 - 160, width // 2 + 161, 16)
    above = [sky(pixel(x, y * height // 600)) for x in columns for y in range(40, 290, 10)]
    below = [grass(pixel(x, y * height // 600)) for x in columns for y in range(345, 545, 10)]
    ok = sum(above) >= len(above) * .95 and sum(below) >= len(below) * .9  # a balloon over the taskbar is allowed
    if not ok: print(f'not the empty desktop: {width}x{height}, {sum(above)} of {len(above)} points are sky, {sum(below)} of {len(below)} are grass')
    sys.exit(0 if ok else 1)

if sys.argv[2:] == ['cpu-z']:
    x, y = width // 2, height // 2 - 14
    gray = sum(near(pixel(x + side * 198, y + dy), (192, 192, 192)) for side in (-1, 1) for dy in range(-160, 180, 10))
    around = max(sum(near(pixel(x + 212, y + dy), color) for dy in range(-160, 180, 10)) for color in BACKGROUNDS)  # left of it can be icons
    ok = gray > 64 and around > 32
    if not ok: print(f'not the window of CPU-Z: {gray} of 68 points are in the window, {around} of 34 around it')
    sys.exit(0 if ok else 1)

middle = [pixel(width // 2 + dx * 20, height // 2 + dy * 20) for dx in range(-4, 5) for dy in range(-4, 5)]
background = max(sum(near(p, color) for p in middle) for color in BACKGROUNDS)
bar = sum(near(pixel(x, height - 14), (192, 192, 192)) or near(pixel(x, height - 14), (198, 198, 198)) or near(pixel(x, height - 14), (212, 208, 200)) for x in range(width // 3, width - 90, 5))
ok = background >= len(middle) - 4 and bar > 40
if not ok: print(f'not the empty desktop: {width}x{height}, {background} of {len(middle)} points are background, taskbar {bar}')
sys.exit(0 if ok else 1)
