r"""Blender (headless): a rigged character's FBX to a GLB that body_convert.py takes.

    blender -b --factory-startup --python tools/model_prep.py -- <model folder> <out model.glb> [preview.png]
        [--group NAME] [--tex MATERIAL=file.png ...] [--drop MESH ...] [--droop DEGREES] [--autorig]
        [--autorig-tpose] [--maxtex N] [--bake-shade] [--fbx FILE] [--wrist-band F] [--drop-shoulders DEG]
        [--arms-down DEG] [--thin MESH=K[:SEG]] [--budget N] [--drop-material NAME ...]
        [--shell-hair MESH[=VOXEL_CM:VERTS]] [--cull-covered CM] [--tint MATERIAL=R,G,B[:K] ...]

An FBX older than 7.1 (Blender cannot import it) is read by fbx6_scene.py; --group picks the character
when the file holds several (the list is printed), --tex gives a material another texture (a skin).
--drop leaves a mesh out (a gun held in the hand: the game draws its own). --droop turns a hair chain
(bones hair_...) down by that many degrees from the way it was modelled, and makes that its rest.
--autorig rigs a model that has no armature, made of rigid PS1-style pieces (ps1_autorig.py); with
several outfits in the file, --drop the others so one mesh is left. --autorig-tpose rigs one made as one
skinned surface standing in a T-pose (tpose_autorig.py: an Adobe Fuse export), fingers included.
With no FBX under source\, the first OBJ is taken. A texture with an <name>Opacity file beside its
<name>Diffuse one (Fuse) takes that as its alpha. --maxtex raises the 1024 texture cap (the mod takes
4096). --bake-shade bakes soft light from above and its <name>Normal map's detail into each texture
(Cycles): a diffuse-only texture (Fuse) looks flat under the game's single light. --drop-shoulders DEG turns the
clavicle bones (names with 'shoulder') down by DEG and makes that the rest: a T-pose's level shoulder line
slopes like a trapezius, by the rig's own clavicle weights (the game has no clavicle; the chest keeps the
T-pose's square shoulders otherwise). --arms-down DEG turns the upper arms (the clavicles' children) down
by DEG with volume-keeping (dual quaternion) skinning and makes that the rest: the game hangs a T-pose's
arms down at one joint with plain skinning, which pinches the top of the shoulder. --shell-hair MESH[=VOXEL_CM:VERTS] replaces a strand-built hair (thousands of ribbons) with one solid
low-poly mesh: the ribbons melted into a volume (voxel remesh, VOXEL_CM, default 0.8 cm), smoothed and cut to
VERTS (default 5000), unwrapped, the hair's colour baked onto it from the ribbons, their weights copied over.
--add-fit FBX=MESH (2026-11-30) adds a mesh rigged to the same skeleton but exported on another shape (Daz
eyelashes from a default face), moved onto this figure by its shared bones' rest positions (per-axis scale and
offset), then bound like --add-from. --hair-mesh MESH=FILE (2026-11-28) replaces that hair with a ready-made one instead: the first mesh in FILE (.blend
or .fbx), already fitted in place (tools/meshy_hair.py) and UV-mapped (tools/hair_uv.py), kept as it is (never
reduced by --budget), the old hair's weights copied over, material HairShell. Its texture: --hair-tex PNG, or
without it the old hair's colour baked onto its UVs (texels no ray reached take the average). --scalp-tint CM
(tools/scalp_tint.py): the scalp within CM of that hair painted its root colour (gaps show hair, not skin).
--tint MATERIAL=R,G,B[:K] recolours that material's texture: each texel's brightness kept, its colour
moved K (default 1) of the way to R,G,B (0..1) at that brightness (a grey suit to Regina's blue).
--cull-covered CM deletes the body's faces with clothing within CM of every corner, along the normal either
way (skin under a tight suit pokes through once the suit is reduced; it is never seen anyway).
--drop-material NAME deletes the faces of that material (Daz's clear cornea and eye-moisture shells, drawn
opaque by the game over the eyes). --thin MESH=K[:SEG] keeps every K-th loose piece of a strand-built mesh (hair ribbons) and, with SEG,
cuts each kept piece to about SEG segments along its length. --budget N reduces the meshes other than
the body (the one with the most vertex groups) so all of them come to about N vertices, the biggest cut
most (the mod draws at most 65535 vertices after its UV splits). --wrist-band F re-spreads each
wrist's forearm / hand weights evenly over F of her height either side of the joint. --fbx takes the
model from that file instead of source\ (a model rigged on Mixamo: textures still from the folder); a
mesh with no material (Mixamo drops them) gets one named after the mesh, its texture as below.
The FBX is the first one found under source\ (subfolders too). A material with no texture by name keeps
the one its FBX links to, when that file is in the model folder.

The model folder is a download as it comes: source\*.fbx and textures\. Each material gets its base
colour texture: named in TEXTURES below for the models done so far, otherwise the texture in
textures\ whose name holds the material's (BaseColor / Color / diffuse). Textures with real
transparency (hair cards) are cut out (alpha test). Textures are scaled to 1024 at most.

The model is stood the way body_convert expects: facing -Y in Blender (+Z in the GLB), her left on
+X. A model facing +Y (its toes ahead of its ankles on +Y) is turned round. An armature no mesh uses
(a Rigify metarig left in the file) is dropped, and the animation and pose are cleared (the rest pose
is the bind pose). A Rigify rig exports its deforming bones only.
"""
import os
import re
import sys

import bpy
import mathutils

args = sys.argv[sys.argv.index('--') + 1:]
group, overrides, plain_args, drops, droop, autorig, tpose = None, {}, [], [], 0.0, False, False
texture_swap, boots_spec = None, None  # 2026-11-21: --texture-swap DIR, --boots FILE[:TOE_DEG]
blend_seams = []  # 2026-11-21: --blend-seam MAP[:CM] (tools/seam_blend.py)
fix_normals = []  # 2026-11-21: --fix-normals MESH (faces made to point one way, outward)
maxtex, bake_shade, fbx_file, wrist_band, drop_shoulders, arms_down = 1024, False, None, 0.0, 0.0, 0.0
thins, budget, drop_mats, shell_hair, cull_cm, tints = {}, 0, [], {}, 0.0, {}
add_from = []
add_fit = []  # 2026-11-30: --add-fit FBX=MESH (fitted bone to bone onto this figure)
hair_meshes, hair_tex, keep_whole, scalp_tint = {}, None, set(), 0.0  # 2026-11-28: --hair-mesh MESH=FILE, --hair-tex PNG
atlases, atlas_size, atlas_dir, tight_names = [], 1024, None, set()
bake_ao = False
i = 0
while i < len(args):
    if args[i] == '--group':
        group = args[i + 1]
        i += 2
    elif args[i] == '--autorig':
        autorig = True
        i += 1
    elif args[i] == '--atlas':
        k, v = args[i + 1].split('=', 1)
        atlases.append((k, [x.strip() for x in v.split(',') if x.strip()]))
        i += 2
    elif args[i] == '--atlas-tight':
        tight_names.add(args[i + 1])
        i += 2
    elif args[i] == '--atlas-size':
        atlas_size = int(args[i + 1])
        i += 2
    elif args[i] == '--atlas-dir':
        atlas_dir = args[i + 1]
        i += 2
    elif args[i] == '--add-from':
        k, v = args[i + 1].split('=', 1)
        add_from.append((k, v))
        i += 2
    elif args[i] == '--add-fit':
        k, v = args[i + 1].rsplit('=', 1)
        add_fit.append((k, v))
        i += 2
    elif args[i] == '--tint':
        k, v = args[i + 1].split('=', 1)
        tints[k] = v
        i += 2
    elif args[i] == '--cull-covered':
        cull_cm = float(args[i + 1])
        i += 2
    elif args[i] == '--shell-hair':
        k, _, v = args[i + 1].partition('=')
        shell_hair[k] = v
        i += 2
    elif args[i] == '--hair-mesh':
        k, v = args[i + 1].split('=', 1)
        hair_meshes[k] = v
        i += 2
    elif args[i] == '--hair-tex':
        hair_tex = args[i + 1]
        i += 2
    elif args[i] == '--scalp-tint':
        scalp_tint = float(args[i + 1])
        i += 2
    elif args[i] == '--drop-material':
        drop_mats.append(args[i + 1])
        i += 2
    elif args[i] == '--thin':
        k, v = args[i + 1].split('=', 1)
        thins[k] = v
        i += 2
    elif args[i] == '--budget':
        budget = int(args[i + 1])
        i += 2
    elif args[i] == '--arms-down':
        arms_down = float(args[i + 1])
        i += 2
    elif args[i] == '--drop-shoulders':
        drop_shoulders = float(args[i + 1])
        i += 2
    elif args[i] == '--wrist-band':
        wrist_band = float(args[i + 1])
        i += 2
    elif args[i] == '--fbx':
        fbx_file = args[i + 1]
        i += 2
    elif args[i] == '--maxtex':
        maxtex = int(args[i + 1])
        i += 2
    elif args[i] == '--bake-ao':
        bake_shade = bake_ao = True
        i += 1
    elif args[i] == '--bake-shade':
        bake_shade = True
        i += 1
    elif args[i] == '--autorig-tpose':
        autorig = tpose = True
        i += 1
    elif args[i] == '--drop':
        drops.append(args[i + 1])
        i += 2
    elif args[i] == '--droop':
        droop = float(args[i + 1])
        i += 2
    elif args[i] == '--texture-swap':
        texture_swap = args[i + 1]
        i += 2
    elif args[i] == '--boots':
        boots_spec = args[i + 1]
        i += 2
    elif args[i] == '--blend-seam':
        blend_seams.append(args[i + 1])
        i += 2
    elif args[i] == '--fix-normals':
        fix_normals.append(args[i + 1])
        i += 2
    elif args[i] == '--tex':
        k, v = args[i + 1].split('=', 1)
        overrides[k] = v
        i += 2
    else:
        plain_args.append(args[i])
        i += 1
folder, out = plain_args[0], plain_args[1]
preview = plain_args[2] if len(plain_args) > 2 else None
name = os.path.basename(os.path.normpath(folder))
src = os.path.join(folder, 'source')


def first(ext):
    return next((os.path.join(dp, f) for dp, dn, fn in sorted(os.walk(src)) for f in sorted(fn)
                 if f.lower().endswith(ext) and '__MACOSX' not in dp), None)


fbx = fbx_file or first('.fbx')
obj = None if fbx else first('.obj')


def fbx_version(path):
    head = open(path, 'rb').read(27)
    return int.from_bytes(head[23:27], 'little') if head.startswith(b'Kaydara FBX Binary') else 7400
texdir = os.path.join(folder, 'textures')
textures = sorted(os.listdir(texdir)) if os.path.isdir(texdir) else []

# Per model: material -> texture file (when the name does not find it), meshes to drop.
TEXTURES = {
    'low-poly-female-lia': {'Lia-set_1': 'Asian_export_Lia-set_1_BaseColor.png',
                            'Lia-set_2': 'Asian_export_Lia-set_2_BaseColor.png'},
    'cammy-game-ready-character': {'hair': 'Straight_Curve_Data.png', 'set_1': 'RTC5_export_set_1_BaseColor.png',
                                   'set_1 Subsur': 'RTC5_export_set_1_BaseColor.png',
                                   'clothes': 'RTC5_export_clothes_BaseColor.png'},
    'beka-low-poly-character': {'Beka_Main': 'Beka_1_Beka_Main_BaseColor.png'},
    'base-female-game-ready-rigged-low-poly': {m: m + '_diffuse.png' for m in
                                               ('m_body', 'm_clothes', 'm_eyes', 'm_hair', 'm_hair_extra', 'm_mouth')},
    'psx-alt-girl': {'Stark Alt Girl Body': 'PSX_Body_Color.png', 'Stark Alt Girl Head': 'Skin.001 Color.png'},
    # Rigged on Mixamo (--fbx): its meshes come with no materials; the eyes ('default') and lashes are
    # on the body texture.
    'sci-fi-female-warrior': {'Body': 'Sci-Fi_FW_Body_Diffuse.png', 'default': 'Sci-Fi_FW_Body_Diffuse.png',
                              'Eyelashes': 'Sci-Fi_FW_Body_Diffuse.png', 'Bottoms': 'Sci-Fi_FW_Bottom_Diffuse.png',
                              'Gloves': 'Sci-Fi_FW_Glove_Diffuse.png', 'Hair': 'Sci-Fi_FW_Hair_Diffuse.png',
                              'Hats': 'Sci-Fi_FW_Hat_Diffuse.png', 'Masks': 'Sci-Fi_FW_Mask_Diffuse.png',
                              'Shoes': 'Sci-Fi_FW_Shoes_Diffuse.png', 'Tops': 'Sci-Fi_FW_Top_Diffuse.png'},
}
MAX_TEX = maxtex


def texture_for(material):
    want = overrides.get(material) or TEXTURES.get(name, {}).get(material)
    if want:
        return want
    key = material.lower().replace(' ', '').replace('_', '').replace('-', '')
    for f in textures:
        low = f.lower()
        flat = low.replace(' ', '').replace('_', '').replace('-', '')
        if key in flat and any(k in low for k in ('basecolor', 'base_color', 'color', 'diffuse', 'albedo')):
            return f
    return None


bpy.ops.wm.read_factory_settings(use_empty=True)
if obj:
    bpy.ops.wm.obj_import(filepath=obj)
elif fbx_version(fbx) < 7100:
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import fbx6_scene
    fbx6_scene.build(fbx, folder, group)
else:
    bpy.ops.import_scene.fbx(filepath=fbx, ignore_leaf_bones=False)
# --add-from FBX=MESH: a mesh taken from another export of the same figure (same bone names), bound to this
# file's armature (a re-export that left the hair out).
for extra, want in add_from:
    main_arm = next((o for o in bpy.data.objects if o.type == 'ARMATURE'), None)
    before = set(bpy.data.objects)
    bpy.ops.import_scene.fbx(filepath=extra, ignore_leaf_bones=False)
    for o in [o for o in bpy.data.objects if o not in before]:
        if o.type == 'MESH' and o.name == want:
            mw = o.matrix_world.copy()
            o.parent = main_arm
            o.matrix_world = mw
            for m in o.modifiers:
                if m.type == 'ARMATURE':
                    m.object = main_arm
            print('PREP added mesh %s from %s' % (want, os.path.basename(extra)))
    for o in [o for o in bpy.data.objects if o not in before and not (o.type == 'MESH' and o.name == want)]:
        bpy.data.objects.remove(o)
    bpy.data.orphans_purge(do_recursive=True)
# --add-fit FBX=MESH (2026-11-30): a mesh rigged to the same skeleton but exported on another shape of the figure
# (Daz eyelashes saved from a default face): every bone the two armatures share pairs its rest head in that file
# with this one's; per axis, a scale and an offset fitted to those pairs (least squares) move the mesh onto this
# figure; then it is bound to this armature like --add-from. UVs outside 0..1 (Daz lash tiles) are brought back
# face by face (whole tiles).
for extra, want in add_fit:
    import numpy as np
    main_arm = next((o for o in bpy.data.objects if o.type == 'ARMATURE'), None)
    before = set(bpy.data.objects)
    bpy.ops.import_scene.fbx(filepath=extra, ignore_leaf_bones=False)
    new_ = [o for o in bpy.data.objects if o not in before]
    o = next((o for o in new_ if o.type == 'MESH' and o.name == want), None)
    src_arm = next((m.object for m in (o.modifiers if o else []) if m.type == 'ARMATURE' and m.object), None) or         next((x for x in new_ if x.type == 'ARMATURE'), None)
    if o is None or src_arm is None or main_arm is None:
        print('PREP --add-fit: no mesh %s (or no armature) in %s' % (want, os.path.basename(extra)))
    else:
        names = [b.name for b in src_arm.data.bones if b.name in main_arm.data.bones and
                 any(g.name == b.name for g in o.vertex_groups)]
        A = np.array([tuple(src_arm.matrix_world @ src_arm.data.bones[n].head_local) for n in names])
        Bm = np.array([tuple(main_arm.matrix_world @ main_arm.data.bones[n].head_local) for n in names])
        sc_, of_ = np.ones(3), np.zeros(3)
        for ax in range(3):
            if np.ptp(A[:, ax]) > 1e-6:
                sc_[ax], of_[ax] = np.polyfit(A[:, ax], Bm[:, ax], 1)
            else:
                of_[ax] = (Bm[:, ax] - A[:, ax]).mean()
        res = np.abs(A * sc_ + of_ - Bm).max()
        me_ = o.data
        co_ = np.array([tuple(o.matrix_world @ v.co) for v in me_.vertices]) * sc_ + of_
        me_.vertices.foreach_set('co', co_.ravel())
        o.parent = None
        o.matrix_world = mathutils.Matrix.Identity(4)
        mw = main_arm.matrix_world.copy()
        o.parent = main_arm
        o.matrix_parent_inverse = mw.inverted()
        for m in o.modifiers:
            if m.type == 'ARMATURE':
                m.object = main_arm
        wrapped = 0
        for uvl_ in me_.uv_layers:
            for p_ in me_.polygons:
                us_ = [uvl_.data[li].uv[0] for li in p_.loop_indices]
                vs_ = [uvl_.data[li].uv[1] for li in p_.loop_indices]
                du, dv = np.floor(min(us_)), np.floor(min(vs_))
                if du or dv:
                    wrapped += 1
                    for li in p_.loop_indices:
                        uvl_.data[li].uv = (uvl_.data[li].uv[0] - du, uvl_.data[li].uv[1] - dv)
        print('PREP added mesh %s from %s, fitted on %d shared bones: scale %s, offset %s m, worst bone %.1f mm; '
              '%d faces UV-wrapped' % (want, os.path.basename(extra), len(names), np.round(sc_, 4), np.round(of_, 4),
                                       res * 1000, wrapped))
    for x in [x for x in new_ if x is not o]:
        bpy.data.objects.remove(x)
    bpy.data.orphans_purge(do_recursive=True)
meshes = [o for o in bpy.data.objects if o.type == 'MESH']
used = set()
for o in meshes:
    for m in o.modifiers:
        if m.type == 'ARMATURE' and m.object:
            used.add(m.object.name)
    if o.parent and o.parent.type == 'ARMATURE':
        used.add(o.parent.name)
for o in [o for o in bpy.data.objects if o.type == 'ARMATURE' and o.name not in used]:
    print('PREP dropped armature %s (no mesh uses it)' % o.name)
    bpy.data.objects.remove(o)
for o in [o for o in meshes if len(o.data.vertices) == 0 or o.name in drops]:
    if o.name in drops:
        print('PREP dropped mesh %s' % o.name)
    bpy.data.objects.remove(o)
# --texture-swap DIR (2026-11-21): every image the file links whose name (without extension) matches a file
# anywhere under DIR is loaded from that file instead (repainted textures in the originals' layouts); the hair
# shell's bake and the texture lookup below both read the swapped image.
if texture_swap:
    swap = {}
    for dp, dn, fn in os.walk(texture_swap):
        for f in fn:
            if f.lower().endswith(('.png', '.jpg', '.jpeg', '.tga', '.tif', '.tiff')):
                swap.setdefault(os.path.splitext(f)[0].lower(), os.path.join(dp, f))
    hits = []
    for img in bpy.data.images:
        stem = os.path.splitext(os.path.basename(bpy.path.abspath(img.filepath) or img.name))[0].lower()
        new_ = swap.get(stem)
        if not new_ and not os.path.exists(bpy.path.abspath(img.filepath)):
            # (2026-11-29) A Daz layered texture (makeup over a base) exports as a temp file named
            # "d7_<layers> <n>_<base name>" that is not there afterwards: the base name at its end is swapped in.
            new_ = next((p for k, p in sorted(swap.items(), key=lambda kv: -len(kv[0]))
                         if stem.endswith('_' + k) or stem.endswith(' ' + k)), None)
        if new_:
            if img.packed_file:  # an FBX's embedded copy would win over the new path
                img.unpack(method='REMOVE')
            img.filepath = new_
            img.reload()
            hits.append(os.path.basename(new_))
    print('PREP texture swap: %d images from %s: %s' % (len(hits), texture_swap, sorted(set(hits))))
# --fix-normals MESH (2026-11-21): a mesh whose faces point either way (Regina Reimagined's bodysuit A: much of its
# collar faced into the neck, so the crease bake saw the neck from them: black specks) made to point outward, face by
# face: outward when a ray along its normal leaves the character (nothing within 0.5 m) and one against it meets
# something; inward the other way round (turned); a face where both or neither escape follows the faces round it.
# Its stored normals are cleared to match. (Blender's recalculate guessed this open suit's outside wrongly.)
for fname in fix_normals:
    o = bpy.data.objects.get(fname)
    if o is None or o.type != 'MESH':
        print('PREP --fix-normals: no mesh %s' % fname)
        continue
    import bmesh as _bm
    from mathutils.bvhtree import BVHTree as _BVH
    _trees = []
    for m_ in [m_ for m_ in bpy.data.objects if m_.type == 'MESH']:
        dg_ = bpy.context.evaluated_depsgraph_get()
        me_ = m_.evaluated_get(dg_).to_mesh()
        _trees.append(_BVH.FromPolygons([m_.matrix_world @ v.co for v in me_.vertices], [tuple(p.vertices) for p in me_.polygons]))
        m_.evaluated_get(dg_).to_mesh_clear()

    def _hits(c, d):
        return any(t.ray_cast(c, d, 0.5)[0] is not None for t in _trees)
    b_ = _bm.new()
    b_.from_mesh(o.data)
    b_.faces.ensure_lookup_table()
    M_, M3_ = o.matrix_world, o.matrix_world.to_3x3()
    vote = []
    for f in b_.faces:
        c = M_ @ f.calc_center_median()
        n = (M3_ @ f.normal).normalized()
        fwd, back = _hits(c + n * 2e-4, n), _hits(c - n * 2e-4, -n)
        vote.append(1 if (not fwd and back) else (-1 if (fwd and not back) else 0))
    # Undecided faces take their neighbours' (by shared edges, a few rounds; a neighbour's vote counts in its own
    # orientation, so its normal is compared).
    for _ in range(6):
        changed = False
        for f in b_.faces:
            if vote[f.index]:
                continue
            tot = 0.0
            for e in f.edges:
                for g in e.link_faces:
                    if g is not f and vote[g.index]:
                        tot += vote[g.index] * (1.0 if g.normal.dot(f.normal) > 0 else -1.0)
            if tot:
                vote[f.index] = 1 if tot > 0 else -1
                changed = True
        if not changed:
            break
    flip = [f for f in b_.faces if vote[f.index] < 0]
    _bm.ops.reverse_faces(b_, faces=flip)
    b_.to_mesh(o.data)
    b_.free()
    if o.data.has_custom_normals:
        bpy.context.view_layer.objects.active = o
        bpy.ops.mesh.customdata_custom_splitnormals_clear()
    o.data.update()
    print('PREP --fix-normals %s: %d of %d faces turned round (%d undecided, left)' % (
        fname, len(flip), len(vote), sum(1 for v in vote if v == 0)))
# --boots FILE[:TOE_DEG] (2026-11-21, tools/boots_fit.py): feet flattened, a separate boot model fitted and skinned.
if boots_spec:
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import boots_fit
    bpath, _, bdeg = boots_spec.rpartition(':') if boots_spec.count(':') > 1 else (boots_spec, '', '')
    boots_fit.add_boots(bpath or boots_spec, float(bdeg) if bdeg else 0.0)


def thin_pieces(o, keep_every, segs):
    """Every keep_every-th loose piece kept (a hair ribbon each), the rest deleted; with segs, each kept
    piece decimated toward segs quads along its length (a ribbon two vertices across)."""
    import bmesh
    bm = bmesh.new()
    bm.from_mesh(o.data)
    bm.verts.ensure_lookup_table()
    seen, kill, piece = set(), [], 0
    for v in bm.verts:
        if v.index in seen:
            continue
        comp, st = [], [v]
        seen.add(v.index)
        while st:
            x = st.pop()
            comp.append(x)
            for e in x.link_edges:
                y = e.other_vert(x)
                if y.index not in seen:
                    seen.add(y.index)
                    st.append(y)
        # A solid piece (the hair cap: far more vertices than a ribbon) always stays.
        if piece % keep_every and len(comp) < 400:
            kill.extend(comp)
        piece += 1
    bmesh.ops.delete(bm, geom=kill, context='VERTS')
    bm.to_mesh(o.data)
    bm.free()
    n0 = len(o.data.vertices)
    if segs:
        avg = n0 / max(1, piece // keep_every)
        ratio = min(1.0, (2 * (segs + 1)) / max(1.0, avg))
        m = o.modifiers.new('thin', 'DECIMATE')
        m.ratio = ratio
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.modifier_move_to_index(modifier=m.name, index=0)
        bpy.ops.object.modifier_apply(modifier=m.name)
    print('PREP thinned %s: every %d-th of %d pieces kept, %d -> %d vertices' % (
        o.name, keep_every, piece, n0, len(o.data.vertices)))


if drop_mats:
    import bmesh
    for o in [o for o in bpy.data.objects if o.type == 'MESH']:
        idx = {i_ for i_, m in enumerate(o.data.materials) if m and re.sub(r'\.\d{3}$', '', m.name) in drop_mats}  # and its .001 copies (2026-11-30)
        if not idx:
            continue
        bm = bmesh.new()
        bm.from_mesh(o.data)
        faces = [f_ for f_ in bm.faces if f_.material_index in idx]
        bmesh.ops.delete(bm, geom=faces, context='FACES')
        bm.to_mesh(o.data)
        bm.free()
        print('PREP %s: %d faces of %s dropped' % (o.name, len(faces), sorted(o.data.materials[i_].name for i_ in idx)))


def make_shell_hair(src, voxel_cm, verts):
    """One solid low-poly hair in place of a strand-built one (see --shell-hair)."""
    sc = bpy.context.scene
    scale = src.matrix_world.to_scale()[0]
    # The volume: a copy of the ribbons, its own modifiers dropped, melted into voxels.
    sh = src.copy()
    sh.data = src.data.copy()
    sh.name = src.name + ' shell'
    sc.collection.objects.link(sh)
    for m in list(sh.modifiers):
        sh.modifiers.remove(m)
    sh.vertex_groups.clear()
    sh.data.materials.clear()
    bpy.ops.object.select_all(action='DESELECT')
    sh.select_set(True)
    bpy.context.view_layer.objects.active = sh
    m = sh.modifiers.new('melt', 'REMESH')
    m.mode = 'VOXEL'
    m.voxel_size = voxel_cm / 100.0 / scale
    bpy.ops.object.modifier_apply(modifier=m.name)
    m = sh.modifiers.new('smooth', 'SMOOTH')
    m.iterations = 6
    m.factor = 0.6
    bpy.ops.object.modifier_apply(modifier=m.name)
    if len(sh.data.vertices) > verts:
        m = sh.modifiers.new('cut', 'DECIMATE')
        m.ratio = verts / len(sh.data.vertices)
        bpy.ops.object.modifier_apply(modifier=m.name)
    for p_ in sh.data.polygons:
        p_.use_smooth = True
    # Unwrapped, a material with an image to bake the ribbons' colour into.
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.uv.smart_project(angle_limit=1.15, island_margin=0.01)
    bpy.ops.object.mode_set(mode='OBJECT')
    img = bpy.data.images.new(sh.name + ' colour', 1024, 1024)
    mat = bpy.data.materials.new('HairShell')
    mat.use_nodes = True
    tn = mat.node_tree.nodes.new('ShaderNodeTexImage')
    tn.image = img
    mat.node_tree.nodes.active = tn
    sh.data.materials.append(mat)
    # The source's colour only (its alpha left out: every ribbon is hair).
    for sm in src.data.materials:
        if sm and sm.node_tree:
            b_ = next((n for n in sm.node_tree.nodes if n.type == 'BSDF_PRINCIPLED'), None)
            if b_:
                for l in list(b_.inputs['Alpha'].links):
                    sm.node_tree.links.remove(l)
                b_.inputs['Alpha'].default_value = 1.0
                for k_, v_ in (('Metallic', 0.0), ('Subsurface Weight', 0.0), ('Transmission Weight', 0.0)):
                    if k_ in b_.inputs and not b_.inputs[k_].links:
                        b_.inputs[k_].default_value = v_
    old_engine = sc.render.engine
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 4
    bpy.ops.object.select_all(action='DESELECT')
    src.select_set(True)
    sh.select_set(True)
    bpy.context.view_layer.objects.active = sh
    reach = 3.0 * voxel_cm / 100.0
    bpy.ops.object.bake(type='DIFFUSE', pass_filter={'COLOR'}, use_selected_to_active=True,
                        cage_extrusion=reach, max_ray_distance=2 * reach, margin=8, use_clear=True)
    sc.render.engine = old_engine
    path = os.path.join(os.path.dirname(os.path.abspath(out)), bpy.path.clean_name(sh.name) + '.png')
    img.filepath_raw = path
    img.file_format = 'PNG'
    img.save()
    tn.image = bpy.data.images.load(path)
    # The ribbons' weights onto the shell, then the shell in the ribbons' place.
    for g in src.vertex_groups:
        sh.vertex_groups.new(name=g.name)
    dt = sh.modifiers.new('weights', 'DATA_TRANSFER')
    dt.object = src
    dt.use_vert_data = True
    dt.data_types_verts = {'VGROUP_WEIGHTS'}
    dt.vert_mapping = 'POLYINTERP_NEAREST'
    dt.layers_vgroup_select_src = 'ALL'
    dt.layers_vgroup_select_dst = 'NAME'
    bpy.context.view_layer.objects.active = sh
    bpy.ops.object.modifier_apply(modifier=dt.name)
    for m in src.modifiers:
        if m.type == 'ARMATURE':
            a_ = sh.modifiers.new('Armature', 'ARMATURE')
            a_.object = m.object
    n_src = len(src.data.vertices)
    bpy.data.objects.remove(src)
    print('PREP hair shell: %s %d -> %d vertices (voxel %.2f cm), colour baked to %s' % (
        sh.name, n_src, len(sh.data.vertices), voxel_cm, os.path.basename(path)))


def swap_hair_mesh(src, path):
    """A ready-made hair (fitted, UV-mapped) in place of src (see --hair-mesh)."""
    import numpy as np
    sc = bpy.context.scene
    before = set(bpy.data.objects)
    if path.lower().endswith('.blend'):
        with bpy.data.libraries.load(path) as (src_, dst_):
            dst_.objects = [n for n in src_.objects]
        for o in dst_.objects:
            if o is not None and o.type == 'MESH':
                sc.collection.objects.link(o)
    else:
        bpy.ops.import_scene.fbx(filepath=path)
    new = [o for o in bpy.data.objects if o not in before]
    hm = next(o for o in new if o.type == 'MESH')
    for o in new:
        if o is not hm:
            bpy.data.objects.remove(o)
    hm.data = hm.data.copy()
    hm.data.transform(hm.matrix_world)  # world space, as fitted
    hm.matrix_world = mathutils.Matrix.Identity(4)
    hm.name = src.name + ' mesh'
    hm.data.materials.clear()
    hm.vertex_groups.clear()
    for p_ in hm.data.polygons:
        p_.use_smooth = True
    mat = bpy.data.materials.new('HairShell')
    mat.use_nodes = True
    tn = mat.node_tree.nodes.new('ShaderNodeTexImage')
    mat.node_tree.links.new(tn.outputs['Color'], mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'])
    hm.data.materials.append(mat)
    if hair_tex:
        tn.image = bpy.data.images.load(hair_tex)
        how = 'texture ' + os.path.basename(hair_tex)
    else:
        # The old hair's colour baked onto the new UVs; texels no ray reached (the new hair is another shape)
        # take the average of those that were.
        W, H = 1024, 512
        img = bpy.data.images.new(hm.name + ' colour', W, H, alpha=True)
        img.pixels[:] = [0.0] * (W * H * 4)
        tn.image = img
        mat.node_tree.nodes.active = tn
        # Only the strands give colour: a scalp cap (a material named Cap, dark) left out of the bake.
        caps = [k_ for k_, sm in enumerate(src.data.materials) if sm and 'cap' in sm.name.lower()]
        if caps:
            import bmesh
            cb = bmesh.new()
            cb.from_mesh(src.data)
            bmesh.ops.delete(cb, geom=[f for f in cb.faces if f.material_index in caps], context='FACES')
            cb.to_mesh(src.data)
            cb.free()
        for sm in src.data.materials:
            if sm and sm.node_tree:
                b_ = next((n for n in sm.node_tree.nodes if n.type == 'BSDF_PRINCIPLED'), None)
                if b_:
                    for l in list(b_.inputs['Alpha'].links):
                        sm.node_tree.links.remove(l)
                    b_.inputs['Alpha'].default_value = 1.0
                    for k_, v_ in (('Metallic', 0.0), ('Subsurface Weight', 0.0), ('Transmission Weight', 0.0)):
                        if k_ in b_.inputs and not b_.inputs[k_].links:
                            b_.inputs[k_].default_value = v_
        old_engine = sc.render.engine
        sc.render.engine = 'CYCLES'
        sc.cycles.device = 'CPU'
        sc.cycles.samples = 4
        bpy.ops.object.select_all(action='DESELECT')
        src.select_set(True)
        hm.select_set(True)
        bpy.context.view_layer.objects.active = hm
        bpy.ops.object.bake(type='DIFFUSE', pass_filter={'COLOR'}, use_selected_to_active=True,
                            cage_extrusion=0.03, max_ray_distance=0.06, margin=0, use_clear=False)
        sc.render.engine = old_engine
        px = np.array(img.pixels[:], np.float32).reshape(-1, 4)
        hit = px[:, 3] > 0.5
        mean = px[hit, :3].mean(axis=0) if hit.any() else np.array([0.3, 0.08, 0.04])
        px[~hit, :3] = mean
        px[:, 3] = 1.0
        img.pixels[:] = px.ravel()
        path_ = os.path.join(os.path.dirname(os.path.abspath(out)), bpy.path.clean_name(hm.name) + '.png')
        img.filepath_raw = path_
        img.file_format = 'PNG'
        img.save()
        tn.image = bpy.data.images.load(path_)
        how = 'old colour baked (%d%% of texels reached)' % round(100 * hit.mean())
    # The old hair's weights, then its place in the rig.
    for g in src.vertex_groups:
        hm.vertex_groups.new(name=g.name)
    dt = hm.modifiers.new('weights', 'DATA_TRANSFER')
    dt.object = src
    dt.use_vert_data = True
    dt.data_types_verts = {'VGROUP_WEIGHTS'}
    dt.vert_mapping = 'POLYINTERP_NEAREST'
    dt.layers_vgroup_select_src = 'ALL'
    dt.layers_vgroup_select_dst = 'NAME'
    bpy.context.view_layer.objects.active = hm
    bpy.ops.object.modifier_apply(modifier=dt.name)
    arm_ = next((m.object for m in src.modifiers if m.type == 'ARMATURE'), None)
    if arm_:
        hm.parent = arm_
        hm.matrix_parent_inverse = arm_.matrix_world.inverted()
        hm.modifiers.new('Armature', 'ARMATURE').object = arm_
    keep_whole.add(hm.name)
    bpy.data.objects.remove(src)
    print('PREP hair mesh: %s -> %s from %s, %d vertices, %d faces, %s' % (
        hm.name.replace(' mesh', ''), hm.name, os.path.basename(path), len(hm.data.vertices),
        len(hm.data.polygons), how))


for hname, path in hair_meshes.items():
    o = bpy.data.objects.get(hname)
    if o is None:
        print('PREP --hair-mesh: no mesh %s' % hname)
        continue
    swap_hair_mesh(o, path)
for hname, spec in shell_hair.items():
    o = bpy.data.objects.get(hname)
    if o is None:
        print('PREP --shell-hair: no mesh %s' % hname)
        continue
    vc, _, vv = spec.partition(':')
    make_shell_hair(o, float(vc) if vc else 0.8, int(vv) if vv else 5000)
for tname, spec in thins.items():
    o = bpy.data.objects.get(tname)
    if o is None:
        print("PREP --thin: no mesh %s" % tname)
        continue
    k, _, sg = spec.partition(':')
    thin_pieces(o, int(k), int(sg) if sg else 0)
if budget:
    # Water-filling: one cap c so that the body plus min(each other mesh, c) comes to the budget; every
    # mesh over c is decimated (collapse, weights kept) down to it.
    ms = [o for o in bpy.data.objects if o.type == 'MESH']
    body_o = max(ms, key=lambda o: len(o.vertex_groups))
    rest = [o for o in ms if o is not body_o and o.name not in keep_whole]
    room = budget - len(body_o.data.vertices) - sum(len(o.data.vertices) for o in ms if o.name in keep_whole)
    sizes = sorted(len(o.data.vertices) for o in rest)
    cap, left = 0, room
    for i_, n_ in enumerate(sizes):
        share = left / (len(sizes) - i_)
        if n_ <= share:
            left -= n_
            continue
        cap = share
        break
    else:
        cap = None
    for o in rest:
        n0 = len(o.data.vertices)
        if cap is None or n0 <= cap:
            continue
        m = o.modifiers.new('budget', 'DECIMATE')
        m.ratio = cap / n0
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.modifier_move_to_index(modifier=m.name, index=0)
        bpy.ops.object.modifier_apply(modifier=m.name)
        print('PREP budget: %s %d -> %d vertices' % (o.name, n0, len(o.data.vertices)))
    print('PREP budget: %d vertices in all (body %s %d kept whole)' % (
        sum(len(o.data.vertices) for o in bpy.data.objects if o.type == 'MESH'), body_o.name, len(body_o.data.vertices)))
if cull_cm:
    import bmesh
    from mathutils.bvhtree import BVHTree
    ms = [o for o in bpy.data.objects if o.type == 'MESH']
    body_o = max(ms, key=lambda o: len(o.vertex_groups))
    dg_ = bpy.context.evaluated_depsgraph_get()
    cloth = []
    for o in ms:
        if o is body_o or 'hair' in o.name.lower() or 'lash' in o.name.lower():
            continue
        bm_ = bmesh.new()
        bm_.from_mesh(o.data)
        bm_.transform(o.matrix_world)
        cloth.append(BVHTree.FromBMesh(bm_))
        bm_.free()
    reach = cull_cm / 100.0
    mw = body_o.matrix_world
    n3 = mw.to_3x3().inverted().transposed()
    covered = []
    for v in body_o.data.vertices:
        p_ = mw @ v.co
        nrm = (n3 @ v.normal).normalized()
        hit = False
        for t in cloth:
            for d in (nrm, -nrm):
                r = t.ray_cast(p_, d, reach)
                if r[0] is not None:
                    hit = True
                    break
            if hit:
                break
        covered.append(hit)
    bm_ = bmesh.new()
    bm_.from_mesh(body_o.data)
    gone = [f_ for f_ in bm_.faces if all(covered[v.index] for v in f_.verts)]
    bmesh.ops.delete(bm_, geom=gone, context='FACES')
    loose = [v for v in bm_.verts if not v.link_faces]
    bmesh.ops.delete(bm_, geom=loose, context='VERTS')
    bm_.to_mesh(body_o.data)
    bm_.free()
    print('PREP cull: %d body faces under clothing deleted, body now %d vertices' % (len(gone), len(body_o.data.vertices)))
if autorig and not any(o.type == 'ARMATURE' for o in bpy.data.objects):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    left = [o for o in bpy.data.objects if o.type == 'MESH']
    if len(left) != 1:
        raise SystemExit('PREP --autorig needs one mesh left (use --drop): %s' % [o.name for o in left])
    if tpose:
        import tpose_autorig
        tpose_autorig.build(left[0])
    else:
        import ps1_autorig
        ps1_autorig.build(left[0])
arm = next(o for o in bpy.data.objects if o.type == 'ARMATURE')
arm.animation_data_clear()
for a in list(bpy.data.actions):
    bpy.data.actions.remove(a)
for pb in arm.pose.bones:
    pb.location, pb.rotation_quaternion, pb.rotation_euler, pb.scale = (0, 0, 0), (1, 0, 0, 0), (0, 0, 0), (1, 1, 1)
    pb.custom_shape = None  # a bone's display shape would be exported as a mesh
bpy.context.view_layer.update()
if droop:
    # The hair chain's first bone turned down about her left-right axis, baked into the mesh and the rest.
    first = next((b for b in arm.data.bones if b.name.lower().startswith('hair') and
                  not (b.parent and b.parent.name.lower().startswith('hair'))), None)
    if first is None:
        print('PREP --droop: no hair_ bones')
    else:
        first_name = first.name
        last = first
        while [c for c in last.children if c.name.lower().startswith('hair')]:
            last = [c for c in last.children if c.name.lower().startswith('hair')][0]
        d = (last.tail_local - first.head_local).normalized()
        down = mathutils.Vector((0, 0, -1))
        axis = d.cross(down)
        if axis.length > 1e-4:
            q = mathutils.Quaternion(axis.normalized(), droop * 3.14159265 / 180.0)
            pb = arm.pose.bones[first.name]
            pb.rotation_mode = 'QUATERNION'
            # A rotation in armature space, into the bone's own.
            rest = first.matrix_local.to_quaternion()
            pb.rotation_quaternion = rest.inverted() @ q @ rest
            bpy.context.view_layer.update()
            for o in [o for o in bpy.data.objects if o.type == 'MESH']:
                mod = next((m for m in o.modifiers if m.type == 'ARMATURE'), None)
                if mod:
                    bpy.context.view_layer.objects.active = o
                    name_ = mod.name
                    bpy.ops.object.modifier_apply(modifier=name_)
                    m2 = o.modifiers.new('Armature', 'ARMATURE')
                    m2.object = arm
            bpy.context.view_layer.objects.active = arm
            bpy.ops.object.mode_set(mode='POSE')
            bpy.ops.pose.armature_apply()
            bpy.ops.object.mode_set(mode='OBJECT')
            print('PREP hair chain from %s turned down %.0f degrees' % (first_name, droop))
if drop_shoulders:
    # Each clavicle turned down about its own front-back axis (its tip toward the floor), baked as above.
    down = mathutils.Vector((0, 0, -1))
    turned = []
    # The arm joints go back where they were after: body_convert fits the torso by its shoulder joints'
    # height, so lowered joints only made the torso grow 12% to lift them back (and her taller). The mesh
    # keeps the drop: shoulder tops and arm roots sit lower under unchanged joints.
    keep = {c.name: c.head_local.copy() for b in arm.data.bones if 'shoulder' in b.name.lower() for c in b.children}
    for b in arm.data.bones:
        if 'shoulder' in b.name.lower() and b.parent and 'shoulder' not in b.parent.name.lower():
            # In world space (an FBX armature is often stood up by its object's turn), then into the
            # armature's own.
            R3 = arm.matrix_world.to_3x3().normalized()
            d = (R3 @ (b.tail_local - b.head_local)).normalized()
            axis = d.cross(down)
            if axis.length < 1e-4:
                continue
            axis = (R3.inverted() @ axis).normalized()
            q = mathutils.Quaternion(axis, drop_shoulders * 3.14159265 / 180.0)
            pb = arm.pose.bones[b.name]
            pb.rotation_mode = 'QUATERNION'
            rest_q = b.matrix_local.to_quaternion()
            pb.rotation_quaternion = rest_q.inverted() @ q @ rest_q
            turned.append(b.name)
    bpy.context.view_layer.update()
    for o in [o for o in bpy.data.objects if o.type == 'MESH']:
        mod = next((m for m in o.modifiers if m.type == 'ARMATURE'), None)
        if mod:
            bpy.context.view_layer.objects.active = o
            bpy.ops.object.modifier_apply(modifier=mod.name)
            m2 = o.modifiers.new('Armature', 'ARMATURE')
            m2.object = arm
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='POSE')
    bpy.ops.pose.armature_apply()
    bpy.ops.object.mode_set(mode='EDIT')
    for n, h in keep.items():
        e = arm.data.edit_bones[n]
        tail = e.tail.copy()
        e.use_connect = False
        e.head = h
        e.tail = tail
    bpy.ops.object.mode_set(mode='OBJECT')
    print('PREP shoulders %s turned down %.0f degrees (arm joints kept)' % (turned, drop_shoulders))
if arms_down:
    # The upper arms turned down about their own front-back axes, baked with volume kept; the game then turns
    # them the rest of the way (the sci-fi warrior's shoulders pinched hanging from her T-pose, capture 3969).
    down = mathutils.Vector((0, 0, -1))
    R3 = arm.matrix_world.to_3x3().normalized()
    turned = []
    for b in arm.data.bones:
        if b.parent and 'shoulder' in b.parent.name.lower() and 'shoulder' not in b.name.lower():
            d = (R3 @ (b.tail_local - b.head_local)).normalized()
            axis = d.cross(down)
            if axis.length < 1e-4:
                continue
            axis = (R3.inverted() @ axis).normalized()
            q = mathutils.Quaternion(axis, arms_down * 3.14159265 / 180.0)
            pb = arm.pose.bones[b.name]
            pb.rotation_mode = 'QUATERNION'
            rest_q = b.matrix_local.to_quaternion()
            pb.rotation_quaternion = rest_q.inverted() @ q @ rest_q
            turned.append(b.name)
    bpy.context.view_layer.update()
    for o in [o for o in bpy.data.objects if o.type == 'MESH']:
        mod = next((m for m in o.modifiers if m.type == 'ARMATURE'), None)
        if mod:
            mod.use_deform_preserve_volume = True
            bpy.context.view_layer.objects.active = o
            bpy.ops.object.modifier_apply(modifier=mod.name)
            m2 = o.modifiers.new('Armature', 'ARMATURE')
            m2.object = arm
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='POSE')
    bpy.ops.pose.armature_apply()
    bpy.ops.object.mode_set(mode='OBJECT')
    print('PREP arms %s turned down %.0f degrees, volume kept' % (turned, arms_down))
bpy.context.view_layer.update()
# A mesh hung on a bone (Cammy's hair) is skinned to it instead: applying a scaled armature's
# transform throws a bone-parented child far off.
for o in [o for o in bpy.data.objects if o.type == 'MESH' and o.parent == arm and o.parent_type == 'BONE']:
    bone, world = o.parent_bone, o.matrix_world.copy()
    o.parent = None
    o.matrix_world = world
    g = o.vertex_groups.new(name=bone)
    g.add(list(range(len(o.data.vertices))), 1.0, 'REPLACE')
    m = o.modifiers.new('Armature', 'ARMATURE')
    m.object = arm
    o.parent = arm
    o.matrix_parent_inverse = arm.matrix_world.inverted()
    print('PREP %s hung on bone %s: skinned to it' % (o.name, bone))
bpy.context.view_layer.update()


def bones(*words):
    """Heads (world) of the bones whose lower-case names hold every word."""
    out = []
    for b in arm.data.bones:
        low = b.name.lower()
        if all(w in low for w in words) and b.use_deform:
            out.append(arm.matrix_world @ b.head_local)
    return out


toes, feet = bones('toe') or bones('ball'), bones('foot') or bones('ankle')
if toes and feet:
    ty = sum(p.y for p in toes) / len(toes)
    fy = sum(p.y for p in feet) / len(feet)
    if ty > fy:
        print('PREP facing +Y: turned round')
        turn = mathutils.Matrix.Rotation(3.14159265, 4, 'Z')
        for o in [o for o in bpy.data.objects if o.parent is None]:
            o.matrix_world = turn @ o.matrix_world
        bpy.context.view_layer.update()
else:
    print('PREP no toe / foot bones to tell the facing; left as it is')

# Every transform into the vertices and bones, so the GLB's spaces are plain.
bpy.ops.object.select_all(action='SELECT')
bpy.context.view_layer.objects.active = arm
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
bpy.context.view_layer.update()
lefts = [arm.matrix_world @ b.head_local for b in arm.data.bones
         if b.use_deform and ('left' in b.name.lower() or b.name.endswith('.L') or b.name.endswith('_L')
                              or b.name.startswith('L_'))]
if lefts:
    lx = sum(p.x for p in lefts) / len(lefts)
    print('PREP her left side at x %+.3f (%s)' % (lx, 'as expected' if lx > 0 else 'MIRRORED? check the preview'))

if wrist_band > 0:
    # The forearm / hand split re-spread evenly across each wrist, over F of her height either side of
    # the joint along the forearm (a smooth step); fingers' and thumbs' shares stay as they are. Mixamo
    # put the whole blend on the forearm side, under the sci-fi warrior's glove cuff: her wrist hinged
    # sharply at the cuff when bent back (capture 1544).
    allz = [(o.matrix_world @ v.co).z for o in bpy.data.objects if o.type == 'MESH' for v in o.data.vertices]
    W = wrist_band * (max(allz) - min(allz))
    pairs = []
    for b in arm.data.bones:
        if 'forearm' in b.name.lower():
            kids = [c for c in b.children if 'hand' in c.name.lower()]
            if kids:
                pairs.append((b.name, kids[0].name))
    for fa, hd in pairs:
        wrist = arm.matrix_world @ arm.data.bones[hd].head_local
        axis = (wrist - arm.matrix_world @ arm.data.bones[fa].head_local).normalized()
        n = 0
        for o in [o for o in bpy.data.objects if o.type == 'MESH']:
            if fa not in o.vertex_groups or hd not in o.vertex_groups:
                continue
            gf, gh = o.vertex_groups[fa], o.vertex_groups[hd]
            for v in o.data.vertices:
                w = {g.group: g.weight for g in v.groups}
                sf, sh = w.get(gf.index, 0.0), w.get(gh.index, 0.0)
                if sf + sh <= 0.0:
                    continue
                t = (o.matrix_world @ v.co - wrist).dot(axis) / W
                if abs(t) >= 1.0 and (sf == 0.0 or sh == 0.0):
                    continue  # well away from the joint and on one bone only
                k = max(0.0, min(1.0, (t + 1.0) / 2.0))
                k = k * k * (3.0 - 2.0 * k)
                gf.add([v.index], (sf + sh) * (1.0 - k), 'REPLACE')
                gh.add([v.index], (sf + sh) * k, 'REPLACE')
                n += 1
        print('PREP wrist %s: forearm / hand split re-spread over %.3f either side (%d vertices)' % (hd, W, n))

images = {}


def find_file(f):
    full = f if os.path.isabs(f) else os.path.join(texdir, f)
    if not os.path.exists(full):
        b = os.path.basename(f).lower()
        full = next((os.path.join(dp, x) for dp, dn, fn in os.walk(folder) for x in fn if x.lower() == b), full)
    return full


def image(f, alpha=None):
    """The texture, cut down; alpha: a separate transparency image (Daz: the one wired to the Alpha input)."""
    if (f, alpha) not in images:
        full = find_file(f)
        im = bpy.data.images.load(full)
        own_hair = hair_tex and os.path.normcase(os.path.abspath(full)) == os.path.normcase(os.path.abspath(hair_tex))
        if max(im.size) > MAX_TEX and not own_hair:  # --hair-tex is painted for the hair: kept up to the atlas tile
            w, h = im.size
            k = MAX_TEX / max(w, h)
            im.scale(max(1, int(w * k)), max(1, int(h * k)))
        d, base = os.path.split(full)
        op = find_file(alpha) if alpha else os.path.join(d, re.sub('(?i)diffuse', 'Opacity', base))
        same = os.path.normcase(os.path.abspath(op)) == os.path.normcase(os.path.abspath(full))  # / and \ alike
        if same or not os.path.exists(op):
            # Daz pairs <name>_D with an <name>_O cut-out image (the eyelashes), not always wired.
            stem, ext = os.path.splitext(base)
            if re.search('(?i)_d$', stem):
                op = next((find_file(stem[:-2] + '_O' + e) for e in (ext, '.png', '.jpg')
                           if os.path.exists(find_file(stem[:-2] + '_O' + e))), op)
        if os.path.normcase(os.path.abspath(op)) != os.path.normcase(os.path.abspath(full)) and os.path.exists(op):
            # A separate opacity map (Fuse): its grey into the alpha.
            om = bpy.data.images.load(op)
            if tuple(om.size) != tuple(im.size):
                om.scale(im.size[0], im.size[1])
            a = om.pixels[:]
            px = list(im.pixels[:]) if im.channels == 4 else None
            if px is None:
                rgb = im.pixels[:]
                c = im.channels
                px = [0.0] * (im.size[0] * im.size[1] * 4)
                for j in range(im.size[0] * im.size[1]):
                    px[4 * j:4 * j + 3] = rgb[c * j:c * j + 3]
            oc = om.channels
            px[3::4] = a[0::oc]
            im2 = bpy.data.images.new(im.name + '_a', im.size[0], im.size[1], alpha=True)
            im2.pixels.foreach_set(px)
            im2.update()
            bpy.data.images.remove(om)
            bpy.data.images.remove(im)
            im = im2
            print('PREP %s: alpha from %s' % (base, os.path.basename(op)))
        cut = False
        if im.channels == 4:
            px = im.pixels[:]
            alphas = px[3::4]
            cut = sum(1 for a in alphas if a < 0.5) > len(alphas) // 100  # real holes, not a near-opaque layer
        im.pack()
        images[(f, alpha)] = (im, cut)
    return images[(f, alpha)]


for o in [o for o in bpy.data.objects if o.type == 'MESH' and not o.data.materials]:
    m = bpy.data.materials.new(o.name)
    m.use_nodes = True
    o.data.materials.append(m)
# UV tiles (Daz's UDIMs: torso in 1..2, legs 2..3, arms 3..4, eyes 6..7) folded into 0..1 face by face: the
# same texels under a repeating sampler, and a bake only fills 0..1.
for o in [o for o in bpy.data.objects if o.type == 'MESH' and o.data.uv_layers.active]:
    uvd = o.data.uv_layers.active.data
    moved = 0
    for p_ in o.data.polygons:
        us = [uvd[l].uv for l in p_.loop_indices]
        du = int((sum(u.x for u in us) / len(us)) // 1)
        dv = int((sum(u.y for u in us) / len(us)) // 1)
        if du or dv:
            for l in p_.loop_indices:
                uvd[l].uv = (uvd[l].uv.x - du, uvd[l].uv.y - dv)
            moved += 1
    if moved:
        print('PREP %s: %d faces folded into the first UV tile' % (o.name, moved))
used_tex, tinted = {}, set()
for mat in bpy.data.materials:
    f = texture_for(mat.name)
    alpha = None
    if mat.node_tree:
        # The textures the FBX links to (to Base Color, else the first; and to Alpha), found by file name
        # anywhere in the model folder (Daz's collected folder may be renamed when copied).
        tex = [n for n in mat.node_tree.nodes if n.type == 'TEX_IMAGE' and n.image]

        def wired(socket):
            return next((n for n in tex if any(l.to_socket.name == socket for o_ in n.outputs for l in o_.links)), None)
        base_n, alpha_n = wired('Base Color'), wired('Alpha')
        if alpha_n is None:
            # Not wired, but named as one (Daz: <name>_O, opacity, cutout).
            alpha_n = next((n for n in tex if n is not base_n and re.search(
                r'(?i)(_o$|opacity|cutout|alpha|_t$)', os.path.splitext(n.image.name)[0])), None)
        if not f:
            ln = base_n or next((n for n in tex if n is not alpha_n), None)
            if ln and os.path.exists(find_file(bpy.path.abspath(ln.image.filepath))):
                f = find_file(bpy.path.abspath(ln.image.filepath))
        if alpha_n and alpha_n is not base_n and os.path.exists(find_file(bpy.path.abspath(alpha_n.image.filepath))):
            alpha = find_file(bpy.path.abspath(alpha_n.image.filepath))
    if not f:
        print('PREP material %s: no texture found' % mat.name)
        continue
    im, cut = image(f, alpha)
    if mat.name in tints and im.name not in tinted:
        rgb_, _, k_ = tints[mat.name].partition(':')
        tr, tg, tb = [float(x) for x in rgb_.split(',')]
        k_ = float(k_) if k_ else 1.0
        tl = 0.2126 * tr + 0.7152 * tg + 0.0722 * tb
        import array
        px_ = array.array('f', [0.0]) * (im.size[0] * im.size[1] * 4)
        im.pixels.foreach_get(px_)
        for j in range(0, len(px_), 4):
            L_ = 0.2126 * px_[j] + 0.7152 * px_[j + 1] + 0.0722 * px_[j + 2]
            g_ = L_ / tl
            px_[j] += k_ * (min(1.0, tr * g_) - px_[j])
            px_[j + 1] += k_ * (min(1.0, tg * g_) - px_[j + 1])
            px_[j + 2] += k_ * (min(1.0, tb * g_) - px_[j + 2])
        im.pixels.foreach_set(px_)
        im.update()
        im.pack()
        tinted.add(im.name)
        print('PREP material %s: texture tinted toward %s by %.2f' % (mat.name, rgb_, k_))
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = next((n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED'), None) or nt.nodes.new('ShaderNodeBsdfPrincipled')
    for n in [n for n in nt.nodes if n.type == 'TEX_IMAGE']:
        nt.nodes.remove(n)
    t = nt.nodes.new('ShaderNodeTexImage')
    t.image = im
    nt.links.new(t.outputs['Color'], bsdf.inputs['Base Color'])
    for link in list(bsdf.inputs['Alpha'].links):
        nt.links.remove(link)
    if cut:
        # Alpha through a threshold: the glTF exporter writes alphaMode MASK.
        g = nt.nodes.new('ShaderNodeMath')
        g.operation = 'GREATER_THAN'
        g.inputs[1].default_value = 0.5
        nt.links.new(t.outputs['Alpha'], g.inputs[0])
        nt.links.new(g.outputs[0], bsdf.inputs['Alpha'])
    else:
        bsdf.inputs['Alpha'].default_value = 1.0
    outp = next((n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL'), None) or nt.nodes.new('ShaderNodeOutputMaterial')
    nt.links.new(bsdf.outputs['BSDF'], outp.inputs['Surface'])
    print('PREP material %s: %s%s' % (mat.name, f, ' (cut out)' if cut else ''))
    used_tex[mat.name] = (f, im, t)



def tighten(aname, am, at, tnode, cut):
    """--atlas-tight NAME: only the UV islands NAME's faces still use (skin under clothing was culled) packed
    afresh into a smaller square, their texels carried over by a Cycles emission bake; the size keeps at
    least 0.85 of the texel density they had."""
    import math
    if cut:
        print('PREP atlas %s: cut-out map, not repacked' % aname)
        return at
    W, H = at.size
    objs, uvarea = [], 0.0
    for o in [o for o in bpy.data.objects if o.type == 'MESH']:
        ai = next((i_ for i_, mt in enumerate(o.data.materials) if mt == am), None)
        if ai is None:
            continue
        objs.append((o, ai))
        uvd = o.data.uv_layers.active.data
        for p_ in o.data.polygons:
            if p_.material_index == ai:
                us = [uvd[l].uv for l in p_.loop_indices]
                uvarea += abs(sum(us[k].x * us[k - 1].y - us[k - 1].x * us[k].y for k in range(len(us)))) / 2
    need = uvarea * W * H / 0.6  # texels used, over a packing fill of about 0.6
    N = 64
    while N * N * (1 / 0.85) ** 2 < need and N < max(W, H):
        N *= 2
    density = math.sqrt(N * N / need) if need else 1.0
    if N * N >= W * H:
        print('PREP atlas %s: islands use %.0f%% of it; no smaller square keeps the detail' % (aname, 100 * uvarea))
        return at
    main_names = {}
    for o, ai in objs:
        main_names[o.name] = o.data.uv_layers.active.name
        lay = o.data.uv_layers.new(name='tight', do_init=True)
        o.data.uv_layers.active = lay
        for p_ in o.data.polygons:
            p_.select = p_.material_index == ai
    bpy.ops.object.mode_set(mode='OBJECT') if bpy.context.object and bpy.context.object.mode != 'OBJECT' else None
    bpy.ops.object.select_all(action='DESELECT')
    for o, ai in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0][0]
    ts = bpy.context.scene.tool_settings
    ts.use_uv_select_sync = True
    ts.mesh_select_mode = (False, False, True)
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.uv.pack_islands(rotate=True, merge_overlap=True, margin_method='FRACTION', margin=4.0 / N)
    bpy.ops.object.mode_set(mode='OBJECT')
    # Bake the old map, read through the old UVs, into the new square through the new ones.
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 1
    new = bpy.data.images.new(aname + '_tight', N, N, alpha=True)
    dummy = bpy.data.images.new('tight_dummy', 8, 8)
    nt = am.node_tree
    uvn = nt.nodes.new('ShaderNodeUVMap')
    uvn.uv_map = main_names[objs[0][0].name]
    nt.links.new(uvn.outputs['UV'], tnode.inputs['Vector'])
    em = nt.nodes.new('ShaderNodeEmission')
    nt.links.new(tnode.outputs['Color'], em.inputs['Color'])
    outp = next(n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL')
    old_surface = outp.inputs['Surface'].links[0].from_socket if outp.inputs['Surface'].links else None
    nt.links.new(em.outputs['Emission'], outp.inputs['Surface'])
    added = []
    for o, ai in objs:
        for mt in o.data.materials:
            if not mt or mt in [x[0] for x in added]:
                continue
            mt.use_nodes = True
            tb = mt.node_tree.nodes.new('ShaderNodeTexImage')
            tb.image = new if mt == am else dummy
            for n in mt.node_tree.nodes:
                n.select = False
            tb.select = True
            mt.node_tree.nodes.active = tb
            added.append((mt, tb))
    for o, ai in objs:
        o.data.uv_layers['tight'].active_render = True
    bpy.ops.object.bake(type='EMIT', use_clear=True, margin=8)
    for mt, tb in added:
        mt.node_tree.nodes.remove(tb)
    nt.nodes.remove(em)
    nt.nodes.remove(uvn)
    if old_surface:
        nt.links.new(old_surface, outp.inputs['Surface'])
    # The new UVs into the main layer for these faces; the extra layer removed.
    newarea = 0.0
    for o, ai in objs:
        tl = o.data.uv_layers['tight']
        for p_ in o.data.polygons:
            if p_.material_index == ai:
                us = [tl.data[l].uv for l in p_.loop_indices]
                newarea += abs(sum(us[k].x * us[k - 1].y - us[k - 1].x * us[k].y for k in range(len(us)))) / 2
    density = math.sqrt(newarea * N * N / (uvarea * W * H)) if uvarea else 1.0
    for o, ai in objs:
        main = o.data.uv_layers[main_names[o.name]]
        tl = o.data.uv_layers['tight']
        for p_ in o.data.polygons:
            if p_.material_index == ai:
                for l in p_.loop_indices:
                    main.data[l].uv = tl.data[l].uv
        o.data.uv_layers.remove(tl)
        main = o.data.uv_layers[main_names[o.name]]
        o.data.uv_layers.active = main
        main.active_render = True
    sc.render.engine = 'BLENDER_WORKBENCH'
    tnode.image = new
    new.pack()
    bpy.data.images.remove(dummy)
    bpy.data.images.remove(at)
    print('PREP atlas %s: repacked %dx%d -> %dx%d (islands used %.0f%%, detail kept %.2f)' % (
        aname, W, H, N, N, 100 * uvarea, density))
    return new

def build_atlas(aname, patterns):
    """--atlas NAME=MAT,MAT,...: those materials' textures (after any tint, before the light bake) laid out
    as square tiles of one NAME image (power-of-two sides; a tile halved, smallest surface first, until
    they fit), their faces' UVs moved into their tile, and the faces given one material NAME. With
    --atlas-dir the unlit image is saved there as NAME.png, and a NAME.png already there (repainted) is
    used instead of the composed one."""
    import array
    import fnmatch
    mats = [m for m in used_tex if any(fnmatch.fnmatchcase(m, pt) for pt in patterns)]
    if not mats:
        print('PREP atlas %s: no materials match %s' % (aname, patterns))
        return
    ims = []
    for m in mats:
        if used_tex[m][1] not in ims:
            ims.append(used_tex[m][1])
    cut = any(len(used_tex[m][2].outputs['Alpha'].links) > 0 for m in mats)
    # Surface each image covers (world area of its faces): the tile sizes follow it.
    area = {im.name: 0.0 for im in ims}
    meshes_ = [o for o in bpy.data.objects if o.type == 'MESH']
    for o in meshes_:
        for p_ in o.data.polygons:
            if p_.material_index < len(o.data.materials):
                mt = o.data.materials[p_.material_index]
                if mt and mt.name in mats:
                    area[used_tex[mt.name][1].name] += p_.area
    N = atlas_size

    def p2(x):
        return 1 << max(0, int(x) - 1).bit_length()
    # Each tile its texture's own size (no upscaling), up to N; two N squares side by side before any
    # tile is halved.
    size = {im.name: min(N, p2(max(im.size))) for im in ims}
    W = N if sum(v * v for v in size.values()) <= N * N else 2 * N
    while sum(v * v for v in size.values()) > W * N:
        k = min(size, key=lambda n: (area[n] + 1e-9) / (size[n] * size[n]))
        size[k] //= 2
    # Pack (power-of-two squares, largest first, each into the first free square that holds it).
    free, place = [(x_, 0, N) for x_ in range(0, W, N)], {}
    for nm in sorted(size, key=lambda n: (-size[n], -area[n])):
        s_ = size[nm]
        j = next(j for j, f_ in enumerate(free) if f_[2] >= s_)
        x0, y0, fs = free.pop(j)
        while fs > s_:
            fs //= 2
            free[j:j] = [(x0 + fs, y0, fs), (x0, y0 + fs, fs), (x0 + fs, y0 + fs, fs)]
        place[nm] = (x0, y0, s_)
        free.sort(key=lambda f_: (f_[2], f_[1], f_[0]))
    H = N
    while H > 1 and all(y + s_ <= H // 2 for x, y, s_ in place.values()):
        H //= 2
    while W > 1 and all(x + s_ <= W // 2 for x, y, s_ in place.values()):
        W //= 2
    # Compose (image rows run bottom-up, like UV v).
    px = array.array('f', [0.0, 0.0, 0.0, 1.0]) * (W * H)
    for im in ims:
        x0, y0, s_ = place[im.name]
        src = im.copy()
        src.scale(s_, s_)
        ch = src.channels
        sp = array.array('f', [0.0]) * (s_ * s_ * ch)
        src.pixels.foreach_get(sp)
        if ch != 4:
            sp4 = array.array('f', [1.0]) * (s_ * s_ * 4)
            for c_ in range(min(ch, 3)):
                sp4[c_::4] = sp[c_::ch]
            if ch < 3:
                sp4[1::4] = sp[0::ch]
                sp4[2::4] = sp[0::ch]
            sp = sp4
        for r in range(s_):
            d0 = ((y0 + r) * W + x0) * 4
            px[d0:d0 + s_ * 4] = sp[r * s_ * 4:(r + 1) * s_ * 4]
        bpy.data.images.remove(src)
        print('PREP atlas %s: %s -> tile %dx%d at (%d, %d), %.3f m2' % (aname, im.name, s_, s_, x0, y0, area[im.name]))
    at = bpy.data.images.new(aname, W, H, alpha=True)
    at.pixels.foreach_set(px)
    at.update()
    at.pack()
    # The faces' UVs into their tiles (half a texel in from the edge); UVs a little past 0..1 clamped.
    am = bpy.data.materials.new(aname)
    am.use_nodes = True
    nt = am.node_tree
    bsdf = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
    t = nt.nodes.new('ShaderNodeTexImage')
    t.image = at
    nt.links.new(t.outputs['Color'], bsdf.inputs['Base Color'])
    if cut:
        g = nt.nodes.new('ShaderNodeMath')
        g.operation = 'GREATER_THAN'
        g.inputs[1].default_value = 0.5
        nt.links.new(t.outputs['Alpha'], g.inputs[0])
        nt.links.new(g.outputs[0], bsdf.inputs['Alpha'])
    clamped = 0
    for o in meshes_:
        slots = {i_: mt.name for i_, mt in enumerate(o.data.materials) if mt and mt.name in mats}
        if not slots or not o.data.uv_layers.active:
            continue
        o.data.materials.append(am)
        ai = len(o.data.materials) - 1
        uvd = o.data.uv_layers.active.data
        for p_ in o.data.polygons:
            if p_.material_index not in slots:
                continue
            x0, y0, s_ = place[used_tex[slots[p_.material_index]][1].name]
            for l in p_.loop_indices:
                u, v = uvd[l].uv
                if u < 0.0 or u > 1.0 or v < 0.0 or v > 1.0:
                    clamped += 1
                u, v = min(1.0, max(0.0, u)), min(1.0, max(0.0, v))
                uvd[l].uv = ((x0 + 0.5 + u * (s_ - 1)) / W, (y0 + 0.5 + v * (s_ - 1)) / H)
            p_.material_index = ai
    if aname in tight_names:
        at = tighten(aname, am, at, t, cut)
        W, H = at.size
    painted = os.path.join(atlas_dir, aname + '.png') if atlas_dir else None
    if painted and os.path.exists(painted):
        user = bpy.data.images.load(painted)
        if tuple(user.size) != (W, H):
            user.scale(W, H)
        ch = user.channels
        up = array.array('f', [0.0]) * (W * H * ch)
        user.pixels.foreach_get(up)
        if ch != 4:
            up4 = array.array('f', [1.0]) * (W * H * 4)
            for c_ in range(3):
                up4[c_::4] = up[min(c_, ch - 1)::ch]
            up = up4
        at.pixels.foreach_set(up)
        bpy.data.images.remove(user)
        print('PREP atlas %s: using the painted %s' % (aname, painted))
    elif painted:
        os.makedirs(atlas_dir, exist_ok=True)
        at.filepath_raw = painted
        at.file_format = 'PNG'
        at.save()
        print('PREP atlas %s: saved %s (%dx%d) to paint' % (aname, painted, W, H))
    at.update()
    at.pack()
    for m in mats:
        del used_tex[m]
    used_tex[am.name] = (painted or aname, at, t)
    print('PREP atlas %s: %d materials, %d images -> %dx%d%s%s' % (
        aname, len(mats), len(ims), W, H, ' (cut out)' if cut else '',
        ', %d UV corners clamped into 0..1' % clamped if clamped else ''))


for aname_, pats_ in atlases:
    build_atlas(aname_, pats_)

def shade_bake():
    """Soft light from above (a sky, a sun high in front) with each material's normal map, baked as
    light only, then multiplied into its texture."""
    import array
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    # 64 (was 24): with fewer, rays from a surface right against another (a collar on the neck, hair ends on it)
    # left dark specks in the --bake-ao creases (Regina Reimagined's collar, 2026-11-21).
    sc.cycles.samples = 64 if bake_ao else 24
    sc.render.bake.margin = 8
    world = bpy.data.worlds.new('bake')
    world.use_nodes = True
    world.node_tree.nodes['Background'].inputs['Color'].default_value = (1, 1, 1, 1)
    world.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.7
    sc.world = world
    if bake_ao:
        # --bake-ao (step 141): creases only (ambient occlusion), no sun: the game's own lights shade the
        # pack in the mod ([model] shading = ao).
        sc.world.light_settings.distance = 0.06
    sun = bpy.data.objects.new('sun', bpy.data.lights.new('sun', 'SUN'))
    sun.data.energy = 2.0
    sun.data.angle = 0.6
    # From in front, a little above (she faces -Y): a surface facing front stays so however an arm hangs.
    # (From high above, the T-pose arms' tops baked bright and showed as a light step at the shoulder once
    # the arms hung down, capture 2921.)
    sun.rotation_euler = (1.31, 0.0, 0.0)
    if not bake_ao:
        sc.collection.objects.link(sun)
    # One bake target per texture: materials sharing a texture (Mixamo's body, eyes and lashes) bake
    # into the same one, and it is multiplied in once.
    targets, extra, nodes = {}, [], []
    # --hair-mesh (2026-11-28): its texture is left unshaded. Its UVs wrap round the head, so layers lying over
    # each other share texels and the hidden inner layers' occlusion would darken the outer hair in blotches.
    hair_mats = {'HairShell'} | {an for an, pats in atlases if 'HairShell' in pats} if hair_meshes else set()
    skip_shade = set()
    for mname, (f, im, tnode) in used_tex.items():
        if mname in hair_mats:
            skip_shade.add(im.name)
        mat = bpy.data.materials[mname]
        nt = mat.node_tree
        bsdf = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
        # An OBJ's material comes in metallic (Fuse's Ks 1): no diffuse light to bake.
        # Daz skin comes in with subsurface scattering, which also leaves no plain diffuse light to bake.
        for k, v in (('Metallic', 0.0), ('Transmission Weight', 0.0), ('Coat Weight', 0.0), ('Roughness', 0.8),
                     ('Subsurface Weight', 0.0), ('Emission Strength', 0.0)):
            if k in bsdf.inputs and not bsdf.inputs[k].links:
                bsdf.inputs[k].default_value = v
        full = f if os.path.isabs(f) else os.path.join(texdir, f)
        d, base = os.path.split(full)
        nf = os.path.join(d, re.sub('(?i)(diffuse|basecolor|base_color|albedo|color)', 'Normal', base, count=1))
        if nf != full and os.path.exists(nf):
            ni = bpy.data.images.load(nf)
            ni.colorspace_settings.name = 'Non-Color'
            tn = nt.nodes.new('ShaderNodeTexImage')
            tn.image = ni
            nm = nt.nodes.new('ShaderNodeNormalMap')
            nt.links.new(tn.outputs['Color'], nm.inputs['Color'])
            nt.links.new(nm.outputs['Normal'], bsdf.inputs['Normal'])
            extra.append((nt, [tn, nm]))
        if im.name not in targets:
            tg_ = bpy.data.images.new('bake_' + im.name, im.size[0], im.size[1], float_buffer=True)
            # Filled with -1 first: what the bake leaves at -1 is outside every UV island, so a texel it baked
            # fully occluded (0) is told apart from one it never touched (both were 0 with use_clear).
            tg_.pixels.foreach_set(array.array('f', [-1.0]) * (im.size[0] * im.size[1] * 4))
            targets[im.name] = (tg_, im)
        tb = nt.nodes.new('ShaderNodeTexImage')
        tb.image = targets[im.name][0]
        for n in nt.nodes:
            n.select = False
        tb.select = True
        nt.nodes.active = tb
        nodes.append((nt, tb))
    meshes_ = [o for o in bpy.data.objects if o.type == 'MESH']
    bpy.ops.object.select_all(action='DESELECT')
    for o in meshes_:
        o.select_set(True)
    bpy.context.view_layer.objects.active = meshes_[0]
    if bake_ao:
        bpy.ops.object.bake(type='AO', use_clear=False, margin=8)
    else:
        bpy.ops.object.bake(type='DIFFUSE', pass_filter={'DIRECT', 'INDIRECT'}, use_clear=True, margin=8)
    for nt, tb in nodes:
        nt.nodes.remove(tb)
    for iname, (tgt, im) in targets.items():
        if iname in skip_shade:
            print('PREP texture %s: left unshaded (--hair-mesh: layers share its texels)' % iname)
            continue
        L = array.array('f', [0.0]) * (tgt.size[0] * tgt.size[1] * 4)
        tgt.pixels.foreach_get(L)
        if bake_ao:
            # Dark specks out: a texel more than 0.12 darker than the middle of its 5x5 neighbourhood (inside the
            # UV islands) takes that middle value; creases are wider than a speck and stay.
            import numpy as np
            w_, h_ = tgt.size[0], tgt.size[1]
            A = np.frombuffer(L, dtype=np.float32).reshape(h_, w_, 4)[:, :, 0].copy()
            Ain = np.where(A >= 0.0, A, np.nan)
            pad = np.pad(Ain, 2, constant_values=np.nan)
            stack = np.stack([pad[dy:dy + h_, dx:dx + w_] for dy in range(5) for dx in range(5)])
            import warnings
            with warnings.catch_warnings():
                warnings.simplefilter('ignore')
                med = np.nanmedian(stack, axis=0)
            fix = (A >= 0.0) & np.isfinite(med) & (A < med - 0.12)
            if fix.any():
                A[fix] = med[fix]
                for c_ in range(3):
                    L[c_::4] = array.array('f', A.ravel().tolist())
                print('PREP texture %s: %d dark specks cleaned from the creases' % (iname, int(fix.sum())))
        lum = sorted(L[k] for k in range(0, len(L), 4 * 7) if (L[k] >= 0.0 if bake_ao else L[k] > 1e-4))
        if not lum:
            print('PREP texture %s: bake came out black (max %.4f, %d px), left as it was' % (iname, max(L), len(L) // 4))
            continue
        ref = 1.0 if bake_ao else lum[int(len(lum) * 0.9)]
        C = array.array('f', [0.0]) * (im.size[0] * im.size[1] * 4)
        im.pixels.foreach_get(C)
        for k in range(0, len(C), 4):
            l = L[k]
            if (l < 0.0) if bake_ao else (l <= 1e-4):
                continue  # outside every UV island
            g = 0.35 + 0.65 * min(1.0, l) if bake_ao else min(1.1, 0.3 + 0.8 * l / ref)
            C[k] *= g
            C[k + 1] *= g
            C[k + 2] *= g
        im.pixels.foreach_set(C)
        im.update()
        im.pack()
        print('PREP texture %s: %s' % (iname, 'creases baked in (occlusion only)' if bake_ao
                                           else 'light baked in (90%% level %.2f)' % ref))
    # The normal maps were for the bake only (the game has no use for them).
    for nt, ns in extra:
        for n in ns:
            nt.nodes.remove(n)
    if sun.name in sc.collection.objects:
        sc.collection.objects.unlink(sun)
    bpy.data.objects.remove(sun)
    sc.render.engine = 'BLENDER_WORKBENCH'


if bake_shade:
    shade_bake()
# --blend-seam MAP[:CM] (tools/seam_blend.py): soft colour fades across that map's UV seams, on the finished map.
if blend_seams:
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import seam_blend
    for spec in blend_seams:
        mname, _, cm = spec.partition(':')
        seam_blend.blend(mname.strip(), float(cm) / 100.0 if cm else 0.03)
# --scalp-tint CM (tools/scalp_tint.py, 2026-11-29): the scalp under a --hair-mesh hair takes its root colour.
if scalp_tint and keep_whole:
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import scalp_tint as scalp_tint_mod
    ms_ = [o for o in bpy.data.objects if o.type == 'MESH']
    scalp_tint_mod.tint(bpy.data.objects[sorted(keep_whole)[0]], max(ms_, key=lambda o: len(o.vertex_groups)),
                        reach=scalp_tint / 100.0)

meshes = [o for o in bpy.data.objects if o.type == 'MESH']
rigify = any(b.name.startswith('DEF-') for b in arm.data.bones)
print('PREP %s: meshes %d, vertices %d, triangles %d, bones %d%s' % (
    name, len(meshes), sum(len(o.data.vertices) for o in meshes),
    sum(sum(len(p.vertices) - 2 for p in o.data.polygons) for o in meshes), len(arm.data.bones),
    ' (Rigify: deforming bones only)' if rigify else ''))
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_animations=False, export_skins=True,
                          export_morph=False, export_image_format='AUTO', export_yup=True, export_def_bones=rigify)

if preview:
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.display.shading.light = 'FLAT'
    sc.display.shading.color_type = 'TEXTURE'
    sc.render.resolution_x, sc.render.resolution_y = 900, 900
    lo = [min((o.matrix_world @ v.co)[k] for o in meshes for v in o.data.vertices) for k in range(3)]
    hi = [max((o.matrix_world @ v.co)[k] for o in meshes for v in o.data.vertices) for k in range(3)]
    c = [(lo[k] + hi[k]) / 2 for k in range(3)]
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc.collection.objects.link(cam)
    sc.camera = cam
    cam.data.type = 'ORTHO'
    cam.data.ortho_scale = (hi[2] - lo[2]) * 1.1
    base, ext = os.path.splitext(preview)
    for tag, d in (('front', (0, 1, 0)), ('side', (1, 0, 0))):
        cam.location = mathutils.Vector(c) - mathutils.Vector(d) * (5 + 2 * max(hi[k] - lo[k] for k in range(3)))
        cam.data.clip_end = 10 * (5 + 2 * max(hi[k] - lo[k] for k in range(3)))
        cam.rotation_euler = mathutils.Vector(d).to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = base + '_' + tag + ext
        bpy.ops.render.render(write_still=True)
