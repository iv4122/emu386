#!/usr/bin/env python3
"""Makes a CD image (ISO 9660, one folder) from a few files, to bring programs into a guest. Nothing has to be installed.
Usage: make_cd.py NEW.iso LABEL FILE[=NAME]...     names have up to 8+3 characters: A-Z 0-9 _"""
import re
import struct
import sys
import zlib

SECTOR = 2048


def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)
def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)


def entry(name, sector, size, is_folder):
    e = both32(sector) + both32(size) + bytes([126, 1, 1, 0, 0, 0, 0]) + bytes([2 if is_folder else 0, 0, 0]) + both16(1)
    e = bytes([0]) + e + bytes([len(name)]) + name + (b'' if len(name) & 1 else b'\0')
    return bytes([len(e) + 1]) + e


def make(label, files):
    # Sector 16: volume, 17: end of the list, 18/19: path tables, 20: folder, then the files
    listing = entry(b'\0', 20, SECTOR, True) + entry(b'\1', 20, SECTOR, True)
    at, body = 21, b''
    for name, data in sorted(files.items()):
        listing += entry(name.encode() + b';1', at, len(data), False)
        body += data + bytes(-len(data) % SECTOR)
        at += (len(data) + SECTOR - 1) // SECTOR
    if len(listing) > SECTOR:
        sys.exit('too many files')
    at = max(at, 200)  # some drives do not like very short CDs
    number = b'%08X' % zlib.crc32(listing + body)  # so that Windows does not take two CDs for the same one after a change
    volume = b'\x01CD001\x01\0' + b' ' * 32 + label.encode().ljust(32) + bytes(8) + both32(at) + bytes(32) + both16(1) + both16(1) + both16(SECTOR)
    volume += both32(10) + struct.pack('<II', 18, 0) + struct.pack('>II', 19, 0) + entry(b'\0', 20, SECTOR, True) + number.ljust(623)
    volume += (b'2026010100000000' + b'\0') * 2 + (b'0' * 16 + b'\0') * 2 + b'\x01'
    path = lambda order: b'\x01\0' + struct.pack(order + 'IH', 20, 1) + b'\0\0'
    head = [volume, b'\xFFCD001\x01', path('<'), path('>'), listing]
    disc = bytes(16 * SECTOR) + b''.join(s.ljust(SECTOR, b'\0') for s in head) + body
    return disc.ljust(at * SECTOR, b'\0')


if __name__ == '__main__':
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    contents = {}
    for argument in sys.argv[3:]:
        source, _, name = argument.partition('=')
        name = (name or re.split(r'[\\/]', source)[-1]).upper()
        if not re.fullmatch(r'[A-Z0-9_]{1,8}(\.[A-Z0-9_]{1,3})?', name) or name in contents:
            sys.exit(f'{name}: not a possible name, or there twice')
        contents[name] = open(source, 'rb').read()
    open(sys.argv[1], 'wb').write(make(re.sub('[^A-Z0-9_]', '_', sys.argv[2].upper())[:32], contents))
