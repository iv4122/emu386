"""Packs an image folder into one .zip that the app can import ("Import a disk"): python tools/pack_image.py images/win98-test OUT.zip
A paused session and the picture stay out. An image with Windows contains your product key: keep the .zip private too."""
import pathlib
import sys
import zipfile

folder, out = pathlib.Path(sys.argv[1]), sys.argv[2]
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as z:
    for name in ('machine.json', 'disk.img', 'changes.emu'):
        if not (folder / name).is_file(): continue
        with open(folder / name, 'rb') as file, z.open(name, 'w', force_zip64=True) as to:
            while block := file.read(1 << 20): to.write(block)
print(f'{out}: {pathlib.Path(out).stat().st_size >> 20} MB')
