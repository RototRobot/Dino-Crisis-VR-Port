r"""Blender (headless): a gun with no texture, only material colours (OBJ, FBX or .blend), to the GLB and
palette texture gun_convert.py takes.

    blender -b --factory-startup --python tools/gun_flat_prep.py -- <model file> <out folder>
        --muzzle AXIS --up AXIS --grip PART [--drop PART ...]

AXIS is the model's own axis toward the muzzle / the top: +x -x +y -y +z -z. Modifiers (mirror) are applied,
the parts joined, every face's colour put in palette.png (a 4x4 block per material, sRGB) with its UVs on
that block. The gun is stood muzzle +Z, top +Y and written to <out>\model.glb with palette.png. The anchor for
gun_convert.py (the middle of the part held in the hand, --grip) and the length are printed; pack.ini's scale
is the game's gun length / this length (the shotgun 493, the grenade gun 668, the handgun 271 game units).
A .blend is opened with its scripts off.
"""
import os
import sys

import bpy
import mathutils

args = sys.argv[sys.argv.index('--') + 1:]
src, outdir = args[0], args[1]
opt = {'drop': []}
i = 2
while i < len(args):
    k = args[i].lstrip('-')
    if k == 'drop':
        opt['drop'].append(args[i + 1])
    else:
        opt[k] = args[i + 1]
    i += 2
AX = {'+x': (1, 0, 0), '-x': (-1, 0, 0), '+y': (0, 1, 0), '-y': (0, -1, 0), '+z': (0, 0, 1), '-z': (0, 0, -1)}
muzzle, up = mathutils.Vector(AX[opt['muzzle']]), mathutils.Vector(AX[opt['up']])

if src.lower().endswith('.blend'):
    bpy.ops.wm.open_mainfile(filepath=src, load_ui=False, use_scripts=False)
else:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    if src.lower().endswith('.obj'):
        bpy.ops.wm.obj_import(filepath=src)
    else:
        bpy.ops.import_scene.fbx(filepath=src)
dg = bpy.context.evaluated_depsgraph_get()


def colour(m):
    if m is None:
        return (0.5, 0.5, 0.5)
    if m.node_tree:
        # Principled's Base Color, else any shader's Color (an old file's Diffuse BSDF).
        for n in m.node_tree.nodes:
            for name in ('Base Color', 'Color'):
                if n.type.startswith('BSDF') and name in n.inputs and not n.inputs[name].links:
                    return tuple(n.inputs[name].default_value[:3])
    return tuple(m.diffuse_color[:3])


def srgb(c):
    return 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055


# Every face, world space, with its material's colour.
faces, mats, grip_pts = [], [], []
for o in [o for o in bpy.data.objects if o.type == 'MESH']:
    if o.name in opt['drop']:
        print('PREP dropped %s' % o.name)
        continue
    ev = o.evaluated_get(dg)
    me = ev.to_mesh()
    mw = o.matrix_world
    for p in me.polygons:
        m = o.material_slots[p.material_index].material if p.material_index < len(o.material_slots) else None
        key = colour(m)
        if key not in mats:
            mats.append(key)
        faces.append(([mw @ me.vertices[v].co for v in p.vertices], mats.index(key)))
        if o.name == opt.get('grip'):
            grip_pts.extend(mw @ me.vertices[v].co for v in p.vertices)
    ev.to_mesh_clear()
if not grip_pts:
    raise SystemExit('PREP no grip part %r' % opt.get('grip'))

# Stand it: muzzle -> +Z, top -> +Y, right = up x muzzle -> +X.
right = up.cross(muzzle)
R = mathutils.Matrix((right, up, muzzle))  # rows: model axes -> new x, y, z
allp = [R @ v for vs, k in faces for v in vs]
lo = mathutils.Vector([min(p[k] for p in allp) for k in range(3)])
hi = mathutils.Vector([max(p[k] for p in allp) for k in range(3)])
gp = [R @ v for v in grip_pts]
anchor = sum(gp, mathutils.Vector()) / len(gp)

# Palette: 4x4 texels per colour, in rows of 8.
n = len(mats)
cols = 8
rows = (n + cols - 1) // cols
W, H = cols * 4, max(1, rows) * 4
img = bpy.data.images.new('palette', W, H, alpha=True, float_buffer=False)
img.colorspace_settings.name = 'Non-Color'
px = [0.0] * (W * H * 4)
for k, c in enumerate(mats):
    bx, by = (k % cols) * 4, (k // cols) * 4
    for y in range(by, by + 4):
        for x in range(bx, bx + 4):
            j = (y * W + x) * 4
            px[j:j + 4] = [srgb(c[0]), srgb(c[1]), srgb(c[2]), 1.0]
img.pixels.foreach_set(px)
img.update()
os.makedirs(outdir, exist_ok=True)
img.filepath_raw = os.path.join(outdir, 'palette.png')
img.file_format = 'PNG'
img.save()
print('PREP colours (sRGB): %s' % [tuple(round(srgb(x), 2) for x in c) for c in mats])

me = bpy.data.meshes.new('gun')
verts, polys, uvs = [], [], []
for vs, k in faces:
    base = len(verts)
    verts.extend(R @ v for v in vs)
    polys.append(list(range(base, base + len(vs))))
    u = ((k % cols) * 4 + 2) / W
    v = 1.0 - ((k // cols) * 4 + 2) / H
    uvs.extend([(u, v)] * len(vs))
me.from_pydata([tuple(v) for v in verts], [], polys)
uvl = me.uv_layers.new(name='UVMap')
for li, l in enumerate(me.loops):
    uvl.data[li].uv = uvs[l.vertex_index]
me.validate()
for f in me.polygons:
    f.use_smooth = False
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
ob = bpy.data.objects.new('gun', me)
bpy.context.scene.collection.objects.link(ob)
mat = bpy.data.materials.new('palette')
mat.use_nodes = True
t = mat.node_tree.nodes.new('ShaderNodeTexImage')
t.image = img
bsdf = next(n_ for n_ in mat.node_tree.nodes if n_.type == 'BSDF_PRINCIPLED')
mat.node_tree.links.new(t.outputs['Color'], bsdf.inputs['Base Color'])
me.materials.append(mat)
# The GLB is Y-up: Blender's (x, y, z) here is already the gun's (x right, y up, z muzzle), so write it
# without the exporter's axis change.
bpy.ops.export_scene.gltf(filepath=os.path.join(outdir, 'model.glb'), export_format='GLB', export_yup=False,
                          export_animations=False, export_image_format='AUTO')
length = hi.z - lo.z
print('PREP %d faces, %d colours; length %.4f (muzzle axis), height %.4f, width %.4f' % (
    len(faces), n, length, hi.y - lo.y, hi.x - lo.x))
print('PREP anchor %.4f %.4f %.4f (the --grip part)' % tuple(anchor))
# The game's own gun frame (hands.cpp FindGun) takes the middle of the gun's rear half as its grip point;
# a long gun matched to it lines up with the game's (the handgun's rear half is its grip anyway). Area
# weighted here, as this mesh is far denser than the game's.
mid = (lo.z + hi.z) / 2
acc, area = mathutils.Vector(), 0.0
for vs, k in faces:
    ps = [R @ v for v in vs]
    c = sum(ps, mathutils.Vector()) / len(ps)
    if c.z >= mid:
        continue
    a_ = 0.0
    for t in range(1, len(ps) - 1):
        a_ += ((ps[t] - ps[0]).cross(ps[t + 1] - ps[0])).length / 2
    acc += c * a_
    area += a_
rear = acc / area if area else anchor
print('PREP rear-half anchor %.4f %.4f %.4f (the grip point of the game gun)' % tuple(rear))
print("PREP scale for the shotgun %.1f, the grenade gun %.1f" % (493 / length, 668 / length))

if opt.get('preview'):
    # Side view (from her right, +X): muzzle to the right, top up; a small marker at the anchor.
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.display.shading.light = 'FLAT'
    sc.display.shading.color_type = 'TEXTURE'
    sc.render.resolution_x, sc.render.resolution_y = 1200, 600
    mk = bpy.data.objects.new('anchor', bpy.data.meshes.new('anchor'))
    s = 0.03 * length
    a = anchor
    mk.data.from_pydata([(a.x + s, a.y - s, a.z), (a.x + s, a.y + s, a.z), (a.x + s, a.y, a.z - s), (a.x + s, a.y, a.z + s)],
                        [], [(0, 2, 1), (0, 1, 3)])
    sc.collection.objects.link(mk)
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc.collection.objects.link(cam)
    sc.camera = cam
    cam.data.type = 'ORTHO'
    cam.data.ortho_scale = length * 1.1
    c = (lo + hi) / 2
    cam.location = (hi.x + 10 * length, c.y, c.z)
    cam.rotation_euler = mathutils.Vector((-1, 0, 0)).to_track_quat('-Z', 'Y').to_euler()
    cam.data.clip_end = 100 * length
    sc.render.filepath = opt['preview']
    bpy.ops.render.render(write_still=True)
