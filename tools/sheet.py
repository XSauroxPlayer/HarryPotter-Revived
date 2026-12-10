"""Contact sheet of the frames a test run saved: python tools/sheet.py <shots folder> <out.png> [columns]"""
import glob
import os
import sys

from PIL import Image, ImageDraw

files = sorted(f for f in glob.glob(os.path.join(sys.argv[1], '*.bmp')) if os.path.basename(f)[:-4].isdigit())
cols = int(sys.argv[3]) if len(sys.argv) > 3 else 5
w, h = 320, 240
if not files:
    sys.exit('no frames in ' + sys.argv[1])
sheet = Image.new('RGB', (w * cols, h * ((len(files) + cols - 1) // cols)))
for i, f in enumerate(files):
    im = Image.open(f).convert('RGB').resize((w, h))
    ImageDraw.Draw(im).text((4, 4), os.path.basename(f)[:-4], fill=(255, 0, 255))
    sheet.paste(im, ((i % cols) * w, (i // cols) * h))
sheet.save(sys.argv[2])
print('%s: %d frames' % (sys.argv[2], len(files)))
