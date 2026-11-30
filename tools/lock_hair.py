r"""Blender (headless): stylised hair made of solid tapered locks, from a strand (ribbon) hair mesh (2026-11-26).

    blender -b --factory-startup --python tools/lock_hair.py -- <model .fbx> <out .blend> [options]
        --hair NAME        the strand hair mesh (default Hair_MX_551322.Shape)
        --cap MATERIAL     its scalp cap's material, kept under the locks (default Gwou Cap)
        --locks N          how many locks (default 170)
        --slim K           tips drawn in toward the head by K of their distance from its middle (default 0.12)
        --rings N          cross-sections along a lock (default 8)
        --width CM         lock width limits, min:max (default 2.2:5.0)
        --flat K           thickness / width (default 0.22)
        --seed N           for the clustering and the length variation (default 1)
        --render PREFIX    front / three-quarter / side / back renders of the head with the locks
        --obj FILE         the hair as OBJ (with vertex colours) for model_prep
        --solid VOX:VERTS  one solid piece instead (2026-11-26): --solid-locks N (90) fat locks of --solid-width
                           CM (3.5:6.5) and --solid-flat K (0.5) melted with the cap at VOX cm, smoothed
                           (--solid-smooth N, 3) and cut to VERTS, grooves --groove CM (0.4) deep between the
                           locks; plus --strands N (20) loose strands on top

The ribbons (each a thin strip whose UV v runs root to tip) give the hairstyle's flow: each ribbon's centre line
is taken (its vertices averaged in bins along v), the ribbons are clustered by root and tip (k-means) into locks,
and each lock's spine is the mean of its members' lines (resampled by length). A lock is a flattened diamond
section swept along the spine, lying flat on the head (its wide side across, its thin side outward), widest a
little below the root and tapering to a point; lengths vary a little so the edge is ragged. The scalp cap stays
underneath so no gap shows. Colour per vertex: dark auburn at the roots to lighter at the tips, a lighter
streak along each lock's top, each lock a little different. UVs: each lock its own strip in a grid, for a
painted texture later.
"""
import math
import sys

import bpy
import bmesh
import mathutils
import numpy as np

args = sys.argv[sys.argv.index('--') + 1:]
src, out = args[0], args[1]
opts = {}
i = 2
while i < len(args):
    opts[args[i].lstrip('-')] = args[i + 1]
    i += 2
HAIR = opts.get('hair', 'Hair_MX_551322.Shape')
CAP = opts.get('cap', 'Gwou Cap')
K = int(opts.get('locks', '170'))
SLIM = float(opts.get('slim', '0.12'))  # tips drawn in toward the head by this share of their distance
R = int(opts.get('rings', '8'))
WMIN, WMAX = [float(x) / 100.0 for x in opts.get('width', '2.2:5.0').split(':')]
FLAT = float(opts.get('flat', '0.22'))
SEED = int(opts.get('seed', '1'))
rng = np.random.default_rng(SEED)

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=src)
h = bpy.data.objects[HAIR]
me = h.data
Mw = np.array(h.matrix_world)
n = len(me.vertices)
co = np.empty(n * 3, np.float32)
me.vertices.foreach_get('co', co)
co = co.reshape(-1, 3) @ Mw[:3, :3].T + Mw[:3, 3]

# Pieces (union-find over the edges).
ed = np.empty(len(me.edges) * 2, np.int32)
me.edges.foreach_get('vertices', ed)
par = np.arange(n)


def find(a):
    while par[a] != a:
        par[a] = par[par[a]]
        a = par[a]
    return a


for a, b in ed.reshape(-1, 2):
    ra, rb = find(a), find(b)
    if ra != rb:
        par[ra] = rb
_, piece = np.unique(np.array([find(v) for v in range(n)]), return_inverse=True)

uv = np.empty(len(me.loops) * 2, np.float32)
me.uv_layers.active.data.foreach_get('uv', uv)
lv = np.empty(len(me.loops), np.int32)
me.loops.foreach_get('vertex_index', lv)
vv = np.zeros(n, np.float32)
vv[lv] = uv.reshape(-1, 2)[:, 1]
pm = np.empty(len(me.polygons), np.int32)
me.polygons.foreach_get('material_index', pm)
cap_mi = next((i_ for i_, m in enumerate(me.materials) if m and m.name == CAP), -1)
cap_verts = set()
for p, mi in zip(me.polygons, pm):
    if mi == cap_mi:
        cap_verts.update(p.vertices)
cap_pieces = set(piece[list(cap_verts)]) if cap_verts else set()
cap_co = co[list(cap_verts)] if cap_verts else co
head_c = cap_co.mean(axis=0) - np.array([0.0, 0.0, 0.05])

# Each ribbon's centre line, root first.
BINS = 10
lines = []
order = np.argsort(piece, kind='stable')
bounds = np.searchsorted(piece[order], np.arange(piece.max() + 2))
for k in range(piece.max() + 1):
    if k in cap_pieces:
        continue
    idx = order[bounds[k]:bounds[k + 1]]
    if len(idx) < 8:
        continue
    v = vv[idx]
    lo, hi = v.min(), v.max()
    if hi - lo < 1e-4:
        continue
    b = np.minimum(((v - lo) / (hi - lo) * BINS).astype(int), BINS - 1)
    pts = [co[idx[b == j]].mean(axis=0) for j in range(BINS) if np.any(b == j)]
    if len(pts) < 4:
        continue
    lines.append(np.array(pts))
# Root end: each ribbon's end nearer the scalp cap (some ribbons' UVs run the other way).
from mathutils import kdtree
kd = kdtree.KDTree(len(cap_co))
for i_, p in enumerate(cap_co):
    kd.insert(p, i_)
kd.balance()
flipped = 0
for i_, L in enumerate(lines):
    if kd.find(L[-1])[2] < kd.find(L[0])[2]:
        lines[i_] = L[::-1]
        flipped += 1
print('LOCKS %d ribbons (%d turned root first)' % (len(lines), flipped))


def resample(L, m):
    d = np.r_[0.0, np.cumsum(np.linalg.norm(np.diff(L, axis=0), axis=1))]
    t = np.linspace(0.0, d[-1], m)
    return np.array([np.interp(t, d, L[:, a]) for a in range(3)]).T, d[-1]


rs = [resample(L, R) for L in lines]
curves = np.array([c for c, _ in rs])
lengths = np.array([l for _, l in rs])

def _kmeans_run(K_):
    r_ = np.random.default_rng(SEED)
    feat = np.hstack([curves[:, 0], curves[:, -1] * 0.5])
    cent = feat[r_.choice(len(feat), K_, replace=False)]
    for it in range(30):
        d2 = ((feat[:, None, :] - cent[None, :, :]) ** 2).sum(axis=2)
        lab = d2.argmin(axis=1)
        for c in range(K_):
            m = lab == c
            cent[c] = feat[m].mean(axis=0) if m.any() else feat[r_.integers(len(feat))]
    return lab, cent


_kmeans = {}


def make_locks(name, K_, wmin, wmax, flat, slim, cut_range=(0.85, 1.05), pick=None, pick_fn=None):
    """Locks from K_ clusters of the ribbons (only those in pick, or chosen by pick_fn(labels, centres)), as
    a mesh object; returns (object, [(point, t along the lock, its shade)])."""
    # k-means on root and tip (the tip counts half); cached by K_ (same seed, same clusters).
    if K_ in _kmeans:
        lab, cent = _kmeans[K_]
    else:
        lab, cent = _kmeans_run(K_)
        _kmeans[K_] = (lab, cent)
    if pick_fn is not None:
        pick = pick_fn(lab, cent)

    verts, faces, vcol, uvs, samples = [], [], [], [], []
    make_locks.spines = []  # (point, across, half width) along each lock, for --solid's grooves
    G = int(math.ceil(math.sqrt(K_ if pick is None else max(1, len(pick)))))
    made = 0
    for c in range(K_):
        m = lab == c
        if m.sum() == 0 or (pick is not None and c not in pick):
            continue
        spine = curves[m].mean(axis=0)
        # Width from the members' root spread across the lock; a lone ribbon gets the narrowest.
        roots = curves[m][:, 0]
        spread = np.linalg.norm(roots - roots.mean(axis=0), axis=1)
        W = float(np.clip(2.5 * (spread.mean() if len(roots) > 1 else 0.0) + wmin, wmin, wmax))
        # Ragged ends: the lock cut at 0.85..1.05 of its length (the spine extended a little past its end).
        cut = rng.uniform(*cut_range)
        d = np.r_[0.0, np.cumsum(np.linalg.norm(np.diff(spine, axis=0), axis=1))]
        ext = np.vstack([spine, spine[-1] + (spine[-1] - spine[-2]) * 0.6])
        de = np.r_[d, d[-1] + np.linalg.norm(spine[-1] - spine[-2]) * 0.6]
        t_ = np.linspace(0.0, d[-1] * cut, R)
        sp = np.array([np.interp(t_, de, ext[:, a]) for a in range(3)]).T
        # Slimmer: each point drawn toward the head's middle, more toward the tip; the root sunk 5 mm into the
        # scalp so no end stands up at the crown.
        for r in range(R):
            tt = r / (R - 1)
            sp[r] = head_c + (sp[r] - head_c) * (1.0 - slim * tt)
        rd = sp[0] - head_c
        sp[0] = sp[0] - rd / (np.linalg.norm(rd) + 1e-9) * 0.005
        shade = rng.uniform(0.85, 1.1)
        flick = rng.uniform(0.0, 0.012)  # the tip turned out a little (stylised flick), per lock
        base = len(verts)
        cell = (made % G, made // G)
        for r in range(R):
            t = r / (R - 1)
            p = sp[r]
            T = sp[min(r + 1, R - 1)] - sp[max(r - 1, 0)]
            T /= np.linalg.norm(T) + 1e-9
            out_ = p - head_c
            Nn = out_ - T * out_.dot(T)
            Nn /= np.linalg.norm(Nn) + 1e-9
            B = np.cross(T, Nn)
            prof = (1.0 - t) ** 0.9 * (0.9 + 0.1 * min(1.0, t * 4.0))
            w = W * prof
            make_locks.spines.append((p.copy(), B.copy(), max(w, 1e-4) / 2.0))
            th = w * flat
            q = p + Nn * th * 0.5  # sits on the head, not in it
            ring = [q - B * w / 2, q + Nn * th / 2, q + B * w / 2, q - Nn * th / 2]
            if t > 0.6:
                ring = [x + Nn * flick * ((t - 0.6) / 0.4) ** 2 for x in ring]
            if r == R - 1:
                ring = [p + Nn * flick]
            for j, x in enumerate(ring):
                verts.append(x)
                samples.append((x, t, shade))
                dark = (0.27, 0.075, 0.035)
                mid = (0.46, 0.15, 0.065)
                tip = (0.66, 0.27, 0.11)
                a = min(1.0, t * 2.0)
                col = [dark[k] + (mid[k] - dark[k]) * a if t < 0.5 else mid[k] + (tip[k] - mid[k]) * (t - 0.5) * 2.0
                       for k in range(3)]
                if len(ring) == 4 and j == 1:
                    col = [x_ * 1.18 for x_ in col]  # the top's streak
                vcol.append([min(1.0, x_ * shade) for x_ in col] + [1.0])
                uvs.append(((cell[0] + (j / 4.0 if len(ring) == 4 else 0.5)) / G, (cell[1] + t) / G))
        for r in range(R - 2):
            a0, a1 = base + r * 4, base + (r + 1) * 4
            for j in range(4):
                faces.append((a0 + j, a0 + (j + 1) % 4, a1 + (j + 1) % 4, a1 + j))
        tipv = base + (R - 1) * 4
        a0 = base + (R - 2) * 4
        for j in range(4):
            faces.append((a0 + j, a0 + (j + 1) % 4, tipv))
        faces.append((base + 3, base + 2, base + 1, base))  # the root closed
        made += 1

    lk = bpy.data.meshes.new(name)
    lk.from_pydata([tuple(v) for v in verts], [], faces)
    lk.update()
    ca = lk.color_attributes.new('Col', 'FLOAT_COLOR', 'POINT')
    for i_, c in enumerate(vcol):
        ca.data[i_].color = c
    ul = lk.uv_layers.new(name='UVMap')
    for poly in lk.polygons:
        for li in poly.loop_indices:
            ul.data[li].uv = uvs[lk.loops[li].vertex_index]
    for poly in lk.polygons:
        poly.use_smooth = True
    lock_ob = bpy.data.objects.new(name, lk)
    bpy.context.scene.collection.objects.link(lock_ob)
    return lock_ob, samples


# The scalp cap, separated from the strands, dark.
bm = bmesh.new()
bm.from_mesh(me)
bm.faces.ensure_lookup_table()
bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.material_index != cap_mi], context='FACES')
cm = bpy.data.meshes.new('HairCap')
bm.to_mesh(cm)
bm.free()
cap_ob = bpy.data.objects.new('HairCap', cm)
cap_ob.matrix_world = h.matrix_world
bpy.context.scene.collection.objects.link(cap_ob)
cc = cm.color_attributes.new('Col', 'FLOAT_COLOR', 'POINT')
for i_ in range(len(cm.vertices)):
    cc.data[i_].color = (0.27, 0.075, 0.035, 1.0)
for poly in cm.polygons:
    poly.use_smooth = True
mat = bpy.data.materials.new('HairLocks')
mat.use_nodes = True
nt = mat.node_tree
bsdf = nt.nodes['Principled BSDF']
attr = nt.nodes.new('ShaderNodeVertexColor')
attr.layer_name = 'Col'
nt.links.new(attr.outputs['Color'], bsdf.inputs['Base Color'])
bsdf.inputs['Roughness'].default_value = 0.6
cm.materials.clear()
cm.materials.append(mat)
h.hide_render = True
h.hide_viewport = True


def gradient(t, shade):
    dark, mid, tip = (0.27, 0.075, 0.035), (0.46, 0.15, 0.065), (0.66, 0.27, 0.11)
    if t < 0.5:
        c = [dark[k] + (mid[k] - dark[k]) * t * 2.0 for k in range(3)]
    else:
        c = [mid[k] + (tip[k] - mid[k]) * (t - 0.5) * 2.0 for k in range(3)]
    return [min(1.0, x * shade) for x in c] + [1.0]


parts = []
if 'solid' in opts:
    # (2026-11-26) One solid piece with depth: fat overlapping locks melted together with the scalp cap
    # (voxel remesh), so each lock stays as a raised ridge with grooves between and the tapered ends leave a
    # pointed edge; smoothed and cut down to VERTS. Coloured from the nearest lock point (root dark, tip light).
    vox, nverts = opts['solid'].split(':')
    SK = int(opts.get('solid-locks', '90'))
    sw = [float(x) / 100.0 for x in opts.get('solid-width', '3.5:6.5').split(':')]
    shell, samples = make_locks('HairShellLocks', SK, sw[0], sw[1], float(opts.get('solid-flat', '0.5')), SLIM,
                                cut_range=(0.88, 1.0))
    cap2 = cap_ob.copy()
    cap2.data = cap_ob.data.copy()
    bpy.context.scene.collection.objects.link(cap2)
    bpy.ops.object.select_all(action='DESELECT')
    shell.select_set(True)
    cap2.select_set(True)
    bpy.context.view_layer.objects.active = shell
    bpy.ops.object.join()
    shell.name = shell.data.name = 'HairSolid'
    rm = shell.modifiers.new('rm', 'REMESH')
    rm.mode = 'VOXEL'
    rm.voxel_size = float(vox) / 100.0
    sm = shell.modifiers.new('sm', 'SMOOTH')
    sm.factor, sm.iterations = 0.5, int(opts.get('solid-smooth', '3'))
    for mod in list(shell.modifiers):
        bpy.ops.object.modifier_apply(modifier=mod.name)
    from mathutils import kdtree as _kd
    # Grooves: each vertex moved along its normal by where it lies across its nearest lock (spine points
    # 1/4 apart between rings): its middle raised, its edges sunk, GROOVE cm from top to bottom.
    spines = make_locks.spines
    dense = []
    for a_ in range(len(spines) - 1):
        (p0, b0, h0), (p1, b1, h1) = spines[a_], spines[a_ + 1]
        if np.linalg.norm(p1 - p0) > 0.05:  # the next lock's root
            dense.append(spines[a_])
            continue
        for f_ in (0.0, 0.25, 0.5, 0.75):
            dense.append((p0 + (p1 - p0) * f_, b0 + (b1 - b0) * f_, h0 + (h1 - h0) * f_))
    gk = _kd.KDTree(len(dense))
    for i_, (q, _, _) in enumerate(dense):
        gk.insert(q, i_)
    gk.balance()
    GROOVE = float(opts.get('groove', '0.4')) / 100.0
    me_s = shell.data
    me_s.update()
    for v in me_s.vertices:
        hits = gk.find_n(v.co, 3)
        best = 0.0
        for _, j, _ in hits:
            q, b, hw = dense[j]
            across = abs(np.dot(np.array(v.co) - q, b / (np.linalg.norm(b) + 1e-9))) / hw
            best = max(best, max(0.0, 1.0 - across))
        ridge = math.sin(best * math.pi / 2.0)
        v.co += v.normal * GROOVE * (ridge - 0.6)
    sm2 = shell.modifiers.new('sm2', 'SMOOTH')
    sm2.factor, sm2.iterations = 0.5, 1
    bpy.ops.object.modifier_apply(modifier='sm2')
    dec = shell.modifiers.new('dec', 'DECIMATE')
    dec.ratio = min(1.0, int(nverts) / max(1, len(shell.data.vertices)))
    bpy.ops.object.modifier_apply(modifier='dec')
    from mathutils import kdtree as _kd
    sk = _kd.KDTree(len(samples))
    for i_, (x, t, sh) in enumerate(samples):
        sk.insert(x, i_)
    sk.balance()
    for a_ in list(shell.data.color_attributes):
        shell.data.color_attributes.remove(a_)
    col = shell.data.color_attributes.new('Col', 'FLOAT_COLOR', 'POINT')
    for v in shell.data.vertices:
        _, j, _ = sk.find(v.co)
        col.data[v.index].color = gradient(samples[j][1], samples[j][2])
    shell.data.materials.clear()
    shell.data.materials.append(mat)
    for poly in shell.data.polygons:
        poly.use_smooth = True
    parts.append(shell)
    cap_ob.hide_render = True
    print('LOCKS solid: %d locks melted at %s cm -> %d vertices' % (SK, vox, len(shell.data.vertices)))
    NS = int(opts.get('strands', '20'))
    if NS > 0:
        # A few loose strands on top: the fringe's locks first (tips in front of the face), then the sides', a
        # little longer than the solid piece so their points show past its edge.
        def pick_fn(lab_, cent_):
            tips = cent_[:, 3:] / 0.5
            front = [c for c in range(len(cent_)) if tips[c][1] < head_c[1] - 0.06 and np.any(lab_ == c)]
            front.sort(key=lambda c: tips[c][2])
            sides = [c for c in range(len(cent_)) if c not in front and np.any(lab_ == c) and abs(tips[c][0] - head_c[0]) > 0.07]
            sides.sort(key=lambda c: tips[c][2])
            return set(front[:NS * 3 // 5] + sides[:NS - min(len(front), NS * 3 // 5)])
        strands, _ = make_locks('HairStrands', int(opts.get('locks', '170')), 0.022, 0.034, 0.3, SLIM,
                                cut_range=(1.0, 1.08), pick_fn=pick_fn)
        strands.data.materials.clear()
        strands.data.materials.append(mat)
        parts.append(strands)
        print('LOCKS strands: %d vertices' % len(strands.data.vertices))
else:
    lock_ob, _ = make_locks('HairLocks', K, WMIN, WMAX, FLAT, SLIM)
    lock_ob.data.materials.append(mat)
    parts += [lock_ob, cap_ob]
    print('LOCKS %d vertices; cap %d vertices' % (len(lock_ob.data.vertices), len(cm.vertices)))

if 'obj' in opts:
    bpy.ops.object.select_all(action='DESELECT')
    for o in parts:
        o.select_set(True)
    bpy.ops.wm.obj_export(filepath=opts['obj'], export_selected_objects=True, export_colors=True,
                          export_materials=False, forward_axis='Y', up_axis='Z')

if 'render' in opts:
    keep = {'Genesis8Female.Shape', 'bodysuit A.Shape', 'Chunli Eyelashes_7118.Shape'} | {o.name for o in parts}
    for o in bpy.data.objects:
        if o.type == 'MESH' and o.name not in keep:
            o.hide_render = True
    skin = bpy.data.materials.new('skin')
    skin.use_nodes = True
    skin.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.78, 0.55, 0.45, 1)
    suit = bpy.data.materials.new('suit')
    suit.use_nodes = True
    suit.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.08, 0.09, 0.11, 1)
    eye = bpy.data.materials.new('eye')
    eye.use_nodes = True
    eye.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.05, 0.03, 0.02, 1)
    for o in bpy.data.objects:
        if o.name == 'Genesis8Female.Shape':
            for k_, sl in enumerate(o.material_slots):
                nm = sl.material.name if sl.material else ''
                sl.material = eye if nm in ('Irises', 'Pupils', 'EyeSocket') else skin
        elif o.name in ('bodysuit A.Shape', 'Chunli Eyelashes_7118.Shape'):
            for sl in o.material_slots:
                sl.material = suit
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 24
    sc.render.resolution_x, sc.render.resolution_y = 560, 640
    w = bpy.data.worlds.new('w')
    w.use_nodes = True
    w.node_tree.nodes['Background'].inputs['Color'].default_value = (0.05, 0.05, 0.055, 1)
    w.node_tree.nodes['Background'].inputs['Strength'].default_value = 1.0
    sc.world = w
    sun = bpy.data.objects.new('sun', bpy.data.lights.new('sun', 'SUN'))
    sun.data.energy = 3.0
    sun.rotation_euler = (0.9, 0.2, -0.5)
    sc.collection.objects.link(sun)
    fill = bpy.data.objects.new('fill', bpy.data.lights.new('fill', 'SUN'))
    fill.data.energy = 1.0
    fill.rotation_euler = (1.2, 0.0, 2.6)
    sc.collection.objects.link(fill)
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc.collection.objects.link(cam)
    sc.camera = cam
    cam.data.lens = 85
    target = mathutils.Vector((head_c[0], head_c[1], head_c[2] + 0.0))
    for tag, ang in (('front', 0), ('three', 35), ('side', 90), ('back', 180)):
        a = math.radians(ang)
        d = mathutils.Vector((math.sin(a), -math.cos(a), 0.0))  # she faces -Y
        cam.location = target + d * 1.35 + mathutils.Vector((0, 0, 0.02))
        cam.rotation_euler = (-d).to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = opts['render'] + '_' + tag + '.png'
        bpy.ops.render.render(write_still=True)

bpy.ops.wm.save_as_mainfile(filepath=out)
