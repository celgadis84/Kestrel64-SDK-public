"""Sheet of A|B screenshot pairs (build/ab/a_<n>.png | b_<n>.png), one row per example.
Usage: t3d_pair.py out.png name...  """
import os, sys
from PIL import Image, ImageDraw
D = os.path.join(os.path.dirname(__file__), '..', 'build', 'ab')
out, names = sys.argv[1], sys.argv[2:]
rows = []
for n in names:
    a, b = (Image.open(os.path.join(D, f'{s}_{n}.png')).convert('RGB').resize((320, 240)) for s in 'ab')
    r = Image.new('RGB', (644, 252), (40, 40, 40))
    r.paste(a, (0, 12)); r.paste(b, (324, 12))
    ImageDraw.Draw(r).text((2, 0), n + '   A=libdragon | B=k64', fill=(255, 255, 0))
    rows.append(r)
sheet = Image.new('RGB', (644, 252 * len(rows)))
for i, r in enumerate(rows):
    sheet.paste(r, (0, 252 * i))
sheet.save(out)
