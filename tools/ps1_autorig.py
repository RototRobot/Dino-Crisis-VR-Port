"""Blender: rigs an unrigged PS1-style character made of separate rigid pieces (the RE3 Jill model).

Used by model_prep.py --autorig. The mesh's pieces (connected parts) are told apart by place and size:
head (the top), torso (below it, in the middle), arms (a left-right pair beside the torso), hands (a
small pair below them), hips (in the middle, below the torso: hips and both thighs in one), lower legs
(the bottom pair, feet included). Joints come from their bounds; bones are named as model_prep and
body_convert's PLAIN rig expect (Hips, Spine.001, Neck, Head, Arm.L, ForeArm.L, Hand.L, UpLeg.L, Leg.L,
Foot.L, ToeBase.L ...). Each piece goes to its bone; an arm is split at the elbow, the hips piece at the
thighs and a lower leg at the ankle, blended over a short band so the bends stay closed.
"""
import bmesh
import bpy
import mathutils


def pieces(o):
    bm = bmesh.new()
    bm.from_mesh(o.data)
    bm.verts.ensure_lookup_table()
    seen, out = set(), []
    for v in bm.verts:
        if v.index in seen:
            continue
        stack, comp = [v], []
        seen.add(v.index)
        while stack:
            x = stack.pop()
            comp.append(x.index)
            for e in x.link_edges:
                y = e.other_vert(x)
                if y.index not in seen:
                    seen.add(y.index)
                    stack.append(y)
        out.append(comp)
    bm.free()
    return out


def build(o):
    mw = o.matrix_world
    P = [mw @ v.co for v in o.data.vertices]
    parts = []
    for comp in pieces(o):
        ps = [P[i] for i in comp]
        lo = mathutils.Vector([min(p[k] for p in ps) for k in range(3)])
        hi = mathutils.Vector([max(p[k] for p in ps) for k in range(3)])
        parts.append({'v': comp, 'lo': lo, 'hi': hi, 'c': (lo + hi) / 2})
    top = max(p['hi'].z for p in parts)
    bottom = min(p['lo'].z for p in parts)
    H = top - bottom
    cx = sum(p['c'].x * len(p['v']) for p in parts) / sum(len(p['v']) for p in parts)
    central = [p for p in parts if p['lo'].x < cx < p['hi'].x]  # pieces across the middle line
    side = [p for p in parts if p not in central]
    central.sort(key=lambda p: -p['hi'].z)
    if len(central) < 3 or len(side) < 6:
        raise SystemExit('PREP autorig: pieces not as expected (%d central, %d side)' % (len(central), len(side)))
    head, torso, hips = central[0], central[1], central[2]
    legs = sorted([p for p in side if p['lo'].z < bottom + 0.05 * H], key=lambda p: p['c'].x)
    rest = [p for p in side if p not in legs]
    big = sorted(rest, key=lambda p: -(p['hi'].z - p['lo'].z))
    arms = sorted(big[:2], key=lambda p: p['c'].x)
    hands = sorted(big[2:4], key=lambda p: p['c'].x)
    if len(legs) != 2 or len(arms) != 2 or len(hands) != 2:
        raise SystemExit('PREP autorig: limbs not found (legs %d, arms %d, hands %d)' % (len(legs), len(arms), len(hands)))
    for p in (head, torso, hips):
        p['on'] = True
    # Facing: the feet reach further forward of the shins than back.
    lp = legs[0]
    shin = [P[i] for i in lp['v'] if P[i].z > lp['lo'].z + 0.5 * (lp['hi'].z - lp['lo'].z)]
    foot = [P[i] for i in lp['v'] if P[i].z < lp['lo'].z + 0.1 * (lp['hi'].z - lp['lo'].z)]
    sy = sum(p.y for p in shin) / len(shin)
    fwd = 1.0 if max(p.y for p in foot) - sy > sy - min(p.y for p in foot) else -1.0
    # Her left: facing +Y her left is -X; facing -Y it is +X.
    left_is_low_x = fwd > 0
    L = {'arm': arms[0] if left_is_low_x else arms[1], 'hand': hands[0] if left_is_low_x else hands[1],
         'leg': legs[0] if left_is_low_x else legs[1]}
    R = {'arm': arms[1] if left_is_low_x else arms[0], 'hand': hands[1] if left_is_low_x else hands[0],
         'leg': legs[1] if left_is_low_x else legs[0]}
    print('PREP autorig: %d pieces, height %.2f, facing %sY' % (len(parts), H, '+' if fwd > 0 else '-'))

    J = {}
    waist = (torso['lo'].z + hips['hi'].z) / 2
    J['Hips'] = mathutils.Vector((cx, hips['c'].y, waist))
    J['Spine.001'] = mathutils.Vector((cx, torso['c'].y, waist + 0.25 * (torso['hi'].z - waist)))
    # The neck pivot low in the torso's top, so a nod turns the head's neck inside it (step 126: a gap
    # opened at the back of Jill's neck).
    neck = torso['hi'].z - 0.35 * (torso['hi'].z - head['lo'].z) - 0.01 * H
    J['Neck'] = mathutils.Vector((cx, head['c'].y, neck))
    J['Head'] = mathutils.Vector((cx, head['c'].y, neck + 0.1 * (head['hi'].z - neck)))
    knee_z = (legs[0]['hi'].z + legs[1]['hi'].z) / 2
    for s, d in (('L', L), ('R', R)):
        a, h, lg = d['arm'], d['hand'], d['leg']
        # The shoulder joint near the arm piece's inner edge (step 126): at the piece's middle the arms
        # stood wider than the game's shoulders and were pulled in, the torso's shoulders left sticking out.
        inner = a['lo'].x if abs(a['lo'].x - cx) < abs(a['hi'].x - cx) else a['hi'].x
        sx = inner + 0.15 * (a['c'].x - inner) * 2
        sh = mathutils.Vector((sx, a['c'].y, a['hi'].z - 0.06 * (a['hi'].z - a['lo'].z)))
        wr = mathutils.Vector((h['c'].x, h['c'].y, h['hi'].z))
        J['Shoulder.' + s] = mathutils.Vector(((cx + sh.x) / 2, sh.y, sh.z))
        J['Arm.' + s] = sh
        J['ForeArm.' + s] = (sh + wr) / 2
        J['Hand.' + s] = wr
        kx = lg['c'].x
        thigh_x = cx + 0.8 * (kx - cx)
        J['UpLeg.' + s] = mathutils.Vector((thigh_x, hips['c'].y, waist - 0.3 * (waist - knee_z)))
        J['Leg.' + s] = mathutils.Vector((kx, lg['c'].y, lg['hi'].z))
        ankle_z = lg['lo'].z + 0.13 * (lg['hi'].z - lg['lo'].z)
        J['Foot.' + s] = mathutils.Vector((kx, sy if lg is lp else lg['c'].y, ankle_z))
        J['ToeBase.' + s] = mathutils.Vector((kx, J['Foot.' + s].y + fwd * 0.45 * (lg['hi'].y - lg['lo'].y), lg['lo'].z))
    parent = {'Spine.001': 'Hips', 'Neck': 'Spine.001', 'Head': 'Neck'}
    for s in 'LR':
        parent.update({'Shoulder.' + s: 'Spine.001', 'Arm.' + s: 'Shoulder.' + s, 'ForeArm.' + s: 'Arm.' + s,
                       'Hand.' + s: 'ForeArm.' + s, 'UpLeg.' + s: 'Hips', 'Leg.' + s: 'UpLeg.' + s,
                       'Foot.' + s: 'Leg.' + s, 'ToeBase.' + s: 'Foot.' + s})
    tail = {'Hips': 'Spine.001', 'Spine.001': 'Neck', 'Neck': 'Head'}
    for s in 'LR':
        tail.update({'Shoulder.' + s: 'Arm.' + s, 'Arm.' + s: 'ForeArm.' + s, 'ForeArm.' + s: 'Hand.' + s,
                     'UpLeg.' + s: 'Leg.' + s, 'Leg.' + s: 'Foot.' + s, 'Foot.' + s: 'ToeBase.' + s})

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
        elif n == 'Head':
            e.tail = e.head + mathutils.Vector((0, 0, 0.5 * (head['hi'].z - neck)))
        elif n.startswith('Hand'):
            e.tail = e.head + mathutils.Vector((0, 0, -(e.head.z - min(P[i].z for i in (L if n.endswith('L') else R)['hand']['v']))))
        else:
            e.tail = e.head + mathutils.Vector((0, fwd * 0.1 * H, 0))
        if (e.tail - e.head).length < 1e-3 * H:
            e.tail = e.head + mathutils.Vector((0, 0, 0.02 * H))
        if n in parent:
            e.parent = eb[parent[n]]
    bpy.ops.object.mode_set(mode='OBJECT')

    groups = {n: o.vertex_groups.new(name=n) for n in J}
    band = 0.04 * H

    def put(i, a, b, t):
        """t = 0 all a, 1 all b."""
        t = max(0.0, min(1.0, t))
        if t < 1.0:
            groups[a].add([i], 1.0 - t, 'ADD')
        if t > 0.0:
            groups[b].add([i], t, 'ADD')

    # The head piece's neck part blends onto the chest, so it stretches rather than parting.
    nb = head['lo'].z + 0.6 * (torso['hi'].z - head['lo'].z)
    for i in head['v']:
        put(i, 'Spine.001', 'Head', (P[i].z - head['lo'].z) / max(1e-6, nb - head['lo'].z))
    for i in torso['v']:
        # The torso's foot joins the hips softly.
        put(i, 'Hips', 'Spine.001', (P[i].z - (waist - band)) / (2 * band))
    for s, d in (('L', L), ('R', R)):
        ez = J['ForeArm.' + s].z
        for i in d['arm']['v']:
            put(i, 'ForeArm.' + s, 'Arm.' + s, (P[i].z - (ez - band)) / (2 * band))
        for i in d['hand']['v']:
            groups['Hand.' + s].add([i], 1.0, 'REPLACE')
        az = J['Foot.' + s].z
        for i in d['leg']['v']:
            put(i, 'Foot.' + s, 'Leg.' + s, (P[i].z - (az - band * 0.5)) / band)
    for i in hips['v']:
        p = P[i]
        s = 'L' if (p.x < cx) == left_is_low_x else 'R'
        tz = J['UpLeg.' + s].z
        put(i, 'UpLeg.' + s, 'Hips', (p.z - (tz - band)) / (2 * band))
    mod = o.modifiers.new('Armature', 'ARMATURE')
    mod.object = arm
    o.parent = arm
    print('PREP autorig: %d bones; waist %.2f, knees %.2f' % (len(J), waist, knee_z))
    return arm
