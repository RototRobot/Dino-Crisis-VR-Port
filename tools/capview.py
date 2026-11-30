# Projects a capture frame's recovered view-space triangles (painter by depth) for comparing with an eye shot.
import sys, re, random
from PIL import Image, ImageDraw
cap, a, b, out, f = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4], float(sys.argv[5])
L = open(cap, errors='replace').read().splitlines()[a-1:b]
draws = []; cur = None
for k, l in enumerate(L):
    if l.startswith('DrawPrimitiveUP('):
        cur = {'line': a+k, 'v': [], 'vr': '', 'tex': ''}; draws.append(cur)
    elif cur is not None:
        m = re.match(r'\s+v\d+: view=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)', l)
        if m: cur['v'].append(tuple(float(x) for x in m.groups()))
        elif l.strip().startswith('vr:'): cur['vr'] = l.strip()
        elif l.strip().startswith('state:'): cur['tex'] = l.split('tex0=')[1][:12]
N = 1514; cx = cy = N/2
tris = []
for i, dr in enumerate(draws):
    for t in range(0, len(dr['v'])//3*3, 3):
        tri = dr['v'][t:t+3]
        if min(v[2] for v in tri) <= 50: continue
        tris.append((max(v[2] for v in tri), i, t//3, tri))
tris.sort(reverse=True)
img = Image.new('RGB', (N, N), (60, 0, 60)); d = ImageDraw.Draw(img)
random.seed(1); cols = {}
for zmax, i, t, tri in tris:
    if i not in cols: cols[i] = (random.randint(60, 255), random.randint(60, 255), random.randint(60, 255))
    d.polygon([(cx + f*v[0]/v[2], cy + f*v[1]/v[2]) for v in tri], fill=cols[i], outline=(0, 0, 0))
for i in range(len(draws)):
    pass
img.save(out)
with open(out + '.txt', 'w') as fo:
    for i, dr in enumerate(draws): fo.write('%d line %d tex %s %s colour %s\n' % (i, dr['line'], dr['tex'], dr['vr'][:120], cols.get(i)))
print(len(draws), len(tris))
