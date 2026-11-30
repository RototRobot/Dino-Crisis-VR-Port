r"""Blender (headless): a gun model in parts (FBX) to the one-mesh GLB gun_convert.py takes.

    blender -b --factory-startup --python tools/gun_prep.py -- <model folder> <out model.glb>

The parts are joined into one mesh with the texture in textures\ (the first .png), stood muzzle
forward (+Z in the GLB) and top up (+Y): the length is the model's longest axis, the muzzle the end
away from the magazine (a part named like "mag"), the top the side away from it. Prints the anchor
for gun_convert.py: the middle of the magazine, where the hand holds the grip.
"""
import os
import sys

import bpy
import mathutils

args = sys.argv[sys.argv.index('--') + 1:]
folder, out = args[0], args[1]
src = os.path.join(folder, 'source')
fbx = next(os.path.join(src, f) for f in sorted(os.listdir(src)) if f.lower().endswith('.fbx'))
texdir = os.path.join(folder, 'textures')
png = next(os.path.join(texdir, f) for f in sorted(os.listdir(texdir)) if f.lower().endswith('.png'))

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=fbx)
meshes = [o for o in bpy.data.objects if o.type == 'MESH' and len(o.data.vertices)]


def centre(objs):
    ws = [o.matrix_world @ v.co for o in objs for v in o.data.vertices]
    return mathutils.Vector([(min(w[k] for w in ws) + max(w[k] for w in ws)) / 2 for k in range(3)]), ws


mid, allw = centre(meshes)
size = [max(w[k] for w in allw) - min(w[k] for w in allw) for k in range(3)]
mags = [o for o in meshes if 'mag' in o.name.lower() and 'release' not in o.name.lower()]
magc, _ = centre(mags or meshes)
# Axes: the longest is the barrel; of the other two, the one the magazine sits furthest along is up.
order = sorted(range(3), key=lambda k: -size[k])
length = order[0]
rest = order[1:]
upk = max(rest, key=lambda k: abs(magc[k] - mid[k]))
fwd = mathutils.Vector([0, 0, 0])
fwd[length] = -1.0 if magc[length] > mid[length] else 1.0  # the muzzle: away from the magazine
up = mathutils.Vector([0, 0, 0])
up[upk] = -1.0 if magc[upk] > mid[upk] else 1.0            # the top: away from the magazine
print('GUN length axis %d, muzzle %s, up %s, size %s' % (length, tuple(fwd), tuple(up), [round(s, 3) for s in size]))
# Blender: forward -Y, up +Z (the GLB's +Z and +Y).
side = fwd.cross(up)
have = mathutils.Matrix((side, fwd, up)).transposed()          # columns: model side, forward, up
want = mathutils.Matrix(((1, 0, 0), (0, -1, 0), (0, 0, 1))).transposed()
rot = (want @ have.inverted()).to_4x4()
for o in [o for o in bpy.data.objects if o.parent is None]:
    o.matrix_world = rot @ o.matrix_world
bpy.context.view_layer.update()
bpy.ops.object.select_all(action='DESELECT')
for o in meshes:
    o.select_set(True)
bpy.context.view_layer.objects.active = meshes[0]
bpy.ops.object.parent_clear(type='CLEAR_KEEP_TRANSFORM')
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
mags_after = [o for o in meshes if o in mags]
magc2, _ = centre(mags_after or meshes)
bpy.ops.object.join()
gun = bpy.context.view_layer.objects.active
for o in [o for o in bpy.data.objects if o != gun]:
    bpy.data.objects.remove(o)
mat = bpy.data.materials.new('gun')
mat.use_nodes = True
nt = mat.node_tree
bsdf = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
t = nt.nodes.new('ShaderNodeTexImage')
t.image = bpy.data.images.load(png)
t.image.pack()
nt.links.new(t.outputs['Color'], bsdf.inputs['Base Color'])
gun.data.materials.clear()
gun.data.materials.append(mat)
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_animations=False, export_yup=True)
# Blender (x, y, z) -> GLB (x, z, -y).
print('GUN anchor %.4f %.4f %.4f' % (magc2.x, magc2.z, -magc2.y))
