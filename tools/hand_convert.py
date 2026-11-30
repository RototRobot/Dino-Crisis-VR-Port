r"""Blender (headless): a hand model to the controller hands the mod draws in third person (step 111).

    blender -b --factory-startup --python tools/hand_convert.py -- <model .blend or .fbx> <out hands.bin> [mesh name] [preview.png]

One open hand mesh (the first, or the one named); its subdivision is kept at level 1. The hand is
found by shape: its longest axis runs wrist to fingers (the fingers' end is the wider), the thumb is the
side that sticks out nearest the wrist, the palm the side the fingers bend toward. It is stood in the
controller's space (OpenVR: x right, y up, z back, metres) as a right hand holding it: fingers forward
(-z), palm inward (-x), thumb up, 18 cm long, the palm's middle at the origin; the mod mirrors it for the
left hand and moves it by the pack's pack.ini (offset, tilt).

File, little endian: 'DCHN', u32 version 1, u32 triangles, then per triangle float p[9], n[9].
"""
import os
import struct
import sys

import bpy
import mathutils

args = sys.argv[sys.argv.index('--') + 1:]
src, out = args[0], args[1]
want = args[2] if len(args) > 2 and args[2] else None
preview = args[3] if len(args) > 3 else None
LENGTH = 0.18

bpy.ops.wm.read_factory_settings(use_empty=True)
if src.lower().endswith('.blend'):
    bpy.ops.wm.open_mainfile(filepath=src)
else:
    bpy.ops.import_scene.fbx(filepath=src)
meshes = [o for o in bpy.data.objects if o.type == 'MESH' and len(o.data.vertices)]
obj = next(o for o in meshes if o.name == want) if want else meshes[0]
for m in obj.modifiers:
    if m.type == 'SUBSURF':
        m.levels = min(m.levels, 1)
        m.show_viewport = True
dg = bpy.context.evaluated_depsgraph_get()
ev = obj.evaluated_get(dg)
me = ev.to_mesh()
me.calc_loop_triangles()
M = obj.matrix_world
P = [M @ v.co for v in me.vertices]
Nn = [(M.to_3x3() @ v.normal).normalized() for v in me.vertices]
c = sum(P, mathutils.Vector()) / len(P)

# Principal axes (power iteration on the covariance).
cov = [[sum((p[i] - c[i]) * (p[j] - c[j]) for p in P) for j in range(3)] for i in range(3)]
C = mathutils.Matrix(cov)


def principal(Cm, avoid=()):
    v = mathutils.Vector((0.3, 0.5, 0.8))
    for _ in range(100):
        for a in avoid:
            v -= a * v.dot(a)
        v = (Cm @ v).normalized()
    return v


A = principal(C)
W = principal(C, (A,))
T = A.cross(W).normalized()


def along(p, axis):
    return (p - c).dot(axis)


ts = [along(p, A) for p in P]
lo, hi = min(ts), max(ts)
# The fingers' end is wider (spread fingers) than the wrist's.
def width(t0, t1):
    ws = [along(p, W) for p, t in zip(P, ts) if t0 <= t <= t1]
    return (max(ws) - min(ws)) if ws else 0.0


span = hi - lo
if width(lo, lo + 0.15 * span) > width(hi - 0.15 * span, hi):
    A = -A
    ts = [-t for t in ts]
    lo, hi = -hi, -lo
# Thumb: in the wrist half, the side (along W) reaching furthest from the middle.
wrist_half = [p for p, t in zip(P, ts) if t < lo + 0.55 * span]
ws = [along(p, W) for p in wrist_half]
if abs(min(ws)) > abs(max(ws)):
    W = -W
thumb = W
# Palm: the fingertips bend toward it (their mean offset along T, against the knuckles').
tips = [along(p, T) for p, t in zip(P, ts) if t > hi - 0.12 * span]
knuckles = [along(p, T) for p, t in zip(P, ts) if hi - 0.45 * span < t < hi - 0.3 * span]
palmN = T if sum(tips) / len(tips) > sum(knuckles) / len(knuckles) else -T
right = thumb.dot(A.cross(palmN)) > 0
print('HANDS %s: %d triangles, length %.3f, a %s hand' % (obj.name, len(me.loop_triangles), span, 'right' if right else 'left'))

# Into the controller's space, as a right hand: A -> -z, palm -> -x, thumb (A x palm) -> +y.
src_m = mathutils.Matrix((A, palmN, A.cross(palmN))).transposed()  # columns
dst_m = mathutils.Matrix(((0, 0, -1), (-1, 0, 0), (0, 1, 0))).transposed()
R = dst_m @ src_m.inverted()
mirror = 1.0 if right else -1.0  # a left hand made right
k = LENGTH / span
palm_mid = c + A * (lo + 0.45 * span - 0.0)  # the palm's middle, a little toward the wrist
def place(p):
    q = R @ ((p - palm_mid) * k)
    return mathutils.Vector((q.x * mirror, q.y, q.z))


def placeN(n):
    q = R @ n
    return mathutils.Vector((q.x * mirror, q.y, q.z)).normalized()


tris = []
for lt in me.loop_triangles:
    vs = list(lt.vertices)
    if mirror < 0:
        vs = vs[::-1]
    tris.append(([place(P[i]) for i in vs], [placeN(Nn[i]) for i in vs]))
with open(out, 'wb') as f:
    f.write(b'DCHN' + struct.pack('<II', 1, len(tris)))
    for ps, ns in tris:
        for p in ps:
            f.write(struct.pack('<3f', *p))
        for n in ns:
            f.write(struct.pack('<3f', *n))
allp = [p for ps, _ in tris for p in ps]
print('HANDS bounds %s %s' % ([round(min(p[i] for p in allp), 3) for i in range(3)],
                              [round(max(p[i] for p in allp), 3) for i in range(3)]))

if preview:
    from PIL import Image, ImageDraw  # noqa: E402 (Blender's Python may lack it; the preview is optional)
    im = Image.new('RGB', (900, 300), (20, 20, 20))
    d = ImageDraw.Draw(im)
    S = 1200
    for ps, _ in tris:
        for ox, ax, ay in ((150, 2, 1), (450, 0, 2), (750, 0, 1)):  # side (z, y), top (x, z), front (x, y)
            q = [(ox + p[ax] * S, 150 - p[ay] * S) for p in ps]
            d.line(q + [q[0]], fill=(230, 190, 160))
    im.save(preview)
