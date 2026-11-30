# Overlays the capture frame's view triangles (wireframe) on an eye of a shot.
import sys, re
from PIL import Image, ImageDraw
cap, a, b, shot, eye, f, cx, cy, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4], int(sys.argv[5]), float(sys.argv[6]), float(sys.argv[7]), float(sys.argv[8]), sys.argv[9]
only = set(int(x) for x in sys.argv[10].split(',')) if len(sys.argv) > 10 else None
L = open(cap, errors='replace').read().splitlines()[a-1:b]
draws = []; cur = None
for l in L:
    if l.startswith('DrawPrimitiveUP('): cur = []; draws.append(cur)
    elif cur is not None:
        m = re.match(r'\s+v\d+: view=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)', l)
        if m: cur.append(tuple(float(x) for x in m.groups()))
im = Image.open(shot).convert('RGB'); im = im.crop((eye*1514, 0, eye*1514+1514, 1514)); d = ImageDraw.Draw(im)
for i, dr in enumerate(draws):
    if only and i not in only: continue
    for t in range(len(dr)//3):
        tri = dr[3*t:3*t+3]
        if min(v[2] for v in tri) <= 50: continue
        d.polygon([(cx + f*v[0]/v[2], cy + f*v[1]/v[2]) for v in tri], outline=(255, 255, 0) if not only else (0,255,0))
im.save(out)
