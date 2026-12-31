"""Did Windows shut the first partition of this disk image down cleanly? Prints where the partition starts, in bytes. fat32.py DISK.img"""
import struct
import sys

with open(sys.argv[1], 'rb') as disk:
    first = struct.unpack('<I', disk.read(512)[454:458])[0] * 512
    disk.seek(first)
    boot = disk.read(512)
    if boot[82:87] != b'FAT32': print('no FAT32 partition'); sys.exit(1)
    disk.seek(first + struct.unpack('<H', boot[14:16])[0] * 512)
    mark = struct.unpack('<II', disk.read(8))[1]
    if not mark & 0x08000000: print('not shut down cleanly'); sys.exit(1)
    if not mark & 0x04000000: print('Windows has seen a disk error'); sys.exit(1)
    print(first)
