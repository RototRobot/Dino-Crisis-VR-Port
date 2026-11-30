r"""Paints a new texture for the low-poly Glock 19 model in the TTI Pit Viper pack's style: a small texture
of flat colours (charcoal slide, warm grey frame, orange stripes, a green front sight), drawn with point
filtering so the texels show. The colours come from where each texel lies on the gun, not from the model's
own texture, so this script fits that one model only (muzzle +z, top +y, about 1 unit long).

    python tools/glock_remix.py <model.glb> <out texture.png> [size]
    python tools/gun_convert.py <model.glb> <texture.png> gun.bin 0 0.103 -0.355

The anchor puts the controller where it holds the Pit Viper: under the slide's rear, at the top of the grip.
pack.ini: scale = 272 (the Pit Viper's length, so the muzzle flash and laser still start at the muzzle).
"""
import json
import struct
import sys

from PIL import Image

path, out = sys.argv[1:3]
SIZE = int(sys.argv[3]) if len(sys.argv) > 3 else 256

raw = open(path, 'rb').read()
jlen = struct.unpack_from('<I', raw, 12)[0]
G = json.loads(raw[20:20 + jlen])
blob = raw[20 + jlen + 8:]


def accessor(i):
    a = G['accessors'][i]
    v = G['bufferViews'][a['bufferView']]
    fmt, size = {5123: ('H', 2), 5125: ('I', 4), 5126: ('f', 4)}[a['componentType']]
    n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3}[a['type']]
    off = v.get('byteOffset', 0) + a.get('byteOffset', 0)
    stride = v.get('byteStride', size * n)
    return [struct.unpack_from('<%d%s' % (n, fmt), blob, off + k * stride) for k in range(a['count'])]


prim = G['meshes'][0]['primitives'][0]
P = accessor(prim['attributes']['POSITION'])
NRM = accessor(prim['attributes']['NORMAL'])
UV = accessor(prim['attributes']['TEXCOORD_0'])
IDX = [i[0] for i in accessor(prim['indices'])]

# The Pit Viper texture's colours.
SLIDE = (62, 62, 64)
SLIDE_TOP = (76, 76, 78)
SERRATION = (40, 40, 42)
FRAME = (124, 117, 114)
GRIP_A, GRIP_B = (58, 58, 60), (72, 72, 74)
DARK = (38, 38, 40)
ORANGE = (196, 128, 64)
GREEN = (110, 232, 30)
CELL = 0.012  # one "pixel" of pattern on the gun, about 3 mm


def paint(p, n):
    x, y, z = p
    cx, cy, cz = (int((c + 2.0) / CELL) for c in p)
    side = abs(n[0]) > 0.55
    if y > 0.338:  # sights
        return GREEN if z > 0.3 and side is False and abs(x) < 0.03 else DARK
    if y > 0.135:  # slide
        if side and (z < -0.33 or z > 0.36) and y > 0.17:
            return SERRATION if cz % 2 else SLIDE
        if side and 0.16 < y < 0.31 and 0.02 < z < 0.22:
            d = (z - 0.55 * (y - 0.16) - 0.02) % 0.1
            if d < 0.035:
                return ORANGE
        return SLIDE_TOP if n[1] > 0.75 else SLIDE
    if y < -0.3:  # magazine base
        return DARK
    if abs(x) < 0.026 and -0.02 < z < 0.085 and 0.0 < y < 0.105:  # trigger
        return DARK
    if side and z < -0.06 and y < 0.0 and z - 0.45 * y < 0.06:  # grip panel, stippled
        return GRIP_A if (cy + cz) % 2 else GRIP_B
    return FRAME


tex = [[None] * SIZE for _ in range(SIZE)]
for k in range(0, len(IDX), 3):
    t = IDX[k:k + 3]
    q = [(UV[i][0] * SIZE - 0.5, UV[i][1] * SIZE - 0.5) for i in t]
    nn = [sum(NRM[i][a] for i in t) for a in range(3)]
    ln = sum(c * c for c in nn) ** 0.5 or 1.0
    nn = [c / ln for c in nn]
    (x0, y0), (x1, y1), (x2, y2) = q
    den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
    hit = False
    if abs(den) > 1e-12:
        for ty in range(max(0, int(min(y0, y1, y2))), min(SIZE - 1, int(max(y0, y1, y2)) + 1) + 1):
            for tx in range(max(0, int(min(x0, x1, x2))), min(SIZE - 1, int(max(x0, x1, x2)) + 1) + 1):
                a = ((y1 - y2) * (tx - x2) + (x2 - x1) * (ty - y2)) / den
                b = ((y2 - y0) * (tx - x2) + (x0 - x2) * (ty - y2)) / den
                c = 1 - a - b
                if min(a, b, c) < -0.02:
                    continue
                p = [a * P[t[0]][j] + b * P[t[1]][j] + c * P[t[2]][j] for j in range(3)]
                tex[ty][tx] = paint(p, nn)
                hit = True
    if not hit:  # smaller than a texel: paint the one under its middle
        tx = min(SIZE - 1, max(0, int((x0 + x1 + x2) / 3 + 0.5)))
        ty = min(SIZE - 1, max(0, int((y0 + y1 + y2) / 3 + 0.5)))
        if tex[ty][tx] is None:
            tex[ty][tx] = paint([sum(P[i][j] for i in t) / 3 for j in range(3)], nn)

# Grow the painted texels into the gaps, so a texel at an island's edge never reads the background.
for _ in range(6):
    grown = [row[:] for row in tex]
    for ty in range(SIZE):
        for tx in range(SIZE):
            if tex[ty][tx] is None:
                for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    if 0 <= tx + dx < SIZE and 0 <= ty + dy < SIZE and tex[ty + dy][tx + dx]:
                        grown[ty][tx] = tex[ty + dy][tx + dx]
                        break
    tex = grown

im = Image.new('RGBA', (SIZE, SIZE))
im.putdata([(*(c or FRAME), 255) for row in tex for c in row])
im.save(out)
print('%dx%d texture from %d triangles' % (SIZE, SIZE, len(IDX) // 3))
