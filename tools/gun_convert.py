r"""Turns a gun model (OBJ or GLB, with one PNG texture) into the file the mod loads.

    python tools/gun_convert.py <model.obj|model.glb> <texture.png> <out gun.bin> [anchor x y z]

A GLB's first mesh is used with its node's scale, rotation and translation, and its vertex normals.

The model: muzzle along +z, top along +y. A model has its own licence, so the file goes in a
pack folder in the game, mods\player\pistol\<pack>\gun.bin, never into the mod.

File, little endian: 'DCGN', u32 triangles, u32 texture width, u32 height, float anchor[3] (the
middle of the grip, held at the controller), then per triangle float p[9], uv[6], normal[3],
then the texture, BGRA, top row first.
"""
import json
import struct
import sys

from PIL import Image

obj, png, out = sys.argv[1:4]
V, T, N, tris = [], [], [], []


def glb(path):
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
    node = next((nd for nd in G.get('nodes', []) if nd.get('mesh') == 0), {})
    sc = node.get('scale', [1, 1, 1])
    qx, qy, qz, qw = node.get('rotation', [0, 0, 0, 1])
    tr = node.get('translation', [0, 0, 0])

    def rot(v):  # v rotated by the node's quaternion
        cx, cy, cz = qy * v[2] - qz * v[1], qz * v[0] - qx * v[2], qx * v[1] - qy * v[0]
        cx, cy, cz = cx + qw * v[0], cy + qw * v[1], cz + qw * v[2]
        return (v[0] + 2 * (qy * cz - qz * cy), v[1] + 2 * (qz * cx - qx * cz), v[2] + 2 * (qx * cy - qy * cx))

    V.extend(tuple(a + b for a, b in zip(rot([v[k] * sc[k] for k in range(3)]), tr))
             for v in accessor(p['attributes']['POSITION']))
    N.extend(rot([n[k] / sc[k] for k in range(3)]) for n in accessor(p['attributes']['NORMAL']))
    # glTF's v already runs down the image; stored flipped so the OBJ path's 1 - v undoes it.
    T.extend((u, 1.0 - v) for u, v in accessor(p['attributes']['TEXCOORD_0']))
    idx = [i[0] + 1 for i in accessor(p['indices'])]
    for k in range(0, len(idx), 3):
        tris.append(tuple([i, i, i] for i in idx[k:k + 3]))


for line in (open(obj, encoding='utf-8') if not obj.lower().endswith('.glb') else []):
    p = line.split()
    if not p:
        continue
    if p[0] == 'v':
        V.append(tuple(map(float, p[1:4])))
    elif p[0] == 'vt':
        T.append(tuple(map(float, p[1:3])))
    elif p[0] == 'vn':
        N.append(tuple(map(float, p[1:4])))
    elif p[0] == 'f':
        c = [[int(x) for x in f.split('/')] for f in p[1:]]
        for k in range(1, len(c) - 1):
            tris.append((c[0], c[k], c[k + 1]))

if obj.lower().endswith('.glb'):
    glb(obj)

anchor = [float(x) for x in sys.argv[4:7]] if len(sys.argv) > 4 else [0.0, -0.2, -0.77]

im = Image.open(png).convert('RGBA')
w, h = im.size
bgra = bytearray(im.tobytes())
bgra[0::4], bgra[2::4] = bgra[2::4], bgra[0::4]

with open(out, 'wb') as f:
    f.write(b'DCGN' + struct.pack('<III3f', len(tris), w, h, *anchor))
    for t in tris:
        for c in t:
            f.write(struct.pack('<3f', *V[c[0] - 1]))
        for c in t:
            u, v = T[c[1] - 1]
            f.write(struct.pack('<2f', u, 1.0 - v))
        n = [sum(N[c[2] - 1][a] for c in t) for a in range(3)]
        ln = sum(x * x for x in n) ** 0.5 or 1.0
        f.write(struct.pack('<3f', *(x / ln for x in n)))
    f.write(bgra)
print('%d triangles, texture %dx%d, anchor (%.3f %.3f %.3f)' % (len(tris), w, h, *anchor))
