"""Puts many screen pictures on one sheet, for a quick look: contact_sheet.py SHEET.png PICTURE.png... (needs Pillow)"""
import glob
import sys

from PIL import Image

files = sorted(f for pattern in sys.argv[2:] for f in glob.glob(pattern))
if not files:
    sys.exit("no pictures")
width, height, columns = 620, 345, 3
sheet = Image.new("RGB", (columns * width, (len(files) + columns - 1) // columns * height), (90, 90, 90))
for n, f in enumerate(files):
    with Image.open(f) as picture:
        sheet.paste(picture.convert("RGB").resize((width - 8, height - 8), Image.LANCZOS), (n % columns * width, n // columns * height))
sheet.quantize(256, dither=Image.Dither.NONE).save(sys.argv[1], optimize=True)
print(sys.argv[1], len(files), "pictures")
