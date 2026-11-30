r"""Blender (headless): a paintable UV map for a solid hair mesh, wrapped round the head (2026-11-28).

    blender -b <hair .blend> --python tools/hair_uv.py -- <object> <out folder> [--size 2048x1024] [--test 1]

UVs: like a globe map seen from inside, centred on the head. Across (u): the angle round the head, the face's
front in the middle (0.5) and the back of the head at both edges (0 / 1), the seam straight down the back.
Down (v): the angle from the crown, the crown at the top (v = 1), the lowest tip at the bottom (v = 0), so
strands run straight down the texture. A face across the back seam is kept on one side (the side most of its
corners are on) and clamped into 0..1. Layers that lie over each other share the same texels (one painted hair
texture serves both).

Writes to the out folder: <object>.fbx (the hair with its UVs), hair_uv_layout.png (the UV wireframe on grey, at
--size, with labels, for the painter), and with --test 1 hair_test_texture.png (procedural streaks: dark roots,
lighter tips) plus the .blend with it applied, to check the map.
"""
import math
import os
import sys

import bpy
import numpy as np

args = sys.argv[sys.argv.index('--') + 1:]
name, outdir = args[0], args[1]
opts = {}
i = 2
while i < len(args):
    opts[args[i].lstrip('-')] = args[i + 1]
    i += 2
W, H = [int(x) for x in opts.get('size', '2048x1024').split('x')]
os.makedirs(outdir, exist_ok=True)

ob = bpy.data.objects[name]
me = ob.data
M = ob.matrix_world
co = np.array([tuple(M @ v.co) for v in me.vertices])
lo, hi = co.min(axis=0), co.max(axis=0)
c = np.array([(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, hi[2] - 0.12])
d = co - c
phi = np.arctan2(d[:, 0], -d[:, 1])                   # 0 at the front (she faces -y), +-pi at the back
theta = np.arccos(np.clip(d[:, 2] / np.linalg.norm(d, axis=1), -1, 1))   # 0 at the crown
u_v = 0.5 + phi / (2 * math.pi)
v_v = 1.0 - theta / theta.max()

for l in list(me.uv_layers):
    me.uv_layers.remove(l)
uvl = me.uv_layers.new(name='UVMap')
seam = 0
for p in me.polygons:
    us = [u_v[me.loops[li].vertex_index] for li in p.loop_indices]
    if max(us) - min(us) > 0.5:
        seam += 1
        right = sum(1 for x in us if x > 0.5) >= len(us) / 2
        us = [min(1.0, x + 1.0) if right and x < 0.5 else (max(0.0, x - 1.0) if not right and x > 0.5 else x)
              for x in us]
    for li, u in zip(p.loop_indices, us):
        uvl.data[li].uv = (u, v_v[me.loops[li].vertex_index])
print('HAIRUV %s: %d faces, %d across the back seam, crown %.3f m above the centre, lowest tip at %.0f degrees' % (
    name, len(me.polygons), seam, hi[2] - c[2], math.degrees(theta.max())))

# The layout for the painter.
import struct
import zlib


def save_png(path, rgb, w, h):
    raw = b''.join(b'\x00' + bytes(rgb[y * w * 3:(y + 1) * w * 3]) for y in range(h))

    def chunk(t, data):
        return struct.pack('>I', len(data)) + t + data + struct.pack('>I', zlib.crc32(t + data) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


img = np.full((H, W, 3), 96, np.uint8)
# Light bands: the front (middle) and the back (edges) marked.
img[:, int(W * 0.47):int(W * 0.53)] = (110, 104, 96)
for p in me.polygons:
    pts = [(uvl.data[li].uv[0] * (W - 1), (1.0 - uvl.data[li].uv[1]) * (H - 1)) for li in p.loop_indices]
    for (x0, y0), (x1, y1) in zip(pts, pts[1:] + pts[:1]):
        n = int(max(abs(x1 - x0), abs(y1 - y0))) + 1
        xs = np.linspace(x0, x1, n).astype(int)
        ys = np.linspace(y0, y1, n).astype(int)
        img[ys, xs] = (225, 225, 225)
save_png(os.path.join(outdir, 'hair_uv_layout.png'), img.tobytes(), W, H)

bpy.ops.object.select_all(action='DESELECT')
ob.select_set(True)
bpy.context.view_layer.objects.active = ob
bpy.ops.export_scene.fbx(filepath=os.path.join(outdir, name + '.fbx'), use_selection=True, object_types={'MESH'},
                         mesh_smooth_type='FACE', path_mode='STRIP')

if opts.get('test'):
    rng = np.random.default_rng(3)
    xs = np.arange(W)
    streak = np.zeros(W)
    for k in range(260):
        cx, wd, amp = rng.uniform(0, W), rng.uniform(3, 18), rng.uniform(-0.25, 0.3)
        streak += amp * np.exp(-((xs - cx) / wd) ** 2)
    ys = np.linspace(1.0, 0.0, H)[:, None]                  # image row 0 = v 1 (the crown)
    root, tip = np.array([0.22, 0.06, 0.03]), np.array([0.62, 0.22, 0.09])
    t = np.clip(1.0 - ys, 0, 1) ** 0.8
    base = root + (tip - root) * t[..., None]
    tex = np.clip(base * (1.0 + streak[None, :, None]), 0, 1)
    save_png(os.path.join(outdir, 'hair_test_texture.png'), (tex * 255).astype(np.uint8).tobytes(), W, H)
    im = bpy.data.images.load(os.path.join(outdir, 'hair_test_texture.png'))
    mat = ob.data.materials[0] if ob.data.materials else bpy.data.materials.new('hair')
    mat.use_nodes = True
    nt = mat.node_tree
    tn = nt.nodes.new('ShaderNodeTexImage')
    tn.image = im
    nt.links.new(tn.outputs['Color'], nt.nodes['Principled BSDF'].inputs['Base Color'])
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(outdir, name + '_test.blend'))
