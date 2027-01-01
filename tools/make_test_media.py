#!/usr/bin/env python3
"""Makes test-floppy.img (1.44 MB, FAT12) and test-cd.iso (ISO 9660), each with one small text file HELLO.TXT.
Written by hand so that nothing has to be installed. Usage: make_test_media.py FOLDER [FILE]     FILE goes onto the floppy too"""
import pathlib
import struct
import sys

folder = sys.argv[1]


def floppy(files):
    d = bytearray(1474560)
    d[0:62] = b'\xEB\x3C\x90EMU386  ' + struct.pack('<HBHBHHBHHHII', 512, 1, 1, 2, 224, 2880, 0xF0, 9, 18, 2, 0, 0) \
        + struct.pack('<BBBI', 0, 0, 0x29, 0x12345678) + b'TEST FLOPPYFAT12   '
    d[510:512] = b'\x55\xAA'
    cluster, chain = 2, [0xFF0, 0xFFF]
    for n, (name, data) in enumerate(files):
        count = max(1, (len(data) + 511) // 512)
        at = 512 * 19 + 32 * n
        d[at:at + 32] = b''.join(x.upper().encode().ljust(w) for x, w in zip(name.split('.'), (8, 3))) + bytes([0x20]) + bytes(10) \
            + struct.pack('<HHHI', 0, 0x5C21, cluster, len(data))
        d[512 * (31 + cluster):512 * (31 + cluster) + len(data)] = data
        chain += [*range(cluster + 1, cluster + count), 0xFFF]
        cluster += count
    for n, v in enumerate(chain):  # 12 bits for each cluster
        for fat in (512, 512 * 10):
            at = fat + n * 3 // 2
            old, = struct.unpack('<H', d[at:at + 2])
            d[at:at + 2] = struct.pack('<H', old | (v << 4 if n & 1 else v))
    return d


def iso(text):
    def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)
    def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)
    date = bytes([126, 12, 31, 12, 0, 0, 0])

    def entry(name, sector, size, is_folder):
        e = bytes([0]) + both32(sector) + both32(size) + date + bytes([2 if is_folder else 0, 0, 0]) + both16(1) + bytes([len(name)]) + name
        e += b'' if len(name) & 1 else b'\0'
        return bytes([len(e) + 1]) + e
    # Sector 16: volume, 17: end of the list, 18/19: path tables, 20: root folder, 21: the file
    v = bytearray(2048)
    v[0:8] = b'\x01CD001\x01\x00'
    v[8:40] = b' ' * 32
    v[40:72] = b'TEST_CD'.ljust(32)
    v[80:88] = both32(200)
    v[120:132] = both16(1) + both16(1) + both16(2048)
    v[132:140] = both32(10)
    v[140:144] = struct.pack('<I', 18)
    v[148:152] = struct.pack('>I', 19)
    v[156:190] = entry(b'\0', 20, 2048, True)
    v[190:813] = b' ' * 623
    for at in (813, 830, 847, 864):
        v[at:at + 17] = b'2026123112000000\0' if at < 847 else b'0' * 16 + b'\0'
    v[881] = 1
    d = bytearray(200 * 2048)
    d[16 * 2048:17 * 2048] = v
    d[17 * 2048:17 * 2048 + 7] = b'\xFFCD001\x01'
    d[18 * 2048:18 * 2048 + 10] = b'\x01\0' + struct.pack('<IH', 20, 1) + b'\0\0'
    d[19 * 2048:19 * 2048 + 10] = b'\x01\0' + struct.pack('>IH', 20, 1) + b'\0\0'
    root = entry(b'\0', 20, 2048, True) + entry(b'\1', 20, 2048, True) + entry(b'HELLO.TXT;1', 21, len(text), False)
    d[20 * 2048:20 * 2048 + len(root)] = root
    d[21 * 2048:21 * 2048 + len(text)] = text
    return d


open(folder + '/test-floppy.img', 'wb').write(floppy([('hello.txt', b'Hello from the floppy\r\n')] + [(pathlib.Path(f).name, open(f, 'rb').read()) for f in sys.argv[2:]]))
open(folder + '/test-cd.iso', 'wb').write(iso(b'Hello from the CD\r\n'))
