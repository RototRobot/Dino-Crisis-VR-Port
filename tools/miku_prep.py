r"""Blender (headless): the Brazilian Miku FBX (ValveBiped rig, twin tails on bone chains) to a GLB
that body_convert.py takes.

    blender -b --factory-startup --python tools/miku_prep.py -- <model folder> <out model.glb> [preview.png]

The FBX names no texture files, so each material's texture is set here from the model's textures
folder (checked by laying each material's UVs over the textures). Transparent overlays (tears, eye
highlights, hair shadow) are dropped, as the textures have no alpha; the heaviest meshes are reduced;
the textures are scaled down; the walk animation is dropped (the rig's rest pose is the bind pose).
"""
import os
import sys

import bpy

args = sys.argv[sys.argv.index('--') + 1:]
folder, out = args[0], args[1]
preview = args[2] if len(args) > 2 else None
fbx = next(os.path.join(folder, 'source', f) for f in os.listdir(os.path.join(folder, 'source')) if f.lower().endswith('.fbx'))
texdir = os.path.join(folder, 'textures')

# Material: texture file, its size here.
TEXTURE = {
    'Body': 'Body2out.jpg', 'Neck': 'Body2out.jpg', 'Nails': 'Body2out.jpg',
    'Head': 'Tan3out.jpg', 'Mouth': 'Tan3out.jpg', 'Expre': 'Tan3out.jpg', 'Eyelashes': 'Tan3out.jpg',
    'Eyebrows': 'Tan3out.jpg', 'Eyeball': 'Tan3out.jpg', 'Heart Star': 'Tan3out.jpg',
    'Eyes': 'Eyesout.jpg',
    'Hair1': 'hair_MikuApout.jpg', 'Hair2': 'hair_MikuApout.jpg', 'Hair3': 'hair_MikuApout.jpg',
    'Underwears': 'bikiniout.jpg', 'Shorts': 'bikiniout.jpg', 'Tie': 'bikiniout.jpg',
    'Shirt': 'clothes1out.jpg', 'Fflops': 'clothes1out.jpg',
    'Rose': 'redout.jpg',
    'neckless': 'gold2out.jpg', 'Earrings': 'gold2out.jpg', 'Bracelet': 'gold2out.jpg', 'Bracelet2': 'gold2out.jpg',
    'Sunglasses1': 'sunglass1out.jpg', 'Sunglasses2': 'sunglass1out.jpg', 'Sunglasses3': 'sunglass1out.jpg',
}
SIZE = {'Body2out.jpg': 1024, 'Tan3out.jpg': 1024, 'hair_MikuApout.jpg': 1024, 'bikiniout.jpg': 512,
        'clothes1out.jpg': 512, 'Eyesout.jpg': 256, 'redout.jpg': 256, 'gold2out.jpg': 128, 'sunglass1out.jpg': 128}
DROP = {'Tears', 'Eye Highlights', 'Hairshadow'}
# Mesh reductions (Decimate collapse ratio) by material.
REDUCE = {'neckless': 0.06, 'Hair3': 0.3, 'Sunglasses1': 0.25, 'Sunglasses2': 0.4, 'Bracelet': 0.3,
          'Hair1': 0.6, 'Body': 0.7, 'Underwears': 0.5, 'Shorts': 0.5, 'Head': 0.8, 'Rose': 0.5, 'Nails': 0.5}

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=fbx, ignore_leaf_bones=False)
arm = next(o for o in bpy.data.objects if o.type == 'ARMATURE')
arm.animation_data_clear()
for a in list(bpy.data.actions):
    bpy.data.actions.remove(a)
for pb in arm.pose.bones:
    pb.location, pb.rotation_quaternion, pb.rotation_euler, pb.scale = (0, 0, 0), (1, 0, 0, 0), (0, 0, 0), (1, 1, 1)

for o in [o for o in bpy.data.objects if o.type == 'MESH']:
    name = o.data.materials[0].name if o.data.materials else ''
    if name in DROP:
        bpy.data.objects.remove(o)
        continue
    if name in REDUCE:
        bpy.context.view_layer.objects.active = o
        m = o.modifiers.new('reduce', 'DECIMATE')
        m.ratio = REDUCE[name]
        bpy.ops.object.modifier_move_to_index(modifier='reduce', index=0)
        bpy.ops.object.modifier_apply(modifier='reduce')

# Every transform into the vertices and bones, so the GLB's spaces are plain.
bpy.ops.object.select_all(action='SELECT')
bpy.context.view_layer.objects.active = arm
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

images = {}
for f, s in SIZE.items():
    im = bpy.data.images.load(os.path.join(texdir, f))
    if max(im.size) > s:
        w, h = im.size
        k = s / max(w, h)
        im.scale(max(1, int(w * k)), max(1, int(h * k)))
    im.pack()
    images[f] = im
for mat in bpy.data.materials:
    f = TEXTURE.get(mat.name)
    if not f:
        continue
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = next((n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED'), None) or nt.nodes.new('ShaderNodeBsdfPrincipled')
    for n in [n for n in nt.nodes if n.type == 'TEX_IMAGE']:
        nt.nodes.remove(n)
    t = nt.nodes.new('ShaderNodeTexImage')
    t.image = images[f]
    nt.links.new(t.outputs['Color'], bsdf.inputs['Base Color'])
    outp = next((n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL'), None) or nt.nodes.new('ShaderNodeOutputMaterial')
    nt.links.new(bsdf.outputs['BSDF'], outp.inputs['Surface'])

meshes = [o for o in bpy.data.objects if o.type == 'MESH']
print('PREP meshes %d, vertices %d, triangles %d' % (len(meshes), sum(len(o.data.vertices) for o in meshes),
                                                    sum(sum(len(p.vertices) - 2 for p in o.data.polygons) for o in meshes)))
for b in ('ValveBiped.Bip01_Head1', 'ValveBiped.Bip01_R_Foot', 'toe_r', 'ValveBiped.Bip01_R_Hand', 'ValveBiped.Bip01_R_Thigh'):
    bb = arm.data.bones.get(b)
    if bb:
        print('PREP bone %s %s' % (b, tuple(round(x, 3) for x in arm.matrix_world @ bb.head_local)))

bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_animations=False, export_skins=True,
                          export_morph=False, export_image_format='AUTO', export_yup=True)

if preview:
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.display.shading.light = 'FLAT'
    sc.display.shading.color_type = 'TEXTURE'
    sc.render.resolution_x, sc.render.resolution_y = 900, 900
    lo = [min((o.matrix_world @ v.co)[k] for o in meshes for v in o.data.vertices) for k in range(3)]
    hi = [max((o.matrix_world @ v.co)[k] for o in meshes for v in o.data.vertices) for k in range(3)]
    c = [(lo[k] + hi[k]) / 2 for k in range(3)]
    print('PREP bounds', [round(x, 3) for x in lo], [round(x, 3) for x in hi])
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    sc.collection.objects.link(cam)
    sc.camera = cam
    cam.data.type = 'ORTHO'
    cam.data.ortho_scale = (hi[2] - lo[2]) * 1.1
    import mathutils
    base, ext = os.path.splitext(preview)
    for tag, d in (('front', (0, 1, 0)), ('side', (1, 0, 0)), ('back', (0, -1, 0))):
        cam.location = mathutils.Vector(c) - mathutils.Vector(d) * 5
        cam.rotation_euler = mathutils.Vector(d).to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = base + '_' + tag + ext
        bpy.ops.render.render(write_still=True)
