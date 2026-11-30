r"""model_prep --boots (2026-11-21): a separate boot model in place of a character's own footwear.

    --boots FILE.fbx[:TOE_DEG]

1. Flat feet. A figure posed for high heels (Daz: the foot turned steeply down, the toes back up) is turned to
   a flat foot: each foot bone turned toes-up about her left-right axis until its ankle-to-toe-joint line runs
   TOE_DEG (default 25) below level, each toe bone turned back by as much so the toes stay as they were against
   the foot's line, and that pose baked into every skinned mesh and the rest pose.
2. The boot. FILE holds one boot (all its meshes joined, materials kept); it is cut down (its base to about 3000
   vertices, other parts to about 1500 together), its toe found as the end its laces / front parts are toward
   (else -Y, the way the figure faces), scaled so its sole is the foot's length plus 2.5 cm, centred on the
   foot across, its heel 1 cm behind the foot's heel and its sole 1 cm under the foot's lowest point; a
   mirrored copy goes on the other foot.
3. Skinned from the body: each boot vertex takes the bone weights of the nearest point on the figure's body
   mesh (Data Transfer, nearest face, interpolated), then rides the armature.
The figure's own footwear goes with --drop.
"""
import bpy
import bmesh
import mathutils

FOOT = {'l': ('lFoot', 'LeftFoot', 'mixamorig:LeftFoot'), 'r': ('rFoot', 'RightFoot', 'mixamorig:RightFoot')}
TOE = {'l': ('lToe', 'LeftToeBase', 'mixamorig:LeftToeBase'), 'r': ('rToe', 'RightToeBase', 'mixamorig:RightToeBase')}


def _bone(arm, names):
    return next((arm.data.bones[n] for n in names if n in arm.data.bones), None)


def _foot_verts(body, arm, side):
    """World positions of the body's vertices weighted mostly to that foot (foot, metatarsals, toes)."""
    pre = 'l' if side == 'l' else 'r'
    names = {g.index: g.name for g in body.vertex_groups}

    def foot_group(n):
        low = n.lower()
        return (n.startswith(pre) and any(k in n for k in ('Foot', 'Metatarsals', 'Toe'))) or \
               (('left' if side == 'l' else 'right') in low and ('foot' in low or 'toe' in low))
    ev = body.evaluated_get(bpy.context.evaluated_depsgraph_get())
    me = ev.to_mesh()
    out = []
    for v, ve in zip(body.data.vertices, me.vertices):
        if sum(g.weight for g in v.groups if foot_group(names.get(g.group, ''))) >= 0.5:
            out.append(body.matrix_world @ ve.co)
    ev.to_mesh_clear()
    return out


def _leg_verts(body, arm, side):
    """World positions of the body's vertices weighted mostly to that side's shin or foot."""
    pre = 'l' if side == 'l' else 'r'
    names = {g.index: g.name for g in body.vertex_groups}

    def leg_group(n):
        low = n.lower()
        return (n.startswith(pre) and any(k in n for k in ('Shin', 'Foot', 'Metatarsals', 'Toe'))) or \
               (('left' if side == 'l' else 'right') in low and any(k in low for k in ('leg', 'calf', 'foot')))
    ev = body.evaluated_get(bpy.context.evaluated_depsgraph_get())
    me = ev.to_mesh()
    out = [body.matrix_world @ ve.co for v, ve in zip(body.data.vertices, me.vertices)
           if sum(g.weight for g in v.groups if leg_group(names.get(g.group, ''))) >= 0.5]
    ev.to_mesh_clear()
    return out


def _bake_pose(arm):
    """The armature's current pose into every skinned mesh and into the rest pose."""
    bpy.context.view_layer.update()
    for o in [o for o in bpy.data.objects if o.type == 'MESH']:
        mod = next((m for m in o.modifiers if m.type == 'ARMATURE'), None)
        if not mod:
            continue
        if o.data.shape_keys:
            print('PREP boots: %s shape keys dropped to bake the pose' % o.name)
            o.shape_key_clear()
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.modifier_apply(modifier=mod.name)
        m2 = o.modifiers.new('Armature', 'ARMATURE')
        m2.object = arm
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='POSE')
    bpy.ops.pose.armature_apply()
    bpy.ops.object.mode_set(mode='OBJECT')


def _clear_pose(arm):
    for pb in arm.pose.bones:
        pb.rotation_mode = 'QUATERNION'
        pb.location, pb.rotation_quaternion, pb.scale = (0, 0, 0), (1, 0, 0, 0), (1, 1, 1)


def flatten_feet(arm, toe_deg, bake=True, quiet=False):
    R3 = arm.matrix_world.to_3x3().normalized()
    for pb in arm.pose.bones:
        pb.rotation_mode = 'QUATERNION'
        pb.location, pb.rotation_quaternion, pb.scale = (0, 0, 0), (1, 0, 0, 0), (1, 1, 1)
    side_axis = mathutils.Vector((1.0, 0.0, 0.0))  # her left-right, world
    turned = []
    for s in ('l', 'r'):
        foot, toe = _bone(arm, FOOT[s]), _bone(arm, TOE[s])
        if not foot or not toe:
            print('PREP boots: no foot / toe bone on side %s, feet left as they are' % s)
            continue
        a = arm.matrix_world @ foot.head_local
        t = arm.matrix_world @ toe.head_local
        d = t - a
        now = mathutils.Vector((0, d.y, d.z)).normalized()
        down = -now.z
        import math
        cur = math.degrees(math.asin(max(-1.0, min(1.0, down))))
        turn = cur - toe_deg
        if turn <= 1.0:
            if not quiet:
                print('PREP boots: %s foot already %.0f degrees down, not turned' % (s, cur))
            continue
        # Toes up: the turn about her left-right axis that lifts the toe end (sign checked on the line).
        for sign in (1.0, -1.0):
            q = mathutils.Quaternion(side_axis, math.radians(turn) * sign)
            if (q @ d).z > d.z:
                break
        axis_arm = (R3.inverted() @ side_axis).normalized()
        qa = mathutils.Quaternion(axis_arm, math.radians(turn) * sign)
        for b, qq in ((foot, qa), (toe, qa.inverted())):
            rest_q = b.matrix_local.to_quaternion()
            arm.pose.bones[b.name].rotation_quaternion = rest_q.inverted() @ qq @ rest_q
        turned.append('%s %.0f -> %.0f' % (foot.name, cur, toe_deg))
    if not bake:
        bpy.context.view_layer.update()
        return
    if turned:
        _bake_pose(arm)
    print('PREP boots: feet turned: %s' % (turned or 'none'))


def _heel_lift(body, arm):
    """Both feet: how far the heel's underside is above the ball's (the toes' end), and the foot's length."""
    lifts, lens = [], []
    for s in ('l', 'r'):
        foot = _bone(arm, FOOT[s])
        fv = _foot_verts(body, arm, s)
        if not foot or not fv:
            continue
        a = arm.matrix_world @ arm.pose.bones[foot.name].head
        back = [p.z for p in fv if p.y > a.y]
        front = [p.z for p in fv if p.y < a.y - 0.06]
        if back and front:
            lifts.append(min(back) - min(front))
            lens.append(max(p.y for p in fv) - min(p.y for p in fv))
    return (sum(lifts) / len(lifts), sum(lens) / len(lens)) if lifts else (None, None)


def _boot_seat(P, lo, hi):
    """The boot's heel seat over its ball (outsole heights): slices from the back, past the heel counter's curve
    and the heel block (on the ground), the next slice's lowest point."""
    n = 20
    mins = []
    for i in range(n):
        y0 = lo.y + (hi.y - lo.y) * i / n
        y1 = lo.y + (hi.y - lo.y) * (i + 1) / n
        zs = [p.z for p in P if y0 <= p.y < y1]
        mins.append(min(zs) - lo.z if zs else None)
    k = n - 1
    while k >= 0 and (mins[k] is None or mins[k] > 0.005):
        k -= 1
    while k >= 0 and mins[k] is not None and mins[k] <= 0.005:
        k -= 1
    return mins[k] if k >= 0 and mins[k] is not None else 0.0


def _decimate(o, verts):
    if len(o.data.vertices) <= verts:
        return
    m = o.modifiers.new('cut', 'DECIMATE')
    m.ratio = max(0.02, verts / len(o.data.vertices))
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.modifier_apply(modifier=m.name)


def add_boots(path, toe_deg=0.0):
    arm = next(o for o in bpy.data.objects if o.type == 'ARMATURE')
    body = max((o for o in bpy.data.objects if o.type == 'MESH' and any(m.type == 'ARMATURE' for m in o.modifiers)),
               key=lambda o: len(o.vertex_groups))

    before = set(bpy.data.objects)
    bpy.ops.import_scene.fbx(filepath=path)
    new = [o for o in bpy.data.objects if o not in before]
    parts = [o for o in new if o.type == 'MESH']
    for o in new:
        if o.type != 'MESH':
            continue
        mw = o.matrix_world.copy()
        o.parent = None
        o.matrix_world = mw
    for o in [o for o in new if o.type != 'MESH']:
        bpy.data.objects.remove(o)
    # Solid boots: an FBX that wires its colour texture into Alpha too (the vintage boots' does) would have a
    # dark leather read as nearly clear and cut away.
    for o in parts:
        for mat in o.data.materials:
            if mat and mat.node_tree:
                for ln in [l for l in mat.node_tree.links if l.to_socket.name == 'Alpha']:
                    mat.node_tree.links.remove(ln)
                    print('PREP boots: %s alpha link removed (solid)' % mat.name)
    # Cut down: the base keeps the shape, the small parts (hooks, laces) need far less.
    base = max(parts, key=lambda o: sum(p.area for p in o.data.polygons))
    small = [o for o in parts if o is not base]
    _decimate(base, 3000)
    tot = sum(len(o.data.vertices) for o in small)
    for o in small:
        _decimate(o, max(60, int(1500 * len(o.data.vertices) / max(1, tot))))
    # Toe direction: the small parts (laces, hooks) sit toward the front.
    bpy.ops.object.select_all(action='DESELECT')
    for o in parts:
        o.select_set(True)
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    def centre(objs):
        ps = [v.co for o in objs for v in o.data.vertices]
        return sum(ps, mathutils.Vector()) / len(ps)
    bc = centre([base])
    fwd = -1.0
    if small:
        fwd = -1.0 if centre(small).y < bc.y else 1.0
    bpy.context.view_layer.objects.active = base
    bpy.ops.object.join()
    boot = base
    boot.name = 'Boot'
    if fwd > 0:  # toe along +Y: turned to face -Y as the figure
        boot.data.transform(mathutils.Matrix.Rotation(3.14159265, 4, 'Z'))
    P = [v.co.copy() for v in boot.data.vertices]
    lo = mathutils.Vector([min(p[i] for p in P) for i in range(3)])
    hi = mathutils.Vector([max(p[i] for p in P) for i in range(3)])
    print('PREP boots: %s, %d vertices after the cut, %.3f x %.3f x %.3f' % (
        path.split('\\')[-1].split('/')[-1], len(P), hi.x - lo.x, hi.y - lo.y, hi.z - lo.z))
    seat = _boot_seat(P, lo, hi)
    print('PREP boots: heel seat %.3f over the ball (the boot as modelled)' % seat)
    # The foot's angle: toe_deg <= 0 (default) = searched so her heel stands over her ball as high as the boot's
    # seat (at the boot's scale for that pose); else that ankle-to-toe angle.
    _clear_pose(arm)
    if toe_deg > 0:
        best = toe_deg
    else:
        best, err = None, None
        for th in range(15, 71, 2):
            _clear_pose(arm)
            flatten_feet(arm, th, bake=False, quiet=True)
            lift, flen = _heel_lift(body, arm)
            if lift is None:
                continue
            want = seat * (flen + 0.025) / (hi.y - lo.y)
            e = abs(lift - want)
            if err is None or e < err:
                best, err = th, e
        print('PREP boots: foot angle %s degrees (heel lift off by %.3f)' % (best, err if err is not None else -1))
        _clear_pose(arm)
    if best:
        flatten_feet(arm, best)

    made = []
    for s in ('l', 'r'):
        fv = _foot_verts(body, arm, s)
        if not fv:
            print('PREP boots: no foot vertices on side %s' % s)
            continue
        import math
        # The foot's own direction on the ground (Daz feet turn out ~24 degrees): ankle to toe joint.
        fb, tb = _bone(arm, FOOT[s]), _bone(arm, TOE[s])
        fa, ta = arm.matrix_world @ fb.head_local, arm.matrix_world @ tb.head_local
        u = mathutils.Vector((ta.x - fa.x, ta.y - fa.y, 0.0)).normalized()  # toe-ward
        w = mathutils.Vector((-u.y, u.x, 0.0))                              # across
        yaw = math.atan2(u.x, -u.y)  # the boot's toe (-Y) turned onto u
        along, across = [p.dot(u) for p in fv], [p.dot(w) for p in fv]
        flo_z = min(p.z for p in fv)
        flen = max(along) - min(along)
        k = (flen + 0.025) / (hi.y - lo.y)
        o = boot.copy()
        o.data = boot.data.copy()
        bpy.context.scene.collection.objects.link(o)
        o.name = 'Boot_%s' % s.upper()
        mirror = -1.0 if s == 'r' else 1.0
        # Across: at least the foot's width plus 1.5 cm (a slim boot left her foot showing at both sides).
        kx = max(k, (max(across) - min(across) + 0.015) / (hi.x - lo.x))
        # The shaft round her leg: in bands up the boot, the leg's width and depth (in the foot's directions)
        # against the boot's, plus 1 cm.
        top = flo_z - 0.018 + (hi.z - lo.z) * k
        leg = [p for p in _leg_verts(body, arm, s) if flo_z + 0.06 < p.z < top - 0.01]
        ky = k
        for z0 in [flo_z + 0.06 + i * 0.04 for i in range(12)]:
            lb = [p for p in leg if z0 <= p.z < z0 + 0.04]
            bz0, bz1 = (z0 - (flo_z - 0.018)) / k + lo.z, (z0 + 0.04 - (flo_z - 0.018)) / k + lo.z
            bb = [p for p in P if bz0 <= p.z < bz1]
            if len(lb) < 4 or len(bb) < 4:
                continue
            lw = [p.dot(w) for p in lb]
            ld = [p.dot(u) for p in lb]
            kx = max(kx, (max(lw) - min(lw) + 0.01) / (max(p.x for p in bb) - min(p.x for p in bb)))
            ky = max(ky, (max(ld) - min(ld) + 0.01) / (max(p.y for p in bb) - min(p.y for p in bb)))
        M = mathutils.Matrix.Rotation(yaw, 4, 'Z') @ mathutils.Matrix.Diagonal((kx * mirror, ky, k, 1.0))
        o.data.transform(M)
        if mirror < 0:
            o.data.flip_normals()
        # Sole 1 cm under the foot's lowest point; across and front-back, the shaft round her ankle and lower
        # shin (the middle of the boot's band against the leg's), then moved along the foot if the toe or heel
        # would come out.
        o.data.transform(mathutils.Matrix.Translation((0.0, 0.0, (flo_z - 0.018) - min(v.co.z for v in o.data.vertices))))
        z0, z1 = flo_z + 0.08, flo_z + 0.18
        bb = [v.co for v in o.data.vertices if z0 <= v.co.z < z1]
        lb = [p for p in leg if z0 <= p.z < z1] or fv
        mid = lambda L: mathutils.Vector(((min(p.x for p in L) + max(p.x for p in L)) / 2,
                                          (min(p.y for p in L) + max(p.y for p in L)) / 2, 0.0))
        off = mid(lb) - mid(bb) if bb else mathutils.Vector((0.0, 0.0, 0.0))
        o.data.transform(mathutils.Matrix.Translation(off))
        # The foot's part of the boot (up to 12 cm over the sole: her raised heel sits up the boot's back).
        def gaps():
            b_al = [v.co.dot(u) for v in o.data.vertices if v.co.z < flo_z + 0.12]
            return max(b_al) - max(along), min(along) - min(b_al), (max(b_al) + min(b_al)) / 2
        toe_gap, heel_gap, centre = gaps()
        if toe_gap + heel_gap < 0.013:
            # Too short to hold toe and heel: stretched along the foot about the boot's middle.
            f = (max(along) - min(along) + 0.013) / (max(along) - min(along) - toe_gap - heel_gap)
            c = u * centre
            S = mathutils.Matrix.Identity(3) + (f - 1.0) * mathutils.Matrix(((u.x * u.x, u.x * u.y, 0.0),
                                                                            (u.y * u.x, u.y * u.y, 0.0),
                                                                            (0.0, 0.0, 0.0)))
            for v in o.data.vertices:
                v.co = c + S @ (v.co - c)
            o.data.update()
            print('PREP boots: %s stretched %.3f along the foot' % (o.name, f))
            toe_gap, heel_gap, centre = gaps()
        shift = 0.0
        if toe_gap < 0.008:
            shift = 0.008 - toe_gap
        elif heel_gap < 0.005:
            shift = -(0.005 - heel_gap)
        if shift:
            o.data.transform(mathutils.Matrix.Translation(u * shift))
        print('PREP boots: %s turned %.0f degrees with the foot; toe room %.3f, heel room %.3f, moved %.3f along it' % (
            o.name, math.degrees(yaw), toe_gap + shift, heel_gap - shift, shift))
        Q = [v.co for v in o.data.vertices]
        blo = mathutils.Vector([min(p[i] for p in Q) for i in range(3)])
        bhi = mathutils.Vector([max(p[i] for p in Q) for i in range(3)])
        o.matrix_world = mathutils.Matrix.Identity(4)
        # Skin from the body.
        for g in body.vertex_groups:
            o.vertex_groups.new(name=g.name)
        dt = o.modifiers.new('weights', 'DATA_TRANSFER')
        dt.object = body
        dt.use_vert_data = True
        dt.data_types_verts = {'VGROUP_WEIGHTS'}
        dt.vert_mapping = 'POLYINTERP_NEAREST'
        dt.layers_vgroup_select_src = 'ALL'
        dt.layers_vgroup_select_dst = 'NAME'
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.modifier_apply(modifier=dt.name)
        for g in list(o.vertex_groups):
            if not any(g.index == x.group and x.weight > 0.0 for v in o.data.vertices for x in v.groups):
                o.vertex_groups.remove(g)
        o.parent = arm
        o.matrix_parent_inverse = arm.matrix_world.inverted()
        m = o.modifiers.new('Armature', 'ARMATURE')
        m.object = arm
        made.append(o.name)
        print('PREP boots: %s on the %s foot, scale %.3f (across %.3f, front-back %.3f), foot %.3f long, sole at %.3f, top at %.3f, groups %s' % (
            o.name, 'left' if s == 'l' else 'right', k, kx, ky, flen, flo_z - 0.018, (flo_z - 0.018) + (bhi.z - blo.z),
            sorted(g.name for g in o.vertex_groups)[:8]))
    bpy.data.objects.remove(boot)
    # The feet themselves (all of each face weighted mostly to a foot, its metatarsals or toes) go: inside the
    # boots they are never seen, and the toes, flat at ground level, came through the boot's thick sole.
    if made:
        names = {g.index: g.name for g in body.vertex_groups}

        def footish(n):
            return n[:1] in ('l', 'r') and any(k in n[1:] for k in ('Foot', 'Metatarsals', 'Toe'))
        foot = [sum(g.weight for g in v.groups if footish(names.get(g.group, ''))) >= 0.5 for v in body.data.vertices]
        bm = bmesh.new()
        bm.from_mesh(body.data)
        bm.verts.ensure_lookup_table()
        gone = [f for f in bm.faces if all(foot[v.index] for v in f.verts)]
        bmesh.ops.delete(bm, geom=gone, context='FACES')
        loose = [v for v in bm.verts if not v.link_faces]
        bmesh.ops.delete(bm, geom=loose, context='VERTS')
        bm.to_mesh(body.data)
        bm.free()
        print('PREP boots: %d faces of her feet removed (inside the boots)' % len(gone))
    if made:
        cut_inside([bpy.data.objects[n] for n in made])
    return made


def cut_inside(boots, top_keep=0.04, reach=0.15):
    """Every other skinned mesh's faces wholly inside a boot go (skin, suit, leg gear under it): a vertex is inside
    when it is under the boot's top (less top_keep, so the leg still fills the opening) and every one of eight
    level rays from it meets the boot within reach (one that leaves through the lace opening keeps it)."""
    import math
    from mathutils.bvhtree import BVHTree
    trees = []
    for b in boots:
        V = [b.matrix_world @ v.co for v in b.data.vertices]
        trees.append((BVHTree.FromPolygons(V, [tuple(p.vertices) for p in b.data.polygons]),
                      min(v.z for v in V), max(v.z for v in V) - top_keep,
                      min(v.x for v in V), max(v.x for v in V), min(v.y for v in V), max(v.y for v in V)))
    dirs = [mathutils.Vector((math.cos(a), math.sin(a), 0.0)) for a in [i * math.pi / 4 for i in range(8)]]

    def hidden(p):
        for tree, z0, z1, x0, x1, y0, y1 in trees:
            if not (z0 <= p.z <= z1 and x0 - 0.02 <= p.x <= x1 + 0.02 and y0 - 0.02 <= p.y <= y1 + 0.02):
                continue
            if all(tree.ray_cast(p, d, reach)[0] is not None for d in dirs):
                return True
        return False
    total = 0
    for o in [o for o in bpy.data.objects if o.type == 'MESH' and o not in boots and
              any(m.type == 'ARMATURE' for m in o.modifiers)]:
        inside = [hidden(o.matrix_world @ v.co) for v in o.data.vertices]
        if not any(inside):
            continue
        bm = bmesh.new()
        bm.from_mesh(o.data)
        bm.verts.ensure_lookup_table()
        gone = [f for f in bm.faces if all(inside[v.index] for v in f.verts)]
        bmesh.ops.delete(bm, geom=gone, context='FACES')
        loose = [v for v in bm.verts if not v.link_faces]
        bmesh.ops.delete(bm, geom=loose, context='VERTS')
        bm.to_mesh(o.data)
        bm.free()
        total += len(gone)
        print('PREP boots: %s: %d faces inside the boots removed' % (o.name, len(gone)))
    print('PREP boots: %d faces inside the boots removed in all' % total)
