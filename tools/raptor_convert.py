r"""Turns a rigged raptor model (GLB) into the file the mod loads for the game's raptors.

    python tools/raptor_convert.py <model.glb> <out creature.bin> [preview.png]

An optional add-on, as a model has its own licence: the file goes in a pack folder in the game,
mods\enemy\raptor\<pack>\creature.bin, never into the mod. Textures: the GLB's own, else a PNG named
after each material next to the GLB (as Blender writes them with images left out).

The model's joints are mapped by name onto the game raptor's 21 bones (rest offsets from the log's
"character:" lines, 2026-11-03); the names are those of the PBR velociraptor rig, another rig needs its
own tables. Coordinates become the game's rest space: x its right, y down, z forward, game units.
Each game bone turns the model's limb onto its own rest direction, and stretches it a little toward the
game's length (within STRETCH), so the joints meet.

File, little endian: 'DCBM', u32 version 3, joints, vertices, indices, batches, textures; then:
joints: i32 parent (-1), i32 bone, i32 group (0), float pivot[3], c[9], axis[3], curl;
vertices: float p[3], n[3], uv[2], u8 joint[4], float weight[4], heaviest first;
batches: u32 first index, index count, texture, flags (1 alpha test);
indices: u16; textures: u32 width, height, then BGRA, top row first. No SOFT block.
"""
import io
import json
import os
import struct
import sys

from PIL import Image, ImageDraw

SCALE = 1120.0  # game units per model unit, from the legs (hip to ball: game 1097 down, model 0.975)
STRETCH = (0.8, 1.25)

# The game raptor's bones at rest: parent, offset (x its right, y down, z forward).
PARENT = [-1, 0, 1, 2, 3, 1, 5, 1, 7, 0, 9, 10, 11, 0, 13, 14, 15, 0, 17, 18, 19]
OFFSET = [(-3, -995, -5), (0, -72, 149), (0, -59, 494), (0, -328, 231), (0, 108, 273), (-207, 10, 380),
          (-20, 474, 106), (207, 10, 380), (20, 474, 106), (-201, -23, -71), (11, 417, 125), (26, 321, -342),
          (-24, 359, 113), (0, -76, -256), (0, -43, -699), (0, -23, -624), (0, -35, -616), (200, -23, -71),
          (-11, 417, 125), (-26, 321, -342), (24, 359, 113)]
# 0 hips, 1 chest, 2 neck, 3 head, 4 jaw, 5-6 left arm, 7-8 right arm, 9-12 left leg (thigh, shin,
# ankle, foot), 13-16 tail, 17-20 right leg. In the game its right is +x; in the model's GLB it is -x.
BONE = {'Root': 0, 'Spine_1': 0, 'Pelvis.L': 0, 'Pelvis.R': 0, 'Hip.L': 0, 'Hip.R': 0,
        'Spine_2': 1, 'Spine_3': 1, 'Breast.L': 1, 'Breast.R': 1,
        'Neck_1': 2, 'Neck_2': 2, 'Neck_3': 2, 'Head': 3, 'Eye.L': 3, 'Eye.R': 3,
        'Jaw_1': 4, 'Jaw_2': 4, 'Tongue_1': 4, 'Tongue_2': 4, 'Tongue_3': 4, 'Tongue_4': 4,
        'Shoulder.L': 5, 'UpperArm.L': 5, 'LowerArm.L': 6, 'Hand.L': 6,
        'Shoulder.R': 7, 'UpperArm.R': 7, 'LowerArm.R': 8, 'Hand.R': 8,
        'Thigh.L': 9, 'UpperLeg.L': 9, 'LowerLeg.L': 10, 'Ankle.L': 11, 'Foot.L': 12,
        'Thigh.R': 17, 'UpperLeg.R': 17, 'LowerLeg.R': 18, 'Ankle.R': 19, 'Foot.R': 20,
        'Tail_1': 13, 'Tail_2': 13, 'Tail_3': 14, 'Tail_4': 14, 'Tail_5': 15, 'Tail_6': 15, 'Tail_7': 15,
        'Tail_8': 15, 'Tail_9': 16, 'Tail_10': 16}
PIVOT = {0: 'Spine_1', 1: 'Spine_2', 2: 'Neck_1', 3: 'Head', 4: 'Jaw_1', 5: 'UpperArm.L', 6: 'LowerArm.L',
         7: 'UpperArm.R', 8: 'LowerArm.R', 9: 'UpperLeg.L', 10: 'LowerLeg.L', 11: 'Ankle.L', 12: 'Foot.L',
         13: 'Tail_1', 14: 'Tail_3', 15: 'Tail_5', 16: 'Tail_9', 17: 'UpperLeg.R', 18: 'LowerLeg.R',
         19: 'Ankle.R', 20: 'Foot.R'}
# A bone's direction: the model's pivot to this joint, onto the game's offset of that child.
# Bones not listed keep their parent's turn (the end bones: jaw, hands, feet, tail tip).
LIMB = {1: ('Neck_1', 2), 2: ('Head', 3), 3: ('Jaw_1', 4), 5: ('LowerArm.L', 6), 7: ('LowerArm.R', 8),
        9: ('LowerLeg.L', 10), 10: ('Ankle.L', 11), 11: ('Foot.L', 12), 13: ('Tail_3', 14), 14: ('Tail_5', 15),
        15: ('Tail_9', 16), 17: ('LowerLeg.R', 18), 18: ('Ankle.R', 19), 19: ('Foot.R', 20)}

path, out = sys.argv[1:3]
preview = sys.argv[3] if len(sys.argv) > 3 else None
raw = open(path, 'rb').read()
jlen = struct.unpack_from('<I', raw, 12)[0]
G = json.loads(raw[20:20 + jlen])
blob = raw[20 + jlen + 8:]
N = G['nodes']
parent = {c: i for i, nd in enumerate(N) for c in nd.get('children', [])}
SIZE = {5120: ('b', 1), 5121: ('B', 1), 5122: ('h', 2), 5123: ('H', 2), 5125: ('I', 4), 5126: ('f', 4)}
COUNT = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}


def accessor(i):
    a = G['accessors'][i]
    v = G['bufferViews'][a['bufferView']]
    fmt, size = SIZE[a['componentType']]
    n = COUNT[a['type']]
    off = v.get('byteOffset', 0) + a.get('byteOffset', 0)
    stride = v.get('byteStride', size * n)
    vals = [struct.unpack_from('<%d%s' % (n, fmt), blob, off + k * stride) for k in range(a['count'])]
    if a.get('normalized') and fmt in 'BH':
        top = 255.0 if fmt == 'B' else 65535.0
        vals = [tuple(x / top for x in v) for v in vals]
    return vals


def inv(m):
    a = m
    c = [[a[1][1] * a[2][2] - a[1][2] * a[2][1], a[0][2] * a[2][1] - a[0][1] * a[2][2], a[0][1] * a[1][2] - a[0][2] * a[1][1]],
         [a[1][2] * a[2][0] - a[1][0] * a[2][2], a[0][0] * a[2][2] - a[0][2] * a[2][0], a[0][2] * a[1][0] - a[0][0] * a[1][2]],
         [a[1][0] * a[2][1] - a[1][1] * a[2][0], a[0][1] * a[2][0] - a[0][0] * a[2][1], a[0][0] * a[1][1] - a[0][1] * a[1][0]]]
    d = a[0][0] * c[0][0] + a[0][1] * c[1][0] + a[0][2] * c[2][0]
    r = [[c[i][j] / d for j in range(3)] for i in range(3)]
    t = [-sum(r[i][j] * a[j][3] for j in range(3)) for i in range(3)]
    return [r[i] + [t[i]] for i in range(3)] + [[0, 0, 0, 1]]


def sub(a, b):
    return [a[i] - b[i] for i in range(3)]


def dot(a, b):
    return sum(a[i] * b[i] for i in range(3))


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def unit(a):
    n = dot(a, a) ** 0.5
    return [x / n for x in a]


def between(a, b):
    a, b = unit(a), unit(b)
    v = cross(a, b)
    c = dot(a, b)
    k = 1.0 / (1.0 + c)
    return [[v[0] * v[0] * k + c, v[0] * v[1] * k - v[2], v[0] * v[2] * k + v[1]],
            [v[1] * v[0] * k + v[2], v[1] * v[1] * k + c, v[1] * v[2] * k - v[0]],
            [v[2] * v[0] * k - v[1], v[2] * v[1] * k + v[0], v[2] * v[2] * k + c]]


def rest(p):
    """Model bind space to the game's rest space."""
    return [-p[0] * SCALE, -p[1] * SCALE, p[2] * SCALE]


bind = {}
for skin in G['skins']:
    ibm = accessor(skin['inverseBindMatrices'])
    for k, j in enumerate(skin['joints']):
        m = ibm[k]
        bind[j] = inv([[m[c * 4 + r] for c in range(4)] for r in range(4)])
byName = {N[j]['name']: j for j in bind}
missing = [n for n in list(BONE) + list(PIVOT.values()) if n not in byName]
assert not missing, 'joints not in the model: %s' % missing


def pos(name):
    return rest([bind[byName[name]][i][3] for i in range(3)])


C = [None] * 21
for b in range(21):
    if b in LIMB:
        to, kid = LIMB[b]
        d = sub(pos(to), pos(PIVOT[b]))
        R = between(d, OFFSET[kid])
        k = min(STRETCH[1], max(STRETCH[0], dot(OFFSET[kid], OFFSET[kid]) ** 0.5 / dot(d, d) ** 0.5))
        if b == 3:
            k = 1.0  # the head's hinge to the jaw is not its length
        C[b] = [[x * k for x in row] for row in R]
    elif PARENT[b] < 0:
        C[b] = [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
    else:
        C[b] = C[PARENT[b]]
for b in range(21):
    s = sum(x * x for x in C[b][0]) ** 0.5
    print('bone %2d pivot %-11s stretch %.2f' % (b, PIVOT[b], s))
joints = [{'bone': b, 'pivot': pos(PIVOT[b]), 'c': C[b]} for b in range(21)]


def mapped(node):
    n = node
    while n is not None:
        name = N[n].get('name', '')
        if name in BONE:
            return BONE[name]
        n = parent.get(n)
    return 0


folder = os.path.dirname(os.path.abspath(path))
images, imageOf = [], {}


def texture(mat):
    """The batch's texture index, loading it on first use."""
    m = G['materials'][mat]
    key = m.get('name', str(mat))
    if key in imageOf:
        return imageOf[key]
    tex = m.get('pbrMetallicRoughness', {}).get('baseColorTexture')
    if tex and 'images' in G and 'bufferView' in G['images'][G['textures'][tex['index']]['source']]:
        v = G['bufferViews'][G['images'][G['textures'][tex['index']]['source']]['bufferView']]
        im = Image.open(io.BytesIO(blob[v.get('byteOffset', 0):v.get('byteOffset', 0) + v['byteLength']]))
    else:
        im = Image.open(os.path.join(folder, key + '.png'))
    im = im.convert('RGBA')
    b = bytearray(im.tobytes())
    b[0::4], b[2::4] = b[2::4], b[0::4]
    images.append((im.size, b))
    imageOf[key] = len(images) - 1
    print('texture %s %dx%d' % (key, im.size[0], im.size[1]))
    return imageOf[key]


verts, batches, indices = [], [], []
for i, nd in enumerate(N):
    if 'mesh' not in nd or 'skin' not in nd:
        continue
    jl = G['skins'][nd['skin']]['joints']
    for prim in G['meshes'][nd['mesh']]['primitives']:
        a = prim['attributes']
        P, Nrm, UV = accessor(a['POSITION']), accessor(a['NORMAL']), accessor(a['TEXCOORD_0'])
        Js, Ws = accessor(a['JOINTS_0']), accessor(a['WEIGHTS_0'])
        base = len(verts)
        for k in range(len(P)):
            w = {}
            for q in range(4):
                if Ws[k][q] > 0:
                    j = mapped(jl[Js[k][q]])
                    w[j] = w.get(j, 0.0) + Ws[k][q]
            top = sorted(w.items(), key=lambda t: -t[1])[:4] or [(0, 1.0)]
            t = sum(x[1] for x in top)
            n = Nrm[k]
            verts.append((rest(P[k]), [-n[0], -n[1], n[2]], UV[k], [x[0] for x in top], [x[1] / t for x in top]))
        idx = accessor(prim['indices'])
        batches.append((len(indices), len(idx), texture(prim['material']), 0))
        indices.extend(x[0] + base for x in idx)

assert len(verts) < 65536
with open(out, 'wb') as f:
    f.write(b'DCBM' + struct.pack('<6I', 3, len(joints), len(verts), len(indices), len(batches), len(images)))
    for j in joints:
        f.write(struct.pack('<3i', -1, j['bone'], 0))
        f.write(struct.pack('<3f', *j['pivot']))
        for r in j['c']:
            f.write(struct.pack('<3f', *r))
        f.write(struct.pack('<3f', 1.0, 0.0, 0.0))
        f.write(struct.pack('<f', 0.0))
    for p, n, uv, ji, w in verts:
        ji = ji + [0] * (4 - len(ji))
        w = w + [0.0] * (4 - len(w))
        f.write(struct.pack('<3f3f2f4B4f', *p, *n, *uv, *ji, *w))
    for b in batches:
        f.write(struct.pack('<4I', *b))
    f.write(struct.pack('<%dH' % len(indices), *indices))
    for (w, h), b in images:
        f.write(struct.pack('<II', w, h))
        f.write(b)
print('%d joints, %d vertices, %d triangles, %d batches' % (len(joints), len(verts), len(indices) // 3, len(batches)))

if preview:
    # The model posed on the game's rest skeleton, side and top, with the game's joints.
    T = []
    for b in range(21):
        p = T[PARENT[b]] if PARENT[b] >= 0 else [0, 0, 0]
        T.append([p[i] + OFFSET[b][i] for i in range(3)])

    def posed(v):
        p, _, _, ji, w = v
        o = [0.0, 0.0, 0.0]
        for a, wt in zip(ji, w):
            c, pv = C[a], joints[a]['pivot']
            d = sub(p, pv)
            for r in range(3):
                o[r] += wt * (T[a][r] + sum(c[r][k] * d[k] for k in range(3)))
        return o

    PV = [posed(v) for v in verts]
    img = Image.new('RGB', (1800, 1000), (20, 20, 20))
    d = ImageDraw.Draw(img)
    S = 0.3
    views = ((lambda p: (1000 + p[2] * S, 600 + p[1] * S)), (lambda p: (1000 + p[2] * S, 820 - p[0] * S)))
    for view in views:
        for t in range(0, len(indices), 3):
            q = [view(PV[indices[t + k]]) for k in range(3)]
            d.line(q + [q[0]], fill=(120, 170, 120))
        for b in range(21):
            if PARENT[b] >= 0:
                d.line([view(T[PARENT[b]]), view(T[b])], fill=(255, 80, 80), width=3)
    img.save(preview)
