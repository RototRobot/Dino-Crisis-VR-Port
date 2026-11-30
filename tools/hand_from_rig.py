r"""Blender (headless): the controller hands (step 111) taken from a rigged character's own right hand (step 144).

    blender -b --factory-startup --python tools/hand_from_rig.py -- <model .fbx/.blend> <out hands.bin>
        [--meshes "Name1,Name2"] [--prefix r] [--min-weight 0.5] [--preview preview.png] [--blend-seam CM] [--seam-max 0.12]

Every mesh (or the ones named) is searched for vertices weighted mostly to the right hand's bones (<prefix>Hand,
<prefix>Thumb*, <prefix>Carpal*, <prefix>Index*, <prefix>Mid*, <prefix>Ring*, <prefix>Pinky*: Genesis 8 names;
'hand_r' style names are tried too), in the rest pose. Triangles with all three corners on the hand are kept.

Placed by the bones, not by shape as hand_convert.py does: wrist (the hand bone's head) to fingers (the middle
finger's first joint) is the long axis, the thumb side runs from the little finger's knuckle to the index's,
the palm is the side the right hand's thumb cross makes. As hand_convert.py: a right hand in the controller's
space (OpenVR: x right, y up, z back, metres), fingers -z, palm -x, thumb +y, 18 cm long, the palm's middle at
the origin.

Each corner's colour is the material's base colour texture at its UV (a small area averaged), times the base
colour, so the hands keep the model's skin and gloves.

--blend-seam CM (2026-11-22, as model_prep's for the body, tools/seam_blend.py): where the surface runs on but its
UVs jump to another island (a vertex with two or more UVs in one material), each side's colour there is measured;
a step under --seam-max (0.12) in every channel and with no side under half another's brightness is faded (the fingers' top / side
tone line needs 0.3), each side toward the sides' mean, over
the corners within CM (3 if no number) of the seam on the model (smoothstep). The colours are per corner, so the
fade is per corner too.

Curl (step 145): the fingers are posed curled, by finger group (0 thumb, 1 index, 2 middle + ring + little),
halfway and fully, each about the axis across the bone toward the palm; the mod blends the open hand toward
those shapes by each controller's finger values. Full curl, degrees per joint (1, 2, 3): fingers 65 / 90 / 65,
thumb 15 / 35 / 45 (--curl-scale scales them all). Each group's sign is checked: its tip must move palmward.
The thumb's axis is turned about the bone to the one that brings its curled tip nearest the index finger.

File, little endian: 'DCHN', u32 version 3, u32 triangles, then per triangle float p[9], n[9], u32 argb[3],
then for group 0..2, for half then full: float dp[9], dn[9] (the change from the open p and n).
Version 2 (no curl) is the same without the deltas.
"""
import struct
import sys

import bpy
import mathutils
import numpy as np

args = sys.argv[sys.argv.index('--') + 1:]
src, out = args[0], args[1]
opts = {}
i = 2
while i < len(args):
    opts[args[i].lstrip('-')] = args[i + 1]
    i += 2
want = [m.strip() for m in opts['meshes'].split(',')] if 'meshes' in opts else None
prefix = opts.get('prefix', 'r')
min_w = float(opts.get('min-weight', '0.5'))
preview = opts.get('preview')
curl_scale = float(opts.get('curl-scale', '1.0'))
seam_cm = float(opts['blend-seam']) if opts.get('blend-seam') else 0.0
seam_max = float(opts.get('seam-max', '0.12'))  # the largest step faded (each channel); larger = a feature
inset = seam_cm > 0.0  # with --blend-seam, corners are sampled inside their triangles (see the loop below)
LENGTH = 0.18

bpy.ops.wm.read_factory_settings(use_empty=True)
if src.lower().endswith('.blend'):
    bpy.ops.wm.open_mainfile(filepath=src)
else:
    bpy.ops.import_scene.fbx(filepath=src)

# --texture-swap DIR (as model_prep's): an image whose name matches a file under DIR is read from that file.
if 'texture-swap' in opts:
    import os
    swap = {}
    for dp, dn, fn in os.walk(opts['texture-swap']):
        for f in fn:
            if f.lower().endswith(('.png', '.jpg', '.jpeg', '.tga', '.tif', '.tiff')):
                swap.setdefault(os.path.splitext(f)[0].lower(), os.path.join(dp, f))
    for img in bpy.data.images:
        new_ = swap.get(os.path.splitext(os.path.basename(bpy.path.abspath(img.filepath) or img.name))[0].lower())
        if new_:
            if img.packed_file:  # an FBX's embedded copy would win over the new path
                img.unpack(method='REMOVE')
            img.filepath = new_
            img.reload()
            print('HANDS texture swap: %s' % os.path.basename(new_))

arm = next(o for o in bpy.data.objects if o.type == 'ARMATURE')
# The pose cleared to the rest pose, so the open hand and the bones' rest heads agree.
for ob in bpy.data.objects:
    if ob.type == 'ARMATURE':
        ob.data.pose_position = 'POSE'
        for pbn in ob.pose.bones:
            pbn.rotation_mode = 'QUATERNION'
            pbn.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
            pbn.location = (0.0, 0.0, 0.0)
            pbn.scale = (1.0, 1.0, 1.0)
bpy.context.view_layer.update()
bones = arm.data.bones
FINGERS = ('Thumb', 'Carpal', 'Index', 'Mid', 'Ring', 'Pinky')


def is_hand(name):
    if name == prefix + 'Hand' or any(name.startswith(prefix + f) for f in FINGERS):
        return True
    low = name.lower()
    side = '_r' if prefix == 'r' else '_l'
    return low.endswith(side) and any(k in low for k in ('hand', 'thumb', 'index', 'middle', 'ring', 'pinky'))


def bone_head(*names):
    for n in names:
        if n in bones:
            return arm.matrix_world @ bones[n].head_local
    raise SystemExit('HANDS: no bone among %s' % (names,))


wrist = bone_head(prefix + 'Hand', 'hand_r')
mid1 = bone_head(prefix + 'Mid1', 'middle_01_r')
idx1 = bone_head(prefix + 'Index1', 'index_01_r')
pinky1 = bone_head(prefix + 'Pinky1', 'pinky_01_r')
A = (mid1 - wrist).normalized()          # wrist -> fingers
W = idx1 - pinky1                        # toward the thumb's side
W = (W - A * W.dot(A)).normalized()
palmN = W.cross(A).normalized()          # a right hand: A x palm = thumb side


def image_array(img):
    if img is None or not img.size[0]:
        return None
    if img.name not in image_array.cache:
        a = np.empty(img.size[0] * img.size[1] * 4, dtype=np.float32)
        img.pixels.foreach_get(a)
        image_array.cache[img.name] = a.reshape(img.size[1], img.size[0], 4)
    return image_array.cache.get(img.name)


image_array.cache = {}


def material_source(mat):
    base, img = (1.0, 1.0, 1.0), None
    if mat and mat.use_nodes:
        for n in mat.node_tree.nodes:
            if n.type == 'BSDF_PRINCIPLED':
                inp = n.inputs['Base Color']
                base = tuple(inp.default_value[:3])
                for l in inp.links:
                    if l.from_node.type == 'TEX_IMAGE':
                        img = l.from_node.image
        if img is None:
            img = next((n.image for n in mat.node_tree.nodes if n.type == 'TEX_IMAGE' and n.image), None)
    return base, image_array(img) if img else None


def sample(pix, uv, r=3):
    h, w = pix.shape[:2]
    x = int((uv[0] % 1.0) * (w - 1))
    y = int((uv[1] % 1.0) * (h - 1))
    patch = pix[max(0, y - r):y + r + 1, max(0, x - r):x + r + 1, :3]
    return patch.reshape(-1, 3).mean(axis=0)


def blend_seams(ob, me, uvl, sources, idx, cols, width, max_step=0.12):
    """--blend-seam: the corner colours of the kept triangles faded across UV seams (see the top)."""
    from mathutils import kdtree
    M = ob.matrix_world
    kept = [me.loop_triangles[ti] for ti in idx]
    # Per vertex and material, its distinct UVs (on the kept triangles) and the colour each side shows: the
    # mean of its corners' sampled colours there.
    uvs, side_cols = {}, {}
    for t, lt in enumerate(kept):
        for k, (v, l) in enumerate(zip(lt.vertices, lt.loops)):
            u = uvl[l].uv
            key = (round(u[0], 4), round(u[1], 4))
            uvs.setdefault((v, lt.material_index), {})[key] = u.copy()
            side_cols.setdefault((v, lt.material_index, key), []).append(cols[t][k])
    # Corners at one vertex and one UV are one point of the texture: one colour (the inset samples differ a little
    # by triangle, which showed as steps along the triangles' edges).
    for t, lt in enumerate(kept):
        for k, (v, l) in enumerate(zip(lt.vertices, lt.loops)):
            u = uvl[l].uv
            cols[t][k] = tuple(np.array(side_cols[(v, lt.material_index, (round(u[0], 4), round(u[1], 4)))]).mean(axis=0))
    seam, corr, skipped = [], [], 0
    for (v, mi), d in uvs.items():
        if len(d) < 2:
            continue
        sides = [(u, np.array(side_cols[(v, mi, key)]).mean(axis=0)) for key, u in d.items()]
        c = np.array([x for _, x in sides])
        mean = c.mean(axis=0)
        # A side much darker than skin is the gap under a glove's edge, not a tone to match.
        lum = [0.2126 * x[0] + 0.7152 * x[1] + 0.0722 * x[2] for x in c]
        dark = min(lum) < 0.5 * max(lum)
        if dark or np.abs(c - mean).max() > max_step / 2:
            skipped += 1
            if opts.get('seam-debug'):
                print('HANDS seam kept %s mat %d at %s: %s' % (ob.name, mi, tuple(round(x, 3) for x in M @ me.vertices[v].co),
                      ' / '.join('%d,%d,%d' % tuple(int(255 * y) for y in x) for _, x in sides)))
            continue
        seam.append((M @ me.vertices[v].co, mi))
        corr.append([(u, mean - x) for u, x in sides])
    if not seam:
        print('HANDS %s: no seams to blend (%d left as features)' % (ob.name, skipped))
        return
    kd = kdtree.KDTree(len(seam))
    for j, (p, _) in enumerate(seam):
        kd.insert(p, j)
    kd.balance()
    moved = 0
    for t, lt in enumerate(kept):
        for k, (v, l) in enumerate(zip(lt.vertices, lt.loops)):
            q = M @ me.vertices[v].co
            best = None
            for p, j, dist in kd.find_range(q, width):
                if seam[j][1] == lt.material_index and (best is None or dist < best[1]):
                    best = (j, dist)
            if best is None:
                continue
            j, dist = best
            u = uvl[l].uv
            cj = min(corr[j], key=lambda s_: (s_[0][0] - u[0]) ** 2 + (s_[0][1] - u[1]) ** 2)[1]
            a = 1.0 - dist / width
            a = a * a * (3.0 - 2.0 * a)
            cols[t][k] = tuple(min(1.0, max(0.0, cols[t][k][m] + cj[m] * a)) for m in range(3))
            moved += 1
    steps = np.array([np.abs(c).max() for cs in corr for _, c in cs])
    print('HANDS %s: %d seam vertices (%d left as features), half-steps mean %.3f max %.3f, %d corners faded' % (
        ob.name, len(seam), skipped, steps.mean(), steps.max(), moved))


sel = []   # (object, kept loop-triangle indices, colours per triangle)
for ob in bpy.data.objects:
    if ob.type != 'MESH' or (want and ob.name not in want):
        continue
    names = {g.index: g.name for g in ob.vertex_groups}
    hand_w = [sum(g.weight for g in v.groups if is_hand(names.get(g.group, ''))) for v in ob.data.vertices]
    keep = [w >= min_w for w in hand_w]
    if not any(keep):
        continue
    dg = bpy.context.evaluated_depsgraph_get()
    ev = ob.evaluated_get(dg)
    me = ev.to_mesh()
    me.calc_loop_triangles()
    uvl = me.uv_layers.active.data if me.uv_layers.active else None
    sources = [material_source(m) for m in me.materials] or [((0.8, 0.7, 0.6), None)]
    idx, cols = [], []
    for ti, lt in enumerate(me.loop_triangles):
        if not all(keep[v] for v in lt.vertices):
            continue
        base, pix = sources[min(lt.material_index, len(sources) - 1)]
        cs = []
        if inset and pix is not None and uvl:
            # (2026-11-22) A corner on an island's edge: its patch took in the dark gap between islands
            # (fingers' edges 19,12,11 beside 210,156,134). Each corner sampled up to 3 texels in from it,
            # toward its triangle's middle, with a 3x3 patch.
            h_, w_ = pix.shape[:2]
            U = [uvl[l].uv for l in lt.loops]
            cu = ((U[0][0] + U[1][0] + U[2][0]) / 3.0, (U[0][1] + U[1][1] + U[2][1]) / 3.0)
        for l in lt.loops:
            if inset and pix is not None and uvl:
                u = uvl[l].uv
                dx, dy = (cu[0] - u[0]) * (w_ - 1), (cu[1] - u[1]) * (h_ - 1)
                dl = (dx * dx + dy * dy) ** 0.5
                f = min(1.0, 3.0 / dl) if dl > 1e-6 else 0.0
                c = sample(pix, (u[0] + (cu[0] - u[0]) * f, u[1] + (cu[1] - u[1]) * f), 1)
            else:
                c = sample(pix, uvl[l].uv) if (pix is not None and uvl) else np.array((1.0, 1.0, 1.0))
            cs.append(tuple(min(1.0, max(0.0, c[k] * base[k])) for k in range(3)))
        idx.append(ti)
        cols.append(cs)
    if seam_cm > 0.0 and idx and uvl:
        blend_seams(ob, me, uvl, sources, idx, cols, seam_cm / 100.0, seam_max)
    ev.to_mesh_clear()
    print('HANDS %s: %d triangles' % (ob.name, len(idx)))
    if idx:
        sel.append((ob, idx, cols))
if not sel:
    raise SystemExit('HANDS: no triangle on the hand bones')


def evaluate():
    """The kept triangles' corners and normals in the current pose, in the world."""
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    res = []
    for ob, idx, _ in sel:
        ev = ob.evaluated_get(dg)
        me = ev.to_mesh()
        me.calc_loop_triangles()
        M = ob.matrix_world
        M3 = M.to_3x3()
        lts = me.loop_triangles
        for ti in idx:
            lt = lts[ti]
            ps = [M @ me.vertices[v].co for v in lt.vertices]
            ns = [(M3 @ mathutils.Vector(lt.split_normals[j])).normalized() for j in range(3)]
            res.append((ps, ns))
        ev.to_mesh_clear()
    return res


GROUPS = (('Thumb',), ('Index',), ('Mid', 'Ring', 'Pinky'))
ANGLES = {'Thumb': (15.0, 35.0, 45.0)}
thumb_phi = 0.0
FINGER_ANGLES = (65.0, 90.0, 65.0)
arm3_inv = arm.matrix_world.to_3x3().inverted()
palm_arm = (arm3_inv @ palmN).normalized()


def set_curl(group, amount, sign=1.0):
    for pbn in arm.pose.bones:
        pbn.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
    if group is None:
        return
    for name in GROUPS[group]:
        for j in range(3):
            bn = prefix + name + str(j + 1)
            if bn not in arm.pose.bones:
                continue
            b = bones[bn]
            d = (b.tail_local - b.head_local).normalized()
            axis = d.cross(palm_arm)
            if axis.length < 1e-4:
                continue
            if name == 'Thumb':
                # The thumb folds across the palm, not straight toward it: the axis turned by thumb_phi about
                # the bone (chosen below as the one bringing its tip nearest the index finger).
                a1 = axis.normalized()
                a2 = d.cross(a1).normalized()
                axis = a1 * float(np.cos(thumb_phi)) + a2 * float(np.sin(thumb_phi))
            kl = (b.matrix_local.to_3x3().inverted() @ axis.normalized()).normalized()
            deg = ANGLES.get(name, FINGER_ANGLES)[j] * amount * curl_scale * sign
            arm.pose.bones[bn].rotation_quaternion = mathutils.Quaternion(kl, float(np.radians(deg)))


def tip_palmward(group, sign):
    """How far the group's last joints' tails move toward the palm (armature space), fully curled."""
    set_curl(group, 1.0, sign)
    bpy.context.view_layer.update()
    tot = 0.0
    for name in GROUPS[group]:
        bn = prefix + name + '3'
        if bn in arm.pose.bones:
            tot += (arm.pose.bones[bn].tail - bones[bn].tail_local).dot(palm_arm)
    set_curl(None, 0.0)
    return tot


# The thumb's axis: the tip (fully curled) nearest the index's middle joint, a little in front of the palm.
target = bones[prefix + 'Index2'].head_local + palm_arm * (0.25 * (bones[prefix + 'Index2'].head_local -
                                                                   bones[prefix + 'Index1'].head_local).length)
best = None
for step in range(24):
    thumb_phi = step * np.pi / 12
    set_curl(0, 1.0)
    bpy.context.view_layer.update()
    dist = (arm.pose.bones[prefix + 'Thumb3'].tail - target).length
    if best is None or dist < best[0]:
        best = (dist, thumb_phi)
thumb_phi = best[1]
set_curl(None, 0.0)
print('HANDS thumb axis turned %d degrees (tip %.2f from the index)' % (round(np.degrees(thumb_phi)), best[0]))

signs = []
for g in range(3):
    plus, minus = tip_palmward(g, 1.0), tip_palmward(g, -1.0)
    signs.append(1.0 if (g == 0 or plus >= minus) else -1.0)  # the thumb's sign is in its axis
    print('HANDS curl group %d: palmward %+.4f / %+.4f' % (g, plus, minus))

set_curl(None, 0.0)
open_pose = evaluate()
tris = []
ci = 0
for ob, idx, cols in sel:
    for c in cols:
        tris.append((open_pose[ci][0], open_pose[ci][1], c))
        ci += 1
curled = []  # [group][level] -> evaluate()
for g in range(3):
    lv = []
    for amount in (0.5, 1.0):
        set_curl(g, amount, signs[g])
        lv.append(evaluate())
    curled.append(lv)
set_curl(None, 0.0)

allp = [p for ps, _, _ in tris for p in ps]
ts = [(p - wrist).dot(A) for p in allp]
lo, hi = min(ts), max(ts)
span = hi - lo
k = LENGTH / span
palm_mid = wrist + A * (lo + 0.45 * span)
src_m = mathutils.Matrix((A, palmN, A.cross(palmN))).transposed()
dst_m = mathutils.Matrix(((0, 0, -1), (-1, 0, 0), (0, 1, 0))).transposed()
R = dst_m @ src_m.inverted()


def argb(c):
    return 0xFF000000 | (int(c[0] * 255 + 0.5) << 16) | (int(c[1] * 255 + 0.5) << 8) | int(c[2] * 255 + 0.5)


with open(out, 'wb') as f:
    f.write(b'DCHN' + struct.pack('<II', 3, len(tris)))
    placed, fist = [], []
    for ti, (ps, ns, cs) in enumerate(tris):
        qs = [R @ ((p - palm_mid) * k) for p in ps]
        qn = [(R @ n).normalized() for n in ns]
        for q in qs:
            f.write(struct.pack('<3f', *q))
        for n in qn:
            f.write(struct.pack('<3f', *n))
        f.write(struct.pack('<3I', *[argb(c) for c in cs]))
        placed.append((qs, qn, cs))
        fq = [mathutils.Vector(q) for q in qs]
        fn = [mathutils.Vector(n) for n in qn]
        for g in range(3):
            for lvl in range(2):
                cps, cns = curled[g][lvl][ti]
                dq = [R @ ((p - palm_mid) * k) - q for p, q in zip(cps, qs)]
                dn = [(R @ n).normalized() - m for n, m in zip(cns, qn)]
                for v in dq:
                    f.write(struct.pack('<3f', *v))
                for v in dn:
                    f.write(struct.pack('<3f', *v))
                if lvl == 1:
                    for a in range(3):
                        fq[a] += dq[a]
                        fn[a] += dn[a]
        fist.append((fq, [n.normalized() for n in fn], cs))
pb = [p for qs, _, _ in placed for p in qs]
print('HANDS %d triangles, model length %.3f, bounds %s %s' % (
    len(placed), span, [round(min(p[i] for p in pb), 3) for i in range(3)],
    [round(max(p[i] for p in pb), 3) for i in range(3)]))

def draw_preview(placed, path):
    # Three flat-shaded views (side, top, front), painter's order, into a PNG through Blender's image API.
    Wd, Ht, S = 900, 300, 1200
    img = np.zeros((Ht, Wd, 3), dtype=np.float32) + 0.08
    zb = np.full((Ht, Wd), 1e9, dtype=np.float32)
    L = mathutils.Vector((0.3, 0.9, 0.3)).normalized()
    for ox, ax, ay, az in ((150, 2, 1, 0), (450, 0, 2, 1), (750, 0, 1, 2)):
        for qs, qn, cs in placed:
            xs = [ox + q[ax] * S for q in qs]
            ys = [150 - q[ay] * S for q in qs]
            zs = [-q[az] if az != 1 else q[az] for q in qs]
            x0, x1 = int(max(min(xs), ox - 150)), int(min(max(xs), ox + 149))
            y0, y1 = int(max(min(ys), 0)), int(min(max(ys), Ht - 1))
            den = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
            if abs(den) < 1e-9:
                continue
            nrm = (qn[0] + qn[1] + qn[2]).normalized()
            shade = 0.45 + 0.55 * max(0.0, nrm.dot(L))
            col = np.array([sum(c[i] for c in cs) / 3 for i in range(3)]) * shade
            for y in range(y0, y1 + 1):
                for x in range(x0, x1 + 1):
                    a = ((ys[1] - ys[2]) * (x - xs[2]) + (xs[2] - xs[1]) * (y - ys[2])) / den
                    b = ((ys[2] - ys[0]) * (x - xs[2]) + (xs[0] - xs[2]) * (y - ys[2])) / den
                    g = 1 - a - b
                    if a < 0 or b < 0 or g < 0:
                        continue
                    z = a * zs[0] + b * zs[1] + g * zs[2]
                    if z < zb[y, x]:
                        zb[y, x] = z
                        img[y, x] = col
    im = bpy.data.images.new('hands_preview', Wd, Ht)
    rgba = np.concatenate([img[::-1], np.ones((Ht, Wd, 1), dtype=np.float32)], axis=2)
    im.pixels.foreach_set(rgba.ravel())
    im.filepath_raw = path
    im.file_format = 'PNG'
    im.save()


if preview:
    draw_preview(placed, preview)
    stem = preview[:-4] if preview.lower().endswith('.png') else preview
    draw_preview(fist, stem + '_fist.png')
