"""Is this a picture of the Windows 98 desktop with nothing in front of it? desktop.py PICTURE.png (no Pillow needed)

The background is plain, or dark blue with the words "Windows 98" in a corner: now and then
Windows changes from the first to the second, as it seems by itself."""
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


def near(p, q): return all(abs(a - b) < 24 for a, b in zip(p, q))


middle = [pixel(width // 2 + dx * 20, height // 2 + dy * 20) for dx in range(-4, 5) for dy in range(-4, 5)]
background = max(sum(near(p, color) for p in middle) for color in ((85, 170, 170), (0, 128, 128), (0, 0, 128)))
bar = sum(near(pixel(x, height - 14), (192, 192, 192)) or near(pixel(x, height - 14), (198, 198, 198)) for x in range(width // 3, width - 90, 5))
ok = background >= len(middle) - 4 and bar > 40
if not ok: print(f'not the empty desktop: {width}x{height}, {background} of {len(middle)} points are background, taskbar {bar}')
sys.exit(0 if ok else 1)
