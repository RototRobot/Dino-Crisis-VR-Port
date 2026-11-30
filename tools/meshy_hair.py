r"""Blender (headless): the hair cut out of a sculpted bust (a Meshy AI export: one fused, untextured mesh) and
fitted onto a character's head (2026-11-28).

    blender -b --factory-startup --python tools/meshy_hair.py -- <bust .fbx> <character .fbx> <out .blend> [options]
        --body NAME        the character's skin mesh (default Genesis8Female.Shape)
        --ref NAME         the character's own hair, whose size the new hair takes (default none: --scale)
        --ref-fbx FILE     the file that holds --ref (default the character .fbx)
        --scale X,Y,Z      bust units to metres per axis when no --ref (default 0.27,0.225,0.27)
        --cut-z M          nothing below this height (m, after fitting; default: the ref hair's lowest + 0.005)
        --face-keep CM     in front of the face, only what stands this far off the skin (default 2.0)
        --skin-gap CM      anything nearer the skin than this is head, not hair (default 0.5)
        --depth-as-width   scale front to back as across (default: each axis to the reference hair)
        --align-y front    front to front (the fringe; --front-gap CM further forward) instead of back to back
        --keep-inside 1    keep what lies inside her head (the bust's skull under the layers): no see-through gaps
        --grow K           the fitted hair scaled K about the reference hair's middle
        --cap MATERIAL     the reference hair's scalp cap (by material) kept under the new hair, dark
        --push CM          keep hair the head pokes through, lifted to CM above the skin (no holes)
        --cutout 1         the bust file is the hair alone (.fbx or .blend): nothing trimmed, nothing cut
        --uniform 1        one scale on every axis (the width's)
        --lift CM          outer hair surface the head pokes through lifted CM clear of the skin
        --face-top CM      the face box's top below the skin's top (default 11.5: the brows)
        --jaw-z M          in front and in the middle, nothing below this (the bust's jaw; default skin top - 0.2)
        --verts N          cut down to about N vertices (default 8000)
        --bust-chin Z      the bust's chin height in its own units (default: found on its profile)
        --render PREFIX    front / three-quarter / side / back renders on the character
        --obj FILE         the hair as OBJ

Fitting: the bust's hair (above its chin) is scaled per axis and moved so its width, depth and height match the
reference hair's (the character's own hair, already fitted to her scalp): centred across, crown to crown, back to
back. Cutting: a bust vertex is hair when it lies outside the character's skin by more than --skin-gap, above
--cut-z, and, in front of the face (between chin and brows), stands at least --face-keep off it (the fringe
does, the bust's own face does not). Faces with any non-hair corner go; pieces under 1% of the rest go. Then
decimated to --verts.
"""
import math
import sys

import bpy
import bmesh
import mathutils
import numpy as np
from mathutils.bvhtree import BVHTree

args = sys.argv[sys.argv.index('--') + 1:]
bust_f, char_f, out = args[0], args[1], args[2]
opts = {}
i = 3
while i < len(args):
    opts[args[i].lstrip('-')] = args[i + 1]
    i += 2
BODY = opts.get('body', 'Genesis8Female.Shape')
SKIN_GAP = float(opts.get('skin-gap', '0.5')) / 100.0
FACE_KEEP = float(opts.get('face-keep', '2.0')) / 100.0
NV = int(opts.get('verts', '8000'))

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=char_f)
body = bpy.data.objects[BODY]
ref_pts = None
if 'ref' in opts:
    rf = opts.get('ref-fbx', char_f)
    before = set(bpy.data.objects)
    if rf != char_f:
        bpy.ops.import_scene.fbx(filepath=rf)
    ro = bpy.data.objects[opts['ref']]
    rme = ro.data
    rc = np.empty(len(rme.vertices) * 3, np.float32)
    rme.vertices.foreach_get('co', rc)
    Mr = np.array(ro.matrix_world)
    ref_pts = rc.reshape(-1, 3) @ Mr[:3, :3].T + Mr[:3, 3]
    if 'cap' in opts:
        cmi = next((i_ for i_, m in enumerate(rme.materials) if m and m.name == opts['cap']), -1)
        cb = bmesh.new()
        cb.from_mesh(rme)
        bmesh.ops.delete(cb, geom=[f for f in cb.faces if f.material_index != cmi], context='FACES')
        bmesh.ops.delete(cb, geom=[v for v in cb.verts if not v.link_faces], context='VERTS')
        cb.transform(ro.matrix_world)
        capm = bpy.data.meshes.new('HairCap')
        cb.to_mesh(capm)
        cb.free()
        cap_ob = bpy.data.objects.new('HairCap', capm)
        bpy.context.scene.collection.objects.link(cap_ob)
        before.add(cap_ob)
    for o in [o for o in bpy.data.objects if o not in before]:
        bpy.data.objects.remove(o)
    if opts['ref'] in bpy.data.objects:
        bpy.data.objects[opts['ref']].hide_render = True

before = set(bpy.data.objects)
CUTOUT = 'cutout' in opts  # the bust file is the hair alone (cut out by hand): nothing trimmed
if bust_f.lower().endswith('.blend'):
    with bpy.data.libraries.load(bust_f) as (src_, dst_):
        dst_.objects = [nm for nm in src_.objects]
    for o in dst_.objects:
        if o is not None and o.type == 'MESH':
            bpy.context.scene.collection.objects.link(o)
else:
    bpy.ops.import_scene.fbx(filepath=bust_f)
bust = next(o for o in bpy.data.objects if o not in before and o.type == 'MESH')
bm_ = bust.data
n = len(bm_.vertices)
co = np.empty(n * 3, np.float32)
bm_.vertices.foreach_get('co', co)
Mb = np.array(bust.matrix_world)
co = co.reshape(-1, 3) @ Mb[:3, :3].T + Mb[:3, 3]

# The bust's chin: on the face's middle line, the front-most point below the nose before the neck turns back.
mid = co[np.abs(co[:, 0]) < 0.01 * (co[:, 2].max() - co[:, 2].min())]
zs = np.linspace(co[:, 2].min(), co[:, 2].max(), 120)
front = []
for a, b in zip(zs[:-1], zs[1:]):
    m = (mid[:, 2] >= a) & (mid[:, 2] < b)
    front.append(((a + b) / 2, mid[m, 1].min() if m.any() else np.nan))
front = np.array(front)
upper = front[front[:, 0] > np.percentile(co[:, 2], 40)]
try:
    nose = upper[np.nanargmin(upper[:, 1])]
    below = front[(front[:, 0] < nose[0]) & (front[:, 0] > nose[0] - 0.35 * (co[:, 2].max() - nose[0]))]
    chin_z = below[np.nanargmax(np.abs(np.gradient(below[:, 1])) * (below[:, 0] < nose[0] - 0.05)), 0] if len(below) else nose[0] - 0.15
except ValueError:  # hair alone (no face on the middle line): no chin to find, nothing is cut by it
    nose, chin_z = (co[:, 2].min(), 0.0), co[:, 2].min()
if 'bust-chin' in opts:
    chin_z = float(opts['bust-chin'])
print('MESHY nose z %.3f, chin z %.3f (bust units)' % (nose[0], chin_z))

hair_zone = co if CUTOUT else co[co[:, 2] > chin_z]
if ref_pts is not None:
    lo_r, hi_r = ref_pts.min(axis=0), ref_pts.max(axis=0)
    lo_m, hi_m = hair_zone.min(axis=0), hair_zone.max(axis=0)
    sc = (hi_r - lo_r) / (hi_m - lo_m)
    if 'uniform' in opts:
        sc[:] = sc[0]  # one scale: the hair keeps its own shape (the nape's curve, the ends' length)
    if 'depth-as-width' in opts:
        sc[1] = sc[0]  # not squashed front to back: the fringe keeps its place ahead of the face
    # Crown to crown, centred across; front to front (the fringe) or back to back.
    yoff = lo_r[1] - lo_m[1] * sc[1] + float(opts.get('front-gap', '0')) / 100.0 if opts.get('align-y') == 'front'         else hi_r[1] - hi_m[1] * sc[1]
    off = np.array([(lo_r[0] + hi_r[0]) / 2 - (lo_m[0] + hi_m[0]) / 2 * sc[0], yoff, hi_r[2] - hi_m[2] * sc[2]])
    cut_z = float(opts.get('cut-z', -1e9 if CUTOUT else lo_r[2] + 0.005))
else:
    sc = np.array([float(x) for x in opts.get('scale', '0.27,0.225,0.27').split(',')])
    off = np.zeros(3)
    cut_z = float(opts.get('cut-z', '-1e9'))
fit = co * sc + off
if 'grow' in opts and ref_pts is not None:
    # --grow K: the fitted hair scaled K about the reference hair's middle (her skull pokes through less).
    gc = (lo_r + hi_r) / 2
    gc[2] = hi_r[2] - (hi_r[2] - lo_r[2]) * 0.4
    fit = gc + (fit - gc) * float(opts['grow'])
print('MESHY scale %s, offset %s, cut below z %.3f' % (np.round(sc, 4), np.round(off, 4), cut_z))

# The skin: the body's surface, as a BVH, with its normals for inside / outside.
dg = bpy.context.evaluated_depsgraph_get()
bo = body.evaluated_get(dg)
bme = bmesh.new()
bme.from_object(bo, dg)
bme.transform(body.matrix_world)
bvh = BVHTree.FromBMesh(bme)
# The face: chin to brows, in front of the ears (from the body's own head).
head_v = np.array([v.co for v in bme.verts if v.co.z > 1.45])
face_front = head_v[:, 1].min()
skin_top = head_v[:, 2].max()
face_lo, face_hi = skin_top - 0.255, skin_top - float(opts.get('face-top', '11.5')) / 100.0
PUSH = float(opts['push']) / 100.0 if 'push' in opts else 0.0
KEEP_IN = 'keep-inside' in opts  # the bust's own skull, inside her head (unseen), kept: no gaps between layers
jaw_z = float(opts.get('jaw-z', skin_top - 0.2))
print('MESHY skin top %.3f, face box z %.3f..%.3f, front y %.3f' % (skin_top, face_lo, face_hi, face_front))

keep = np.zeros(n, bool)
for k in (range(0) if CUTOUT else range(n)):
    p = mathutils.Vector(fit[k])
    if p.z < cut_z:
        continue
    loc, nrm, _, dist = bvh.find_nearest(p)
    if loc is None:
        continue
    outside = (p - loc).dot(nrm) > 0
    if not PUSH and not KEEP_IN and (not outside or dist < SKIN_GAP):
        continue
    if face_lo < p.z < face_hi and p.y < face_front + 0.06 and abs(p.x) < 0.075 and dist < FACE_KEEP:
        continue
    if p.z < jaw_z and abs(p.x) < 0.075 and p.y < 0.03:
        continue  # the bust's own jaw and chin, under the character's
    keep[k] = True
bme.free()
if CUTOUT:
    keep[:] = True

# The hair mesh: the bust's faces with every corner kept, moved into place.
bm = bmesh.new()
bm.from_mesh(bm_)
bm.verts.ensure_lookup_table()
for v in bm.verts:
    v.co = mathutils.Vector(fit[v.index])
bmesh.ops.delete(bm, geom=[f for f in bm.faces if not all(keep[v.index] for v in f.verts)], context='FACES')
if PUSH > 0:
    # --push CM: hair that the character's head pokes through (her skull is another shape) is lifted out to
    # CM above her skin, so it covers her scalp with no holes; everything else stays where it is.
    bme2 = bmesh.new()
    bme2.from_object(body.evaluated_get(dg), dg)
    bme2.transform(body.matrix_world)
    bvh2 = BVHTree.FromBMesh(bme2)
    lifted = 0
    for v in bm.verts:
        loc, nrm, _, dist = bvh2.find_nearest(v.co)
        if loc is None:
            continue
        d = (v.co - loc).dot(nrm)
        if d < PUSH:
            v.co = loc + nrm * PUSH
            lifted += 1
    bme2.free()
    print('MESHY %d hair vertices lifted to %.1f cm above the skin' % (lifted, PUSH * 100))
bmesh.ops.delete(bm, geom=[v for v in bm.verts if not v.link_faces], context='VERTS')
# Small pieces (specks the cut left) go.
seen, pieces = set(), []
for v in bm.verts:
    if v in seen:
        continue
    stack, piece = [v], []
    seen.add(v)
    while stack:
        a = stack.pop()
        piece.append(a)
        for e in a.link_edges:
            b = e.other_vert(a)
            if b not in seen:
                seen.add(b)
                stack.append(b)
    pieces.append(piece)
pieces.sort(key=len, reverse=True)
big = len(pieces[0]) if pieces else 0
small = [v for p in pieces if len(p) < 0.01 * big for v in p]
bmesh.ops.delete(bm, geom=small, context='VERTS')
hm = bpy.data.meshes.new('MeshyHair')
bm.to_mesh(hm)
bm.free()
hair = bpy.data.objects.new('MeshyHair', hm)
bpy.context.scene.collection.objects.link(hair)
bpy.data.objects.remove(bust)
print('MESHY hair: %d of %d bust vertices kept, %d pieces (%d small dropped)' % (
    len(hm.vertices), n, len(pieces), sum(1 for p in pieces if len(p) < 0.01 * big)))
bpy.context.view_layer.objects.active = hair
dec = hair.modifiers.new('dec', 'DECIMATE')
dec.ratio = min(1.0, NV / max(1, len(hm.vertices)))
bpy.ops.object.modifier_apply(modifier='dec')
for poly in hair.data.polygons:
    poly.use_smooth = True
print('MESHY hair decimated to %d vertices, %d faces' % (len(hair.data.vertices), len(hair.data.polygons)))
if 'lift' in opts:
    # --lift CM: where her head pokes through the hair's outer surface (the parting, the crown), that surface
    # is lifted to CM above her skin, the lift faded over its neighbours (2 rings) so it bends, not spikes.
    # Only vertices facing away from the head's middle (the outer surface): the hidden inner wall stays.
    LIFT = float(opts['lift']) / 100.0
    hb = bmesh.new()
    hb.from_mesh(hair.data)
    hb.verts.ensure_lookup_table()
    hb.normal_update()
    bme3 = bmesh.new()
    bme3.from_object(body.evaluated_get(dg), dg)
    bme3.transform(body.matrix_world)
    bvh3 = BVHTree.FromBMesh(bme3)
    hc = mathutils.Vector((0.0, 0.0, skin_top - 0.1))
    disp = {}
    for v in hb.verts:
        if v.normal.dot(v.co - hc) <= 0:
            continue
        loc, nrm, _, dist = bvh3.find_nearest(v.co)
        if loc is None:
            continue
        d = (v.co - loc).dot(nrm)
        if d < LIFT:
            disp[v.index] = nrm * (LIFT - d)
    for ring in range(2):
        add = {}
        for vi, dv in disp.items():
            for e in hb.verts[vi].link_edges:
                o_ = e.other_vert(hb.verts[vi]).index
                if o_ not in disp and o_ not in add:
                    add[o_] = dv * 0.5
        disp.update(add)
    for vi, dv in disp.items():
        hb.verts[vi].co += dv
    hb.to_mesh(hair.data)
    hb.free()
    bme3.free()
    print('MESHY lift: %d outer vertices moved clear of the skin (%.1f cm)' % (len(disp), LIFT * 100))

mat = bpy.data.materials.new('MeshyHair')
mat.use_nodes = True
mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.45, 0.12, 0.05, 1)
mat.node_tree.nodes['Principled BSDF'].inputs['Roughness'].default_value = 0.55
hair.data.materials.append(mat)
if 'HairCap' in bpy.data.objects:
    cmat = bpy.data.materials.new('HairCapDark')
    cmat.use_nodes = True
    cmat.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.2, 0.05, 0.025, 1)
    cobj = bpy.data.objects['HairCap']
    cobj.data.materials.clear()
    cobj.data.materials.append(cmat)
    for poly in cobj.data.polygons:
        poly.use_smooth = True

if 'obj' in opts:
    bpy.ops.object.select_all(action='DESELECT')
    hair.select_set(True)
    bpy.ops.wm.obj_export(filepath=opts['obj'], export_selected_objects=True, export_materials=False,
                          forward_axis='Y', up_axis='Z')

if 'render' in opts:
    keepn = {BODY, 'bodysuit A.Shape', 'Chunli Eyelashes_7118.Shape', 'MeshyHair', 'HairCap'}
    for o in bpy.data.objects:
        if o.type == 'MESH' and o.name not in keepn:
            o.hide_render = True
    skin = bpy.data.materials.new('skin')
    skin.use_nodes = True
    skin.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.78, 0.55, 0.45, 1)
    dark = bpy.data.materials.new('dark')
    dark.use_nodes = True
    dark.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.06, 0.06, 0.08, 1)
    for o in bpy.data.objects:
        if o.name == BODY:
            for sl in o.material_slots:
                nm = sl.material.name if sl.material else ''
                sl.material = dark if nm in ('Irises', 'Pupils', 'EyeSocket') else skin
        elif o.name in ('bodysuit A.Shape', 'Chunli Eyelashes_7118.Shape'):
            for sl in o.material_slots:
                sl.material = dark
    sc_ = bpy.context.scene
    sc_.render.engine = 'CYCLES'
    sc_.cycles.device = 'CPU'
    sc_.cycles.samples = 24
    sc_.render.resolution_x, sc_.render.resolution_y = 560, 640
    w = bpy.data.worlds.new('w')
    w.use_nodes = True
    w.node_tree.nodes['Background'].inputs['Color'].default_value = (0.05, 0.05, 0.055, 1)
    sc_.world = w
    sun = bpy.data.objects.new('sun', bpy.data.lights.new('sun', 'SUN'))
    sun.data.energy = 3.0
    sun.rotation_euler = (0.9, 0.2, -0.5)
    sc_.collection.objects.link(sun)
    fill = bpy.data.objects.new('fill', bpy.data.lights.new('fill', 'SUN'))
    fill.data.energy = 1.0
    fill.rotation_euler = (1.2, 0.0, 2.6)
    sc_.collection.objects.link(fill)
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc_.collection.objects.link(cam)
    sc_.camera = cam
    cam.data.lens = 85
    target = mathutils.Vector((0.0, 0.0, skin_top - 0.12))
    for tag, ang in (('front', 0), ('three', 35), ('side', 90), ('back', 180)):
        a = math.radians(ang)
        d = mathutils.Vector((math.sin(a), -math.cos(a), 0.0))
        cam.location = target + d * 1.35 + mathutils.Vector((0, 0, 0.02))
        cam.rotation_euler = (-d).to_track_quat('-Z', 'Y').to_euler()
        sc_.render.filepath = opts['render'] + '_' + tag + '.png'
        bpy.ops.render.render(write_still=True)

bpy.ops.wm.save_as_mainfile(filepath=out)
