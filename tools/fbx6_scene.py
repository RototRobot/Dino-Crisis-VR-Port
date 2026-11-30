"""Blender: builds one character from a binary FBX 6.1 file (Blender's importer needs 7.1 or later).

Used by model_prep.py for files it cannot import:  build(fbx path, model folder, group or None).

A file can hold several characters, each under a group (a Null): its skinned meshes and the
skeleton their clusters use. Meshes are made from Vertices / PolygonVertexIndex, the first UV set and
the first material; vertex groups from the clusters' Indexes / Weights; bones from the bind pose's
matrices: the clusters' TransformLink, else
the node's own local transforms (Grace.fbx's BindPose names are out of step with its matrices). Maya's copies of a rig (names ending _ncl1_1, _ncl2_ ...)
get their plain names back. FBX's Y-up centimetres become Blender's Z-up (x, -z, y); the scale is left
to body_convert's fit. A material gets the texture its FBX links name (not a GLOW map), found by file
name anywhere in the model folder.
"""
import os
import re
import sys

import bpy
import mathutils

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fbx_binary  # noqa: E402

AXES = mathutils.Matrix(((1, 0, 0, 0), (0, 0, -1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))  # Y-up -> Z-up


def plain(name):
    return re.sub(r'(_ncl\d+_\d*)+$', '', name)


def short(full):
    return full.split('\x00')[0]


def arr(node):
    if node is None:
        return []
    return node.props[0] if node.props and isinstance(node.props[0], list) else list(node.props)


def matrix(vals):
    # FBX: 16 values, column by column (translation in 12..14).
    return mathutils.Matrix([[vals[c * 4 + r] for c in range(4)] for r in range(4)])


def find_file(folder, base):
    low = base.lower()
    for dp, dn, fn in os.walk(folder):
        for f in fn:
            if f.lower() == low:
                return os.path.join(dp, f)
    return None


def build(path, folder, group=None):
    ver, root = fbx_binary.load(path)
    objs = root.find('Objects')
    byName = {o.props[0]: o for o in objs.children if o.props and isinstance(o.props[0], str)}
    parents, children = {}, {}
    for c in root.find('Connections').children:
        if c.props[0] != 'OO':
            continue
        parents.setdefault(c.props[1], []).append(c.props[2])
        children.setdefault(c.props[2], []).append(c.props[1])

    def kind(full, typ):
        o = byName.get(full)
        return o is not None and o.name == typ

    def model_type(full):
        o = byName.get(full)
        return o.props[1] if o is not None and o.name == 'Model' and len(o.props) > 1 else None

    def group_of(full):
        seen = full
        while True:
            ps = [p for p in parents.get(seen, []) if kind(p, 'Model')]
            if not ps:
                return None
            if model_type(ps[0]) == 'Null':
                return ps[0]
            seen = ps[0]

    def skin_of(mesh):
        return next((k for k in children.get(mesh, []) if kind(k, 'Deformer') and byName[k].props[1] == 'Skin'), None)

    meshes = [o.props[0] for o in objs.all('Model') if o.props[1] == 'Mesh']
    groups = {}
    for m in meshes:
        if skin_of(m):
            groups.setdefault(group_of(m), []).append(m)
    names = [short(g) for g in groups if g]
    print('PREP FBX %d: characters (groups) %s' % (ver, names))
    if group is None:
        gkey = next(iter(groups))
    else:
        gkey = next((g for g in groups if g and short(g) == group), None)
        if gkey is None:
            raise SystemExit('PREP no group %r in %s' % (group, names))
    use = groups[gkey]
    print('PREP using %s: %s' % (short(gkey) if gkey else '(none)', [short(m) for m in use]))

    # Bind matrices: the clusters' TransformLink; anything else from its local transforms.
    bind = {}
    clusters = {}  # mesh -> [(bone full name, indexes, weights)]
    for m in use:
        for cl in children.get(skin_of(m), []):
            node = byName.get(cl)
            if node is None or node.name != 'Deformer':
                continue
            bone = next((k for k in children.get(cl, []) if model_type(k) == 'LimbNode'), None)
            if bone is None:
                continue
            link = arr(node.find('TransformLink'))
            if len(link) == 16:
                bind.setdefault(bone, matrix(link))
            clusters.setdefault(m, []).append((bone, [int(i) for i in arr(node.find('Indexes'))],
                                               arr(node.find('Weights'))))
    # The skeleton: the clusters' bones, up to their top LimbNode, and everything below it.
    used = {b for cs in clusters.values() for b, ix, w in cs}

    def bone_parent(full):
        ps = [p for p in parents.get(full, []) if model_type(p) == 'LimbNode']
        return ps[0] if ps else None

    tops = set()
    for b in used:
        t = b
        while bone_parent(t):
            t = bone_parent(t)
        tops.add(t)
    skeleton = []

    def walk(b):
        skeleton.append(b)
        for k in children.get(b, []):
            if model_type(k) == 'LimbNode':
                walk(k)

    for t in sorted(tops):
        walk(t)
    def props(full):
        o = byName.get(full)
        out = {}
        if o is not None:
            for pr in o.find('Properties60').children if o.find('Properties60') else []:
                out[pr.props[0]] = pr.props[3:]
        return out

    def euler(v):
        return mathutils.Euler([x * 3.14159265358979 / 180.0 for x in v], 'XYZ').to_matrix().to_4x4()

    def local(full):
        pr = props(full)
        t = pr.get('Lcl Translation', (0, 0, 0))
        r = pr.get('Lcl Rotation', (0, 0, 0))
        sc = pr.get('Lcl Scaling', (1, 1, 1))
        pre = pr.get('PreRotation', (0, 0, 0))
        post = pr.get('PostRotation', (0, 0, 0))
        m = mathutils.Matrix.Translation(t) @ euler(pre) @ euler(r) @ euler(post).inverted()
        return m @ mathutils.Matrix.Diagonal((sc[0], sc[1], sc[2], 1.0))

    gworld = {}

    def global_of(full):
        if full not in gworld:
            ps = [p for p in parents.get(full, []) if kind(p, 'Model')]
            gworld[full] = (global_of(ps[0]) if ps else mathutils.Matrix.Identity(4)) @ local(full)
        return gworld[full]

    err = max(((global_of(b).to_translation() - bind[b].to_translation()).length for b in bind), default=0.0)
    print('PREP local transforms against the clusters: %.3f at most' % err)
    missing = [short(b) for b in skeleton if b not in bind]
    if missing:
        print('PREP bones with no cluster, from their local transforms: %s' % missing)

    def placed(b):
        # No cluster: from a child that has one and its local transform (a moved root keeps its place).
        if b in bind:
            return bind[b]
        for k in skeleton:
            if bone_parent(k) == b and k in bind:
                return bind[k] @ local(k).inverted()
        return global_of(b)

    world = {}
    for b in skeleton:
        world[b] = AXES @ placed(b)

    arm_data = bpy.data.armatures.new('Armature')
    arm = bpy.data.objects.new('Armature', arm_data)
    bpy.context.scene.collection.objects.link(arm)
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='EDIT')
    eb = {}
    for b in skeleton:
        e = arm_data.edit_bones.new(plain(short(b)))
        e.head = world[b].to_translation()
        eb[b] = e
    for b in skeleton:
        e = eb[b]
        kids = [k for k in skeleton if bone_parent(k) == b]
        if kids:
            tail = sum((world[k].to_translation() for k in kids), mathutils.Vector()) / len(kids)
        else:
            p = bone_parent(b)
            d = (e.head - world[p].to_translation()) if p else mathutils.Vector((0, 0, 1))
            tail = e.head + (d.normalized() * max(d.length * 0.5, 2.0) if d.length > 1e-6 else mathutils.Vector((0, 0, 2)))
        if (tail - e.head).length < 0.5:
            tail = e.head + mathutils.Vector((0, 0, 2))
        e.tail = tail
        p = bone_parent(b)
        if p in eb:
            e.parent = eb[p]
    # A limb joint one side lacks (the Dread suit's right wrist: the arm cannon replaces the hand) is
    # added as the other side's mirror, carrying no weight: a pivot for the game's hand bone.
    ebn = arm_data.edit_bones
    for part, up in (('clavic_jnt', None), ('shldr_jnt', 'clavic_jnt'), ('elbow_jnt', 'shldr_jnt'),
                     ('wrist_jnt', 'elbow_jnt'), ('knee', 'hip'), ('ankle', 'knee'), ('ball', 'ankle')):
        for have, lack in (('L_', 'R_'), ('R_', 'L_')):
            src = ebn.get(have + part)
            if src is None or ebn.get(lack + part) is not None or (up and ebn.get(lack + up) is None):
                continue
            e = ebn.new(lack + part)
            e.head = mathutils.Vector((-src.head.x, src.head.y, src.head.z))
            e.tail = mathutils.Vector((-src.tail.x, src.tail.y, src.tail.z))
            if up:
                e.parent = ebn[lack + up]
            print('PREP added %s%s, mirrored from %s%s (no weight)' % (lack, part, have, part))
    bpy.ops.object.mode_set(mode='OBJECT')

    for m in use:
        node = byName[m]
        vs = arr(node.find('Vertices'))
        pvi = [int(i) for i in arr(node.find('PolygonVertexIndex'))]
        mesh_bind = None
        if clusters.get(m):
            # TransformLink * Transform: the mesh at bind time.
            cl = byName[next(k for k in children.get(skin_of(m), []) if kind(k, 'Deformer'))]
            t, l = arr(cl.find('Transform')), arr(cl.find('TransformLink'))
            mesh_bind = matrix(l) @ matrix(t) if len(t) == 16 and len(l) == 16 else mathutils.Matrix.Identity(4)
        mesh_bind = AXES @ (mesh_bind or mathutils.Matrix.Identity(4))
        verts = [mesh_bind @ mathutils.Vector((vs[i], vs[i + 1], vs[i + 2])) for i in range(0, len(vs), 3)]
        faces, cur = [], []
        for i in pvi:
            if i < 0:
                cur.append(~i)
                faces.append(cur)
                cur = []
            else:
                cur.append(i)
        me = bpy.data.meshes.new(plain(short(m)))
        me.from_pydata([tuple(v) for v in verts], [], faces)
        uvl = node.find('LayerElementUV')
        if uvl is not None:
            uv = arr(uvl.find('UV'))
            idx = [int(i) for i in arr(uvl.find('UVIndex'))]
            mapping = uvl.find('MappingInformationType').props[0]
            ref = uvl.find('ReferenceInformationType').props[0]
            layer = me.uv_layers.new(name='UVMap')
            corner = 0
            for f in me.polygons:
                for li in f.loop_indices:
                    if mapping == 'ByPolygonVertex':
                        k = idx[corner] if ref == 'IndexToDirect' else corner
                    else:  # ByVertex / ByControlPoint
                        v = me.loops[li].vertex_index
                        k = idx[v] if ref == 'IndexToDirect' else v
                    if 0 <= k < len(uv) // 2:
                        layer.data[li].uv = (uv[2 * k], uv[2 * k + 1])
                    corner += 1
        me.validate()
        ob = bpy.data.objects.new(plain(short(m)), me)
        bpy.context.scene.collection.objects.link(ob)
        # Material and its texture (not a GLOW map).
        mats = [k for k in children.get(m, []) if kind(k, 'Material')]
        texs = [k for k in children.get(m, []) if kind(k, 'Texture')]
        tex_file = None
        for t in texs:
            for v in children.get(t, []):
                if kind(v, 'Video'):
                    rel = arr(byName[v].find('RelativeFilename')) or arr(byName[v].find('Filename'))
                    base = re.split(r'[\\/]', rel[0])[-1] if rel else ''
                    if base and 'glow' not in base.lower():
                        tex_file = tex_file or base
        mname = short(mats[0]) if mats else plain(short(m)) + '_MAT'
        mat = bpy.data.materials.get(mname) or bpy.data.materials.new(mname)
        mat.use_nodes = True
        if tex_file:
            found = find_file(folder, tex_file)
            if found:
                t = mat.node_tree.nodes.new('ShaderNodeTexImage')
                t.image = bpy.data.images.load(found, check_existing=True)
            else:
                print('PREP %s: texture %s not found in the model folder' % (mname, tex_file))
        me.materials.append(mat)
        # Skin.
        for bone, ix, w in clusters.get(m, []):
            g = ob.vertex_groups.get(plain(short(bone))) or ob.vertex_groups.new(name=plain(short(bone)))
            for i, wt in zip(ix, w):
                if wt > 0:
                    g.add([i], wt, 'ADD')
        mod = ob.modifiers.new('Armature', 'ARMATURE')
        mod.object = arm
        ob.parent = arm
    bpy.context.view_layer.update()
    settle_hair(arm)
    print('PREP built %d meshes, %d bones' % (len(use), len(skeleton)))
    return arm


def settle_hair(arm):
    """Hair bones (hair_*) whose bind places them off their own mesh (Samus's ponytail: modelled
    straight back, joints hanging below it) are moved onto it: each to the near end (toward the
    chain's root) of the vertices it carries, so the mod swings the hair about the right points."""
    hair = [b.name for b in arm.data.bones if b.name.lower().startswith('hair')]
    if not hair:
        return
    pts = {n: [] for n in hair}
    for o in [o for o in bpy.data.objects if o.type == 'MESH']:
        names = {g.index: g.name for g in o.vertex_groups}
        for v in o.data.vertices:
            for e in v.groups:
                n = names.get(e.group)
                if n in pts and e.weight > 0.3:
                    pts[n].append(o.matrix_world @ v.co)
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='EDIT')
    eb = arm.data.edit_bones
    moved = []
    for n in hair:
        e = eb[n]
        top = e.parent
        while top is not None and top.name.lower().startswith('hair'):
            top = top.parent
        if top is None or not pts[n]:
            continue
        root = top.head
        near = sorted(pts[n], key=lambda p: (p - root).length)
        k = max(1, len(near) * 3 // 10)
        head = sum(near[:k], mathutils.Vector()) / k
        if (head - e.head).length > 2.0:
            moved.append('%s %.0f' % (n, (head - e.head).length))
            e.head = head
    for n in hair:
        e = eb[n]
        kids = [c for c in e.children if c.name in hair]
        if kids:
            e.tail = kids[0].head
        if (e.tail - e.head).length < 0.5:
            e.tail = e.head + mathutils.Vector((0, 0, 2))
    bpy.ops.object.mode_set(mode='OBJECT')
    if moved:
        print('PREP hair bones moved onto their mesh (cm): %s' % ', '.join(moved))
