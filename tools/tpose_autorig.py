"""Blender: rigs an unrigged character modelled in a T-pose as one skinned surface (an Adobe Fuse export,
the sci-fi female warrior). Used by model_prep.py --autorig-tpose.

Joints come from the mesh: the height and the ground, the arms' centre line (they stand out level from
the body), the legs' centre lines (the gap between them), the hands' fingers (grouped across the hand
beyond the knuckles; the thumb is the part of the hand reaching forward of the palm). Heights down the
body are human proportions of her height. Bones are named as body_convert's PLAIN rig expects (Hips,
Spine.001, Spine1, Spine2, Neck, Head, Shoulder/Arm/ForeArm/Hand, HandThumb1..3 ... HandPinky1..3,
UpLeg/Leg/Foot/ToeBase, .L / .R). Weights: the nearest bone, faded into the next across each joint over
a band as wide as the limb is thick (bone heat finds no solution with clothing layered over the body). Materials named in HEAD_ONLY (hat, hair, mask) go wholly to the head.
"""
import bpy
import mathutils
import mathutils.kdtree

HEAD_ONLY = ('hat', 'hair', 'mask', 'helmet', 'eye', 'lash')
# Thin layers worn over the skin take the weights of the skin right under them, so the two cannot part.
OVERLAY = ('glove',)


def seg_dist(p, a, b):
    ab = b - a
    t = max(0.0, min(1.0, (p - a).dot(ab) / max(1e-9, ab.dot(ab))))
    return (p - (a + ab * t)).length


def build(o):
    mw = o.matrix_world
    P = [mw @ v.co for v in o.data.vertices]
    lo = mathutils.Vector([min(p[k] for p in P) for k in range(3)])
    hi = mathutils.Vector([max(p[k] for p in P) for k in range(3)])
    ground, H = lo.z, hi.z - lo.z
    cx = (lo.x + hi.x) / 2
    span = hi.x - lo.x
    if span < 0.8 * H:
        raise SystemExit('PREP autorig-tpose: arms not out level (span %.2f, height %.2f): not a T-pose' % (span, H))

    def z(t):
        return ground + t * H

    # Facing: the feet reach further forward of the shins than back.
    shin = [p for p in P if z(0.15) < p.z < z(0.25) and abs(p.x - cx) < 0.15 * H]
    foot = [p for p in P if p.z < z(0.03) and abs(p.x - cx) < 0.15 * H]
    sy = sum(p.y for p in shin) / len(shin)
    fwd = -1.0 if sy - min(p.y for p in foot) > max(p.y for p in foot) - sy else 1.0
    # Her left: facing -Y her left is +X.
    lsign = 1.0 if fwd < 0 else -1.0
    print('PREP autorig-tpose: height %.2f, span %.2f, facing %sY' % (H, span, '+' if fwd > 0 else '-'))

    def mid_y(t, half, x0=None):
        """The front-back middle of the body's slice at height t (within half of the middle line, or
        of x0)."""
        c = cx if x0 is None else x0
        band = [p for p in P if abs(p.z - z(t)) < 0.01 * H and abs(p.x - c) < half]
        return (min(p.y for p in band) + max(p.y for p in band)) / 2

    J = {}
    # Heights as fractions of hers, from the Cammy pack's Mixamo rig, which converts true to the game
    # (first try, hip joints at 0.49 and knees at 0.265: legs short for the torso, so body_convert shrank
    # the torso, width and all, to 0.72 -- capture 1262). Depths from the body's own slices: the spine
    # from the pelvis's middle to the neck's (second try had it all at the chest's middle, which the bust
    # pushes forward: the spine stood straight up where hers leans back, capture 1318).
    # The hips at the hip joints' depth (the pelvis slice's middle is pushed back by the seat: the hips
    # came out tilted 12 degrees against the game's), the neck at the neck's middle.
    hip_y = sum(mid_y(0.47, 0.06 * H, cx + sg * 0.05 * H) for sg in (1, -1)) / 2
    neck_y = mid_y(0.825, 0.035 * H)
    J['Hips'] = mathutils.Vector((cx, hip_y, z(0.56)))
    for n, t in (('Spine.001', 0.62), ('Spine1', 0.68), ('Spine2', 0.74)):
        J[n] = mathutils.Vector((cx, hip_y + (neck_y - hip_y) * (t - 0.56) / (0.835 - 0.56), z(t)))

    for s, sg in (('L', lsign), ('R', -lsign)):
        far = hi.x if sg > 0 else lo.x

        def arm_at(x, w=0.01 * H):
            band = [p for p in P if abs(p.x - x) < w and p.z > z(0.6)]
            return mathutils.Vector((x, (min(p.y for p in band) + max(p.y for p in band)) / 2,
                                     (min(p.z for p in band) + max(p.z for p in band)) / 2))

        # The shoulder joint on the arm's own centre line (where the arm stands clear of the body), in
        # from the armpit: at 0.095 of her height the torso's shoulders stood 2.7 cm wider than the game's.
        # In the front part of the shoulder, as the ball of the joint is: on the arm's middle its arms sat
        # 6.7 cm behind the spine line, more than Regina's or Cammy's.
        sh = arm_at(cx + sg * 0.14 * H)
        sh.x = cx + sg * 0.08 * H
        sh.y += fwd * 0.011 * H
        wx = far - sg * 0.12 * H
        wr = arm_at(wx - sg * 0.01 * H)
        wr.x = wx
        el = arm_at((sh.x + wr.x) / 2)
        J['Shoulder.' + s] = mathutils.Vector((cx + sg * 0.02 * H, J['Spine2'].y, sh.z))
        J['Arm.' + s] = sh
        J['ForeArm.' + s] = el
        J['Hand.' + s] = wr
        hand(P, J, s, sg, wr, far, fwd, H)

        leg = [p for p in P if abs(p.z - z(0.33)) < 0.02 * H and (p.x - cx) * sg > 0]
        lx = (min(p.x for p in leg) + max(p.x for p in leg)) / 2
        ly = (min(p.y for p in leg) + max(p.y for p in leg)) / 2
        J['UpLeg.' + s] = mathutils.Vector((cx + 0.85 * (lx - cx), mid_y(0.47, 0.06 * H, lx), z(0.53)))
        J['Leg.' + s] = mathutils.Vector((lx, ly, z(0.275)))
        J['Foot.' + s] = mathutils.Vector((lx, sy, z(0.048)))
        ft = [p for p in P if p.z < z(0.05) and (p.x - cx) * sg > 0]
        toe_y = min(p.y for p in ft) if fwd < 0 else max(p.y for p in ft)
        J['ToeBase.' + s] = mathutils.Vector((lx, sy + 0.6 * (toe_y - sy), z(0.012)))
    J['Neck'] = mathutils.Vector((cx, neck_y, z(0.835)))
    head = [p for p in P if abs(p.z - z(0.88)) < 0.02 * H and abs(p.x - cx) < 0.06 * H]
    hy = (min(p.y for p in head) + max(p.y for p in head)) / 2
    J['Head'] = mathutils.Vector((cx, hy, z(0.875)))

    parent = {'Spine.001': 'Hips', 'Spine1': 'Spine.001', 'Spine2': 'Spine1', 'Neck': 'Spine2', 'Head': 'Neck'}
    tail = {'Hips': 'Spine.001', 'Spine.001': 'Spine1', 'Spine1': 'Spine2', 'Spine2': 'Neck', 'Neck': 'Head'}
    for s in 'LR':
        parent.update({'Shoulder.' + s: 'Spine2', 'Arm.' + s: 'Shoulder.' + s, 'ForeArm.' + s: 'Arm.' + s,
                       'Hand.' + s: 'ForeArm.' + s, 'UpLeg.' + s: 'Hips', 'Leg.' + s: 'UpLeg.' + s,
                       'Foot.' + s: 'Leg.' + s, 'ToeBase.' + s: 'Foot.' + s})
        tail.update({'Shoulder.' + s: 'Arm.' + s, 'Arm.' + s: 'ForeArm.' + s, 'ForeArm.' + s: 'Hand.' + s,
                     'Hand.' + s: 'HandMiddle1.' + s, 'UpLeg.' + s: 'Leg.' + s, 'Leg.' + s: 'Foot.' + s,
                     'Foot.' + s: 'ToeBase.' + s})
        for f in ('Thumb', 'Index', 'Middle', 'Ring', 'Pinky'):
            parent['Hand%s1.%s' % (f, s)] = 'Hand.' + s
            for k in (2, 3):
                parent['Hand%s%d.%s' % (f, k, s)] = 'Hand%s%d.%s' % (f, k - 1, s)
            tail['Hand%s1.%s' % (f, s)] = 'Hand%s2.%s' % (f, s)
            tail['Hand%s2.%s' % (f, s)] = 'Hand%s3.%s' % (f, s)
    ends = dict(J.pop('_ends'))

    arm_data = bpy.data.armatures.new('Armature')
    arm = bpy.data.objects.new('Armature', arm_data)
    bpy.context.scene.collection.objects.link(arm)
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='EDIT')
    eb = {}
    for n, p in J.items():
        e = arm_data.edit_bones.new(n)
        e.head = p
        eb[n] = e
    for n, e in eb.items():
        if n in tail:
            e.tail = J[tail[n]]
        elif n in ends:
            e.tail = ends[n]
        elif n == 'Head':
            e.tail = mathutils.Vector((J['Head'].x, J['Head'].y, hi.z))
        else:
            e.tail = e.head + mathutils.Vector((0, fwd * 0.05 * H, 0))
        if (e.tail - e.head).length < 1e-3 * H:
            e.tail = e.head + mathutils.Vector((0, 0, 0.02 * H))
        if n in parent:
            e.parent = eb[parent[n]]
        # Roll so each bone's z axis points up (or forward for a vertical bone): Blender's own heat
        # weighting does not care, but a tidy rest helps the preview.
        e.align_roll(mathutils.Vector((0, fwd, 0)) if abs((e.tail - e.head).normalized().z) > 0.7
                     else mathutils.Vector((0, 0, 1)))
    bpy.ops.object.mode_set(mode='OBJECT')

    # Weights: each vertex to its nearest bone, faded into the next one across a band at each joint as
    # wide as the limb is thick there (a smooth bend, not a crease: the first try's 1/distance^6 blend
    # creased the wrist, capture 1998).
    names = list(J)
    bones_ = {b.name: b for b in arm.data.bones}
    segs = {n: (arm.matrix_world @ b.head_local, arm.matrix_world @ b.tail_local) for n, b in bones_.items()}
    # The thumb's root bone lies inside the palm: the palm goes to the hand unless clearly the thumb's (a
    # bias on the hand itself pulled the glove's finger rims off the fingers when they curled).
    favour = {n: (1.4 if n.startswith('HandThumb1') else 1.0) for n in names}
    for n in names:
        o.vertex_groups.new(name=n)
    me = o.data
    head_only = set()
    for p in me.polygons:
        mat = me.materials[p.material_index] if p.material_index < len(me.materials) else None
        if mat and any(k in mat.name.lower() for k in HEAD_ONLY):
            head_only.update(p.vertices)
    vg = {n: o.vertex_groups[n] for n in names}

    def smooth(t):
        t = max(0.0, min(1.0, t))
        return t * t * (3 - 2 * t)

    # Pass 1: each vertex's bone, its place along it and its distance from it.
    info = {}
    for v in me.vertices:
        if v.index in head_only:
            continue
        p = P[v.index]
        b0 = min(names, key=lambda n: seg_dist(p, *segs[n]) * favour[n])
        h0, t0 = segs[b0]
        ax = (t0 - h0).normalized()
        al = (p - h0).dot(ax)
        info[v.index] = (b0, al, (p - h0 - ax * al).length, (t0 - h0).length)
    # Each joint's band from the limb's thickness there (the median distance of the bone's vertices
    # near its root), one width for every layer at that joint: skin and the glove over it bend alike
    # (per-vertex widths parted the glove's cuff from the wrist).
    near_r = {}
    for b0, al, r, ln in info.values():
        if abs(al) < 0.03 * H:
            near_r.setdefault(b0, []).append(r)
    # (A floor of 1.2% of her height spread each knuckle's bend 2 cm back over the hand, capture 4270:
    # the floor is now for the thin ones only.)
    band = {n: max(0.004 * H, 0.8 * sorted(rs)[len(rs) // 2]) for n, rs in near_r.items()}
    weights = {}
    for v in me.vertices:
        if v.index in head_only:
            vg['Head'].add([v.index], 1.0, 'REPLACE')
            continue
        p = P[v.index]
        b0, al, r, ln = info[v.index]
        t0 = segs[b0][1]
        wts = {b0: 1.0}
        par = bones_[b0].parent
        w = band.get(b0, 0.004 * H)
        if par is not None and al < w:
            k = smooth((al + w) / (2 * w))
            wts = {b0: k, par.name: 1.0 - k}
        elif bones_[b0].children:
            kid = min(bones_[b0].children, key=lambda c: seg_dist(p, *segs[c.name]))
            wk = band.get(kid.name, 0.004 * H)
            if (segs[kid.name][0] - t0).length < 0.02 * H and al > ln - wk:  # a child joined at this end
                k = smooth((al - (ln - wk)) / (2 * wk))
                wts = {b0: 1.0 - k, kid.name: k}
        weights[v.index] = wts
    overlay, skin = set(), set()
    for p in me.polygons:
        mat = me.materials[p.material_index] if p.material_index < len(me.materials) else None
        low = mat.name.lower() if mat else ''
        (overlay if any(k in low for k in OVERLAY) else skin).update(p.vertices)
    skin -= overlay | head_only
    if overlay and skin:
        tree = mathutils.kdtree.KDTree(len(skin))
        for i in skin:
            tree.insert(P[i], i)
        tree.balance()
        # Only where skin lies right under it: the glove has none under most of the hand (it was cut
        # away), and copying from the nearest skin there tied the palm to the wrist and the back of the
        # hand to the fingers (captures 3402, 4270).
        copied = 0
        for i in overlay - head_only:
            q, j, dd = tree.find(P[i])
            if dd < 0.006 * H:
                weights[i] = weights[j]
                copied += 1
        print('PREP autorig-tpose: %d of %d overlay vertices take the weights of the skin under them' % (
            copied, len(overlay - head_only)))
    for i, wts in weights.items():
        for n, x in wts.items():
            if x > 0.005:
                vg[n].add([i], x, 'REPLACE')
    mod = o.modifiers.new('Armature', 'ARMATURE')
    mod.object = arm
    o.parent = arm
    bpy.context.view_layer.update()
    print('PREP autorig-tpose: %d bones; %d vertices to the head (hat, hair, mask)' % (len(J), len(head_only)))
    return arm


def hand(P, J, s, sg, wr, far, fwd, H):
    """The fingers of one hand, palm down in the T-pose: four beyond the knuckles, grouped across the
    hand; the thumb reaches forward of the palm between the wrist and the knuckles."""
    L = abs(far - wr.x)
    pts = [p for p in P if (p.x - wr.x) * sg > 0 and abs(p.z - wr.z) < 0.6 * L]
    kx = wr.x + sg * 0.45 * L
    # The palm's front-back extent, near the wrist (before the thumb leaves it).
    palm = [p for p in pts if abs(p.x - (wr.x + sg * 0.15 * L)) < 0.05 * L]
    py0, py1 = min(p.y for p in palm), max(p.y for p in palm)
    front = py0 if fwd < 0 else py1  # the thumb's side

    # Four fingers: beyond the knuckles, k-means across the hand (y).
    fing = [p for p in pts if (p.x - kx) * sg > 0.15 * L]
    ys = sorted(p.y for p in fing)
    cent = [ys[int(len(ys) * q)] for q in (0.12, 0.38, 0.62, 0.88)]
    for _ in range(20):
        acc = [[] for _ in cent]
        for p in fing:
            acc[min(range(4), key=lambda k: abs(p.y - cent[k]))].append(p)
        cent = [sum(p.y for p in a) / len(a) if a else c for a, c in zip(acc, cent)]
    order = sorted(range(4), key=lambda k: cent[k] * (-fwd))  # nearest the thumb first: the index
    ends = []
    for name, k in zip(('Index', 'Middle', 'Ring', 'Pinky'), order):
        mine = [p for p in fing if min(range(4), key=lambda j: abs(p.y - cent[j])) == k]
        tipx = max(p.x * sg for p in mine) * sg
        near = [p for p in mine if abs(p.x - tipx) < 0.06 * L]
        tip = mathutils.Vector((tipx, sum(p.y for p in near) / len(near), sum(p.z for p in near) / len(near)))
        base = [p for p in mine if abs(p.x - (kx + sg * 0.2 * L)) < 0.06 * L] or mine
        kn = mathutils.Vector((kx, sum(p.y for p in base) / len(base), sum(p.z for p in base) / len(base)))
        kn.z = min(kn.z, wr.z)
        J['Hand%s1.%s' % (name, s)] = kn
        J['Hand%s2.%s' % (name, s)] = kn + 0.45 * (tip - kn)
        J['Hand%s3.%s' % (name, s)] = kn + 0.75 * (tip - kn)
        ends.append(('Hand%s3.%s' % (name, s), tip))
    # The thumb: the hand's points forward of the palm, short of the knuckles.
    th = [p for p in pts if (p.y - front) * fwd > 0 and (kx - p.x) * sg > -0.25 * L]
    if not th:
        th = sorted(pts, key=lambda p: p.y * fwd)[-max(1, len(pts) // 20):]
    tip = max(th, key=lambda p: (p - wr).length)
    # Its root inside the palm, a little in from the thumb's side and below the wrist's middle.
    base = mathutils.Vector((wr.x + sg * 0.12 * L, (front + (py0 + py1) / 2) / 2, wr.z - 0.1 * L))
    J['HandThumb1.' + s] = base
    J['HandThumb2.' + s] = base + 0.45 * (tip - base)
    J['HandThumb3.' + s] = base + 0.75 * (tip - base)
    ends.append(('HandThumb3.' + s, tip.copy()))
    J.setdefault('_ends', []).extend(ends)
    print('PREP autorig-tpose: %s hand %.2f long, knuckles at x %.2f, thumb tip %s' % (
        s, L, kx, tuple(round(c, 2) for c in tip)))
