r"""Blender (headless): a fitted hair mesh scaled about the middle of the head, kept off the skin (2026-11-28).

    blender -b --factory-startup --python tools/hair_scale.py -- <hair .blend> <character .fbx> <out .blend>
        [--object NAME] [--scale K] [--deflate K] [--lower CM] [--forward CM] [--pivot-drop M] [--gap CM] [--smooth CM] [--body NAME]

Every vertex moved toward the pivot by (1 - K) of its distance (--scale, default 0.95): the hair is smaller all
round, its shape and its flare kept; then --lower (default 0) moves it down by CM (a lower hairline: less forehead), fully from --lower-from
(default 6 cm) below the top, fading to nothing at the top (the crown stays on the skull); --forward
(default 0) moves it all toward the face by CM. The pivot is the middle of the hair across and front to back, --pivot-drop
(default 0.10 m) below its top (about the middle of the skull). Where that brings hair nearer the skin than --gap
(default 0.3 cm), or nearer than it was if it already was (hidden inner layers), it is pushed back out along the
skin's normal (at most --max-push, default 3 cm, a step), the pushes smoothed (Gaussian, --smooth, default 1.5 cm) so strands move
whole; four rounds (on at most --proxy vertices, default 20000, spread to the rest). UVs are kept.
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
K = float(opts.get('scale', '0.95'))
GAP = float(opts.get('gap', '0.3')) / 100.0
SIG = float(opts.get('smooth', '1.5')) / 100.0
LOWER = float(opts.get('lower', '0')) / 100.0
MAXP = float(opts.get('max-push', '3')) / 100.0

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=char_f)
body = bpy.data.objects[opts.get('body', 'Genesis8Female.Shape')]
with bpy.data.libraries.load(hair_f) as (src, dst):
    dst.objects = [n for n in src.objects]
# --object NAME: the hair in a file that also holds the character (meshy_hair.py saves MeshyHair with her);
# default MeshyHair if there, else the first mesh.
want = opts.get('object') or next((o.name for o in dst.objects if o is not None and o.name == 'MeshyHair'), None)
hair = next(o for o in dst.objects if o is not None and o.type == 'MESH' and (want is None or o.name == want))
for o in dst.objects:
    if o is not None and o is not hair and o.users == 0:
        bpy.data.objects.remove(o)
bpy.context.scene.collection.objects.link(hair)
me = hair.data
me.transform(hair.matrix_world)
hair.matrix_world.identity()
co = np.empty(len(me.vertices) * 3, np.float64)
me.vertices.foreach_get('co', co)
before = co.reshape(-1, 3).copy()
lo, hi = before.min(0), before.max(0)
piv = np.array([(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, hi[2] - float(opts.get('pivot-drop', '0.10'))])

dg = bpy.context.evaluated_depsgraph_get()
bm = bmesh.new()
bm.from_object(body.evaluated_get(dg), dg)
bm.transform(body.matrix_world)
bvh = BVHTree.FromBMesh(bm)


def sdist(p):
    loc, nrm, _, _ = bvh.find_nearest(p, 0.05)
    if loc is None:
        return None, 1.0
    return np.array(nrm), (p - np.array(loc)) @ np.array(nrm)


def push(c, need_):
    n_ = 0
    for k in range(len(c)):
        nrm, d = sdist(c[k])
        if nrm is not None and need_[k] - MAXP < d < need_[k] - 1e-4:
            c[k] = c[k] + nrm * (need_[k] - d)
            n_ += 1
    return n_


def smooth_field(rest, disp):
    outd = np.zeros_like(disp)
    for s in range(0, len(rest), 1024):
        d2 = ((rest[s:s + 1024, None, :] - rest[None, :, :]) ** 2).sum(-1)
        wk = np.exp(-d2 / (2 * SIG * SIG)).astype(np.float32)
        outd[s:s + 1024] = (wk @ disp) / wk.sum(1, keepdims=True)
    return outd


scaled = piv + (before - piv) * K
# --lower: full from --lower-from (default 6 cm) below the top down, none at the very top (the crown stays on the
# skull; the hairline and the sides come down).
LF = float(opts.get('lower-from', '6')) / 100.0
top = scaled[:, 2].max()
t_ = np.clip((top - scaled[:, 2]) / LF, 0.0, 1.0)
scaled[:, 2] -= LOWER * t_ * t_ * (3 - 2 * t_)
# --forward: all of it toward the face (-Y) by CM (the back of the skull pushes the back hair out again).
scaled[:, 1] -= float(opts.get('forward', '0')) / 100.0
# The skin pushes are worked out and smoothed on at most --proxy (default 20000) vertices spread over the mesh
# (2026-12-04: a 1.2M-vertex hair); every vertex then takes the smoothed push of its nearest proxies (Gaussian).
NP = int(opts.get('proxy', '20000'))
pi = np.arange(len(before)) if len(before) <= NP else np.linspace(0, len(before) - 1, NP).astype(int)


def spread(dp):
    # Proxy displacements to every vertex (Gaussian over its 6 nearest proxies).
    if len(pi) == len(before):
        return dp
    from mathutils import kdtree
    kd = kdtree.KDTree(len(pi))
    for k, p in enumerate(before[pi]):
        kd.insert(p, k)
    kd.balance()
    out_ = np.zeros_like(before)
    for k, p in enumerate(before):
        hits = kd.find_n(p, 6)
        w_ = np.array([np.exp(-(h[2] * h[2]) / (2 * SIG * SIG)) + 1e-12 for h in hits])
        out_[k] = (dp[[h[1] for h in hits]] * w_[:, None]).sum(0) / w_.sum()
    return out_


# --deflate K (2026-12-04): less volume, the hair lying closer to the head: each vertex moved toward the nearest
# point of her skin by (1 - K) of its distance from it (hair at the scalp barely moves, puffed-out hair most); the
# moves smoothed (Gaussian, --smooth) so strands move whole. Full within 70% of --deflate-reach (default 10 cm) of the skin, fading out over the rest.
DEF = float(opts.get('deflate', '1'))
if DEF < 1.0:
    RCH = float(opts.get('deflate-reach', '10')) / 100.0
    dd = np.zeros((len(pi), 3))
    for k, p in enumerate(scaled[pi]):
        loc, nrm, _, dist = bvh.find_nearest(p, RCH)
        if loc is not None:
            dd[k] = (np.array(loc) - p) * (1.0 - DEF) * min(1.0, (RCH - dist) / (0.3 * RCH))  # full, faded over the last 30%
    dd = smooth_field(before[pi], dd)
    scaled = scaled + spread(dd)
    print('SCALE deflate %.2f: moves up to %.1f cm' % (DEF, np.linalg.norm(dd, axis=1).max() * 100))
rest_p, sc_p = before[pi], scaled[pi]
need_p = np.array([min(GAP, sdist(p)[1]) for p in rest_p])
co_p = sc_p.copy()
for it in range(4):
    push(co_p, need_p)
    co_p = sc_p + smooth_field(rest_p, co_p - sc_p)
co = scaled + spread(co_p - sc_p)
need = np.array([min(GAP, sdist(p)[1]) for p in before]) if len(pi) != len(before) else need_p
last = push(co, need)
bm.free()
me.vertices.foreach_set('co', co.ravel())
me.update()
pd = np.linalg.norm(co - scaled, axis=1)
print('SCALE %.3f, lowered %.1f cm, about (%.3f, %.3f, %.3f): size %s -> %s m; skin pushes up to %.1f cm (%d vertices over 1 mm), '
      '%d in the last push' % (K, LOWER * 100, piv[0], piv[1], piv[2], np.round(hi - lo, 3),
                               np.round(co.max(0) - co.min(0), 3), pd.max() * 100, int((pd > 0.001).sum()), last))
for o in [o for o in bpy.data.objects if o is not hair]:
    bpy.data.objects.remove(o)
bpy.data.orphans_purge(do_recursive=True)
bpy.ops.wm.save_as_mainfile(filepath=out)
