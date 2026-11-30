r"""Makes a texture to paint for a gun model that has none of its own (GLB, or OBJ).

    python tools/gun_uv_template.py <model.glb|model.obj> <out folder> [size] [split y]

Writes two files:
- texture.png       size x size (default 256): the texture the game uses. A start in the Pit Viper's flat
                    colours: charcoal above `split y` (the slide, in the mesh's own units, before its node's scale), warm grey below.
- uv_template.png   the same, four times the size, with every triangle's edges drawn in white: a guide for
                    painting. Paint texture.png (any power-of-two size up to 2048), then gun_convert.py.
"""
import json
import struct
import sys

from PIL import Image, ImageDraw

path, outdir = sys.argv[1:3]
SIZE = int(sys.argv[3]) if len(sys.argv) > 3 else 256
SPLIT = float(sys.argv[4]) if len(sys.argv) > 4 else None

tris = []  # (positions, uvs with v down the image)
if path.lower().endswith('.glb'):
    raw = open(path, 'rb').read()
    jlen = struct.unpack_from('<I', raw, 12)[0]
    G = json.loads(raw[20:20 + jlen])
    blob = raw[20 + jlen + 8:]

    def accessor(i):
        a = G['accessors'][i]
        v = G['bufferViews'][a['bufferView']]
        fmt, size = {5121: ('B', 1), 5123: ('H', 2), 5125: ('I', 4), 5126: ('f', 4)}[a['componentType']]
        n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3}[a['type']]
        off = v.get('byteOffset', 0) + a.get('byteOffset', 0)
        stride = v.get('byteStride', size * n)
        return [struct.unpack_from('<%d%s' % (n, fmt), blob, off + k * stride) for k in range(a['count'])]

    p = G['meshes'][0]['primitives'][0]
    P = accessor(p['attributes']['POSITION'])
    T = accessor(p['attributes']['TEXCOORD_0'])
    I = [i[0] for i in accessor(p['indices'])]
    tris = [([P[i] for i in I[k:k + 3]], [T[i] for i in I[k:k + 3]]) for k in range(0, len(I), 3)]
else:
    V, VT = [], []
    for line in open(path, encoding='utf-8'):
        q = line.split()
        if not q:
            continue
        if q[0] == 'v':
            V.append(tuple(map(float, q[1:4])))
        elif q[0] == 'vt':
            VT.append((float(q[1]), 1.0 - float(q[2])))
        elif q[0] == 'f':
            c = [[int(x) for x in f.split('/')[:2]] for f in q[1:]]
            for k in range(1, len(c) - 1):
                t = (c[0], c[k], c[k + 1])
                tris.append(([V[x[0] - 1] for x in t], [VT[x[1] - 1] for x in t]))

ys = [p[1] for P, _ in tris for p in P]
if SPLIT is None:
    SPLIT = min(ys) + 0.75 * (max(ys) - min(ys))
SLIDE, FRAME = (62, 62, 64, 255), (124, 117, 114, 255)

tex = Image.new('RGBA', (SIZE, SIZE), FRAME)
dr = ImageDraw.Draw(tex)
for P, T in tris:
    y = sum(p[1] for p in P) / 3
    dr.polygon([(u * SIZE, v * SIZE) for u, v in T], fill=SLIDE if y > SPLIT else FRAME)
tex.save(outdir + '/texture.png')

guide = tex.resize((SIZE * 4, SIZE * 4), Image.NEAREST)
dg = ImageDraw.Draw(guide)
for _, T in tris:
    q = [(u * SIZE * 4, v * SIZE * 4) for u, v in T]
    dg.line(q + q[:1], fill=(255, 255, 255, 255), width=1)
guide.save(outdir + '/uv_template.png')
print('%d triangles, texture %dx%d, slide above y %.4f' % (len(tris), SIZE, SIZE, SPLIT))
