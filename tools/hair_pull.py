r"""Blender (headless): bring one side of a fitted hair mesh in toward the face (2026-11-28).

    blender -b --factory-startup --python tools/hair_pull.py -- <hair .blend> <character .fbx> <out .blend>
        [--side right|left] [--shift CM] [--squeeze K] [--from-x CM] [--top-z M] [--full-z M] [--back-y M:M] [--bottom-z M:M] [--gap CM]
        [--body NAME] [--render PREFIX]

The hair is in place on the character (tools/meshy_hair.py), Z up, metres, the character facing -Y (her right
is -X). On the chosen side, each vertex further out than --from-x (default 4 cm) from the middle has that extra
side slid in toward the middle by --shift (default 1.2 cm; the slide grows over the 2 cm past --from-x), so
strands keep their shape and their flare and the side hangs closer to the face; the fringe in the middle does
not move. --squeeze K (default 1 = off) also scales the distance past --from-x by K (flattens the flare). The pull is full below --full-z (default 1.64) and fades to nothing at --top-z (default 1.70; the crown
stays), full in front of the first --back-y value and gone behind the second (default 0.03:0.10; the back of
the head stays), and fades out again below the jaw (--bottom-z, full above 1.56, none below 1.50: the ends
hang over the neck and collar as before). The moves are smoothed (Gaussian, --smooth CM, default 1.5) so strands
move whole. Moved vertices that end up nearer the skin than --gap (default 0.3 cm) or inside it are pushed out
along the skin's normal to --gap (or to where they were, if that was nearer: hidden inner layers). UVs are kept (vertices move, nothing is added).
"""
import sys

import bmesh
import bpy
import numpy as np
from mathutils.bvhtree import BVHTree

args = sys.argv[sys.argv.index('--') + 1:]
hair_f, char_f, out = args[0], args[1], args[2]
opts = {}
i = 3
while i < len(args):
    opts[args[i].lstrip('-')] = args[i + 1]
    i += 2
SIDE = -1.0 if opts.get('side', 'right') == 'right' else 1.0
K = float(opts.get('squeeze', '1'))
SHIFT = float(opts.get('shift', '1.2')) / 100.0
X0 = float(opts.get('from-x', '4')) / 100.0
TOP, FULL = float(opts.get('top-z', '1.70')), float(opts.get('full-z', '1.64'))
B0, B1 = [float(x) for x in opts.get('back-y', '0.03:0.10').split(':')]
ZF, Z0 = [float(x) for x in opts.get('bottom-z', '1.56:1.50').split(':')]
GAP = float(opts.get('gap', '0.3')) / 100.0


def smooth(t):
    t = np.clip(t, 0.0, 1.0)
    return t * t * (3 - 2 * t)


bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=char_f)
body = bpy.data.objects[opts.get('body', 'Genesis8Female.Shape')]
with bpy.data.libraries.load(hair_f) as (src, dst):
    dst.objects = [n for n in src.objects]
hair = next(o for o in dst.objects if o is not None and o.type == 'MESH')
bpy.context.scene.collection.objects.link(hair)
me = hair.data
me.transform(hair.matrix_world)
hair.matrix_world.identity()

co = np.empty(len(me.vertices) * 3, np.float64)
me.vertices.foreach_get('co', co)
co = co.reshape(-1, 3)
before = co.copy()
out_x = SIDE * co[:, 0] - X0                       # how far past --from-x on that side
w = smooth((TOP - co[:, 2]) / (TOP - FULL)) * smooth((B1 - co[:, 1]) / (B1 - B0)) * (out_x > 0)
w *= smooth((co[:, 2] - Z0) / (ZF - Z0))  # below the jaw the ends hang as they were (neck, collar)
co[:, 0] -= SIDE * (out_x.clip(0) * (1 - K) + SHIFT * smooth(out_x / 0.02)) * w
moved = w > 0

dg = bpy.context.evaluated_depsgraph_get()
bm = bmesh.new()
for nm in [opts.get('body', 'Genesis8Female.Shape')] + [x for x in opts.get('also', '').split(',') if x]:
    o = bpy.data.objects.get(nm)
    if o is None:
        continue
    tmp = bmesh.new()
    tmp.from_object(o.evaluated_get(dg), dg)
    tmp.transform(o.matrix_world)
    m_ = bpy.data.meshes.new('tmp')
    tmp.to_mesh(m_)
    tmp.free()
    bm.from_mesh(m_)
    bpy.data.meshes.remove(m_)
bvh = BVHTree.FromBMesh(bm)
SIG = float(opts.get('smooth', '1.5')) / 100.0


def sdist(p):
    loc, nrm, _, _ = bvh.find_nearest(p, 0.05)
    if loc is None:
        return None, None, 1.0
    return np.array(loc), np.array(nrm), (p - np.array(loc)) @ np.array(nrm)


# Each vertex may come no nearer the skin than --gap, or than it already was (hidden inner layers already lie
# inside the head: they are left there, only kept from going deeper).
need = np.array([min(GAP, sdist(p)[2]) for p in before])


def push(c, idx):
    n_ = 0
    for k in idx:
        loc, nrm, d = sdist(c[k])
        if loc is not None and need[k] - 0.015 < d < need[k] - 1e-4:  # more than 1.5 cm: a wrong side, left
            c[k] = c[k] + nrm * (need[k] - d)  # out along the normal by what is missing only
            n_ += 1
    return n_


def smooth_field(disp):
    # Each vertex's move averaged with its neighbours' (Gaussian, SIG): whole strands move together, layers keep
    # their spacing (no crumpling where single vertices were pushed out of the skin).
    outd = np.zeros_like(disp)
    for s in range(0, len(before), 1024):
        d2 = ((before[s:s + 1024, None, :] - before[None, :, :]) ** 2).sum(-1)
        wk = np.exp(-d2 / (2 * SIG * SIG)).astype(np.float32)
        outd[s:s + 1024] = (wk @ disp) / wk.sum(1, keepdims=True)
    return outd


near = np.nonzero(w > 0.05)[0]  # only the pulled hair is checked against the skin
pushed = 0
for it in range(4):
    pushed = push(co, near)
    co = before + smooth_field(co - before)
last = push(co, near)
bm.free()
print('PULL collisions: %d vertices pushed in the last smoothing round, %d left to a final push' % (pushed, last))
me.vertices.foreach_set('co', co.ravel())
me.update()
shift = np.linalg.norm(co - before, axis=1)
print('PULL %s side: %d of %d vertices moved (largest %.1f cm, mean of moved %.1f cm)%s' % (
    'right' if SIDE < 0 else 'left', int((shift > 1e-5).sum()), len(co), shift.max() * 100,
    shift[shift > 1e-5].mean() * 100 if (shift > 1e-5).any() else 0, ""))
for z in (1.66, 1.62, 1.58, 1.54, 1.50):
    m = np.abs(co[:, 2] - z) < 0.01
    print('PULL z %.2f: right outer %.3f, left outer %.3f' % (z, co[m, 0].min(), co[m, 0].max()))
for o in [o for o in bpy.data.objects if o is not hair]:
    bpy.data.objects.remove(o)
bpy.data.orphans_purge(do_recursive=True)
bpy.ops.wm.save_as_mainfile(filepath=out)
