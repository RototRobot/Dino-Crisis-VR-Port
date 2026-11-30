"""Which original texture fills each part of Regina Reimagined's four atlas maps.

    python texture_sources.py <pre-atlas model.glb> <current model.glb> <atlas dir> <out dir>

Triangles are matched between the two models by their corners' positions; each current triangle is painted in
its atlas map (current UVs) with the colour of the texture it had before the atlas step.
"""
import json
import os
import struct
import sys
from collections import Counter, defaultdict

from PIL import Image, ImageDraw, ImageFont

before_path, now_path, atlas_dir, out = sys.argv[1:5]


def load(path):
    raw = open(path, 'rb').read()
    jl = struct.unpack_from('<I', raw, 12)[0]
    G = json.loads(raw[20:20 + jl])
    blob = raw[20 + jl + 8:]

    def acc(i):
        a = G['accessors'][i]
        v = G['bufferViews'][a['bufferView']]
        comp = {5120: 'b', 5121: 'B', 5122: 'h', 5123: 'H', 5125: 'I', 5126: 'f'}[a['componentType']]
        n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[a['type']]
        size = struct.calcsize('<' + comp)
        stride = v.get('byteStride', size * n)
        base = v.get('byteOffset', 0) + a.get('byteOffset', 0)
        return [struct.unpack_from('<%d%s' % (n, comp), blob, base + k * stride) for k in range(a['count'])]

    imgs = [im.get('name') for im in G.get('images', [])]
    tris = []  # (mesh, image name, material name, [pos]*3, [uv]*3)
    for mi, m in enumerate(G['meshes']):
        for p in m['primitives']:
            mat = G['materials'][p['material']]
            t = mat.get('pbrMetallicRoughness', {}).get('baseColorTexture')
            img = imgs[G['textures'][t['index']]['source']] if t else None
            P = acc(p['attributes']['POSITION'])
            UV = acc(p['attributes']['TEXCOORD_0'])
            I = [x[0] for x in acc(p['indices'])]
            for k in range(0, len(I), 3):
                c = I[k:k + 3]
                tris.append((mi, img, mat.get('name'), [P[j] for j in c], [UV[j] for j in c]))
    return tris


def key(ps):
    return tuple(sorted(tuple(round(x, 4) for x in p) for p in ps))


before = load(before_path)
now = load(now_path)
src_of = {}
for mi, img, mat, ps, _ in before:
    src_of.setdefault((mi, key(ps)), (img, mat))
by_mesh = defaultdict(Counter)
for mi, img, mat, ps, _ in before:
    by_mesh[mi][(img, mat)] += 1

LABEL = {
    'Abigail Torso': 'Abigail Torso (Daz skin)', 'Abigail Arms': 'Abigail Arms (Daz skin; fingernails too)',
    'Abigail Legs': 'Abigail Legs (Daz skin; toenails too)', 'Abigail Head': 'Abigail Head (Daz face, lips, ears)',
    'Addy-Emily-Face-L': 'Addy-Emily-Face (Daz eye sockets)', 'Mouth_1005': 'Mouth_1005 (Genesis 8 mouth, teeth)',
    'Sonia Eyes Brown': 'Sonia Eyes Brown (Daz eyes)', 'ChunliHair_D': 'ChunliHair_D (eyelashes)',
    'Hair_MX_551322_Shape_shell': 'Hair shell (baked from the hair mesh\'s own Hair 1004 texture)',
    'FXF Boots 03 Albedo': 'FXF Boots 03 (boots)', 'FXF Boots 02 Albedo': 'FXF Boots 02 (heels)',
    'accessories_Base_Color1': 'accessories (gloves, belt, leg gear)', 'clothes_A_Base_Color1': 'clothes_A (bodysuit A)',
    'clothes_B_Base_Color1': 'clothes_B (bodysuit B)',
}
PALETTE = [(230, 25, 75), (60, 180, 75), (255, 225, 25), (0, 130, 200), (245, 130, 48), (145, 30, 180),
           (70, 240, 240), (240, 50, 230), (210, 245, 60), (250, 190, 212), (0, 128, 128), (220, 190, 255),
           (170, 110, 40), (128, 0, 0), (170, 255, 195), (128, 128, 0)]
colour = {}
ATLAS_FILE = {'Accessories': 'Accessories.png', 'Body_tight': 'Body.png', 'Face': 'Face.png', 'Hair': 'Hair.png'}
groups = defaultdict(list)  # atlas image -> [(source, uv tri)]
miss = 0
for mi, img, mat, ps, uv in now:
    s = src_of.get((mi, key(ps)))
    if s is None:
        miss += 1
        s = (by_mesh[mi].most_common(1)[0][0][0] + ' (by mesh, unmatched)', None) if by_mesh[mi] else ('?', None)
    groups[img].append((s[0], uv))
print('triangles %d, unmatched by position %d' % (len(now), miss))

os.makedirs(out, exist_ok=True)
summary = {}
for img, items in groups.items():
    fn = ATLAS_FILE.get(img, img + '.png')
    base = Image.open(os.path.join(atlas_dir, fn)).convert('RGB')
    W, H = base.size
    lab = Image.new('RGB', (W, H), (25, 25, 25))
    d = ImageDraw.Draw(lab)
    count = Counter()
    for src, uv in items:
        name = src.split(' (by mesh')[0]
        if name not in colour:
            colour[name] = PALETTE[len(colour) % len(PALETTE)]
        count[name] += 1
        d.polygon([(u * W, v * H) for u, v in uv], fill=colour[name])
    over = Image.blend(base, lab, 0.55)
    # Legend strip under each map.
    rows = len(count)
    leg = Image.new('RGB', (W, 26 * rows + 10), (255, 255, 255))
    dl = ImageDraw.Draw(leg)
    try:
        font = ImageFont.truetype('arial.ttf', 18)
    except OSError:
        font = ImageFont.load_default()
    for r, (name, n) in enumerate(count.most_common()):
        dl.rectangle((8, 8 + 26 * r, 28, 28 + 26 * r), fill=colour[name])
        dl.text((36, 8 + 26 * r), '%s  (%d triangles)' % (LABEL.get(name, name), n), fill=(0, 0, 0), font=font)
    for im_, tag in ((lab, 'sources'), (over, 'overlay')):
        sheet = Image.new('RGB', (W, H + leg.size[1]), (255, 255, 255))
        sheet.paste(im_, (0, 0))
        sheet.paste(leg, (0, H))
        sheet.save(os.path.join(out, '%s_%s.png' % (fn[:-4], tag)))
    summary[fn] = count
for fn, c in summary.items():
    print(fn, dict(c))
