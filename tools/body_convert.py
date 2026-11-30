r"""Turns a rigged player model (GLB) into the file the mod loads.

    python tools/body_convert.py <model.glb> <out body.bin> [preview.png] [--stand-by-shoulders]

--arms-to-sockets lets each upper arm start where the torso puts its shoulder, across and down (her own
shoulder width and slope) and still end at the game's elbow, instead of being pulled in onto the game's shoulder joint: a
model with broader shoulders than Regina's otherwise has its arms sunk into its shoulders, which then look
narrow (the sci-fi warrior on its Mixamo rig: 3.3 cm each side).
--arms-out=N sets each arm root N game units further out than its socket (with --arms-to-sockets).
--torso-scale=K scales the torso (and the head with it) by K on top of its fit: shorter from the waist up
(with --arms-to-sockets the arms follow the shoulders down). --neck-drop=N sets the head N game units lower.
--hips-upright=K keeps K of the hips' stand-up turn (onto the game's hips frame).
--head-scale=K scales the head (and what it wears) by K about its neck: everything below the head is fitted
to the game's skeleton, so a big head or hat is all a model's extra height (the sci-fi warrior, cap and
all, stood 4.5 cm over Regina's eyes; 0.92).
--stand-by-shoulders stands the chest up by its shoulders (the line from the waist to the shoulders'
middle onto the game's) instead of by its spine, so the shoulder joints land on the game's and the arms
meet their sockets; for a model whose shoulders sit further back of its spine than Regina's (the
sci-fi warrior: 8 cm off by the spine, capture 1318). Off, every earlier pack converts as before.

An optional add-on, as a model has its own licence: the file goes in a pack folder in the game,
mods\player\regina\<pack>\body.bin, never into the mod.
The model's joints are mapped by name onto the game's 15 player bones (their rest offsets are the log's
"body: bone" lines); finger joints stay as they are, posed by the mod. Coordinates become the
game's rest space: x her right, y down, z forward, game units.

Two rigs are known (RIG below): the first model's, and the ValveBiped one (with twin tails on joint
chains, swung by the mod as hair).

File, little endian: 'DCBM', u32 version 4, joints, vertices, indices, batches, textures; then:
joints: i32 parent, i32 bone, i32 group (0 none, 1 thumb, 2 index, 3 others, 4 hair, 5 eye), float pivot[3], c[9],
axis[3] (a finger's bend axis; hair: its segment, pivot to the next joint), curl;
vertices: float p[3], n[3], uv[2], u8 joint[4], float weight[4], heaviest first;
batches: u32 first index, index count, texture, flags (1 alpha test);
indices: u16; textures: u32 width, height, then BGRA, top row first;
then 'SOFT', float centre[2][3] (her left, her right), radius, and per vertex float weight[2]: how much
of each soft part's spring it takes (the first rig's breasts have no bones: found by shape);
then 'HAIR', u32 spheres, per sphere i32 bone, float centre[3], radius: what the hair is kept out of;
then 'GLUT', as 'SOFT' for the glutes (found by shape), their springs on the hips.
"""
import io
import math
import json
import struct
import sys

from PIL import Image, ImageDraw

SCALE = 1040.0  # game units per metre, from the arm and leg lengths

# The game's bones at rest: parent, offset (log, 2026-11-02).
OFFSET = {0: (0, -1174, 0), 1: (145, -282, -49), 2: (50, 251, 1), 3: (42, 223, 36), 4: (-145, -282, -49),
          5: (-50, 251, 1), 6: (-42, 223, 36), 7: (0, -291, -41), 8: (0, -7, 0), 9: (87, 198, -20), 10: (-9, 433, 0),
          11: (-7, 444, -49), 12: (-87, 198, -20), 13: (9, 433, 0), 14: (7, 444, -49)}
PARENT = {0: -1, 1: 0, 2: 1, 3: 2, 4: 0, 5: 4, 6: 5, 7: 0, 8: 0, 9: 8, 10: 9, 11: 10, 12: 8, 13: 12, 14: 13}

# A rig, found by its joint names:
#   bone: model joint to game bone (a joint not named goes with its parent). In the game her right
#     hand (the gun) is bone 3, on +x. The neck goes with the chest, so first person keeps it and
#     the collar (burst 1420).
#   pivot: each game bone's model joint. limb: the model's bone to the next joint, turned onto the
#     game's rest direction.
#   fingers: (hand bone, group 1 thumb / 2 index / 3 others, three joints).
#   palm: 'down' (the bind pose's palms face down) or 'joints' (from the knuckles).
#   soft: None (found by shape) or the soft parts' joints per side (her left, her right).
#   hair: chains of joints from the head, each one's tip the next; the last is a tip only.
#   scale: game units per model unit, or None for the game's leg length.
CAREN = {
    'bone': {'ashi': 8, 'se_01': 0, 'se_02': 0, 'kubi': 0, 'atama': 7, 'ude_R_001': 0, 'ude_L_001': 0,
             'ude_R_002': 1, 'ude_R_003': 2, 'ude_R_004': 3, 'ude_L_002': 4, 'ude_L_003': 5, 'ude_L_004': 6,
             'ashi_R_001': 9, 'ashi_R_002': 10, 'ashi_R_003': 11, 'ashi_R_004': 11,
             'ashi_L_001': 12, 'ashi_L_002': 13, 'ashi_L_003': 14, 'ashi_L_004': 14},
    'pivot': {0: 'ashi', 8: 'ashi', 7: 'kubi', 1: 'ude_R_002', 2: 'ude_R_003', 3: 'ude_R_004', 4: 'ude_L_002',
              5: 'ude_L_003', 6: 'ude_L_004', 9: 'ashi_R_001', 10: 'ashi_R_002', 11: 'ashi_R_003', 12: 'ashi_L_001',
              13: 'ashi_L_002', 14: 'ashi_L_003'},
    'limb': {1: ('ude_R_003', 2), 2: ('ude_R_004', 3), 3: ('yubi_R_002_001', 3), 4: ('ude_L_003', 5),
             5: ('ude_L_004', 6), 6: ('yubi_L_002_001', 6), 9: ('ashi_R_002', 10), 10: ('ashi_R_003', 11),
             12: ('ashi_L_002', 13), 13: ('ashi_L_003', 14)},
    'fingers': [(hand, f, ['yubi_%s_%03d_%03d' % (side, f, k) for k in (1, 2, 3)])
                for side, hand in (('R', 3), ('L', 6)) for f in (1, 2, 3)],
    'palm': 'down', 'soft': None, 'hair': [], 'scale': 1040.0,  # per metre, from the arm and leg lengths
}
V = 'ValveBiped.Bip01_'
VALVE = {
    'bone': {'hips': 8, V + 'spine': 0, 'neckless': 0, V + 'Head1': 7,
             V + 'R_UpperArm': 1, V + 'R_Forearm': 2, V + 'R_Hand': 3, V + 'L_UpperArm': 4, V + 'L_Forearm': 5,
             V + 'L_Hand': 6, V + 'R_Thigh': 9, 'R_Thigh_twist': 9, V + 'R_Calf': 10, V + 'R_Foot': 11,
             V + 'L_Thigh': 12, 'L_Thigh_twist': 12, V + 'L_Calf': 13, V + 'L_Foot': 14},
    'pivot': {0: 'hips', 8: 'hips', 7: V + 'Neck1', 1: V + 'R_UpperArm', 2: V + 'R_Forearm', 3: V + 'R_Hand',
              4: V + 'L_UpperArm', 5: V + 'L_Forearm', 6: V + 'L_Hand', 9: V + 'R_Thigh', 10: V + 'R_Calf',
              11: V + 'R_Foot', 12: V + 'L_Thigh', 13: V + 'L_Calf', 14: V + 'L_Foot'},
    'limb': {1: (V + 'R_Forearm', 2), 2: (V + 'R_Hand', 3), 3: (V + 'R_Finger2', 3), 4: (V + 'L_Forearm', 5),
             5: (V + 'L_Hand', 6), 6: (V + 'L_Finger2', 6), 9: (V + 'R_Calf', 10), 10: (V + 'R_Foot', 11),
             12: (V + 'L_Calf', 13), 13: (V + 'L_Foot', 14)},
    'fingers': [(hand, min(f + 1, 3), [V + '%s_Finger%d%s' % (side, f, k) for k in ('', '1', '2')])
                for side, hand in (('R', 3), ('L', 6)) for f in range(5)],
    'palm': 'joints', 'soft': (['chest_l1', 'chest_l2'], ['chest_r1', 'chest_r2']),
    'hair': [['ponytail_%d_1.%s' % (k, side) for k in range(15)] for side in ('L', 'R')], 'scale': None,
    'palmref': {3: (V + 'R_Finger1', V + 'R_Finger4'), 6: (V + 'L_Finger1', V + 'L_Finger4')},
    'upright': {'rarm': V + 'R_UpperArm', 'larm': V + 'L_UpperArm', 'neck': V + 'Neck1', 'hips': 'hips',
                'rthigh': V + 'R_Thigh', 'lthigh': V + 'L_Thigh', 'head': V + 'Head1', 'reye': 'R_eye', 'leye': 'L_eye'},
}
CAREN['name'], VALVE['name'] = 'caren', 'valve'


# Step 111: three more rigs, from tools/model_prep.py's GLBs. Their weighted bones are all listed (a
# bone not listed goes with the nearest one that is, see mapped()).
def humanoid(name, b, pivot, fingers, soft, upright, palmref):
    """A rig table from per-side names. b(side, part) names a bone; parts: shoulder, arm, arm2, fore,
    fore2, hand, thigh, thigh2, shin, shin2, foot, toe; fingers: (group, three names) per side."""
    bone = dict(pivot['extra'])
    limb = {}
    piv = {0: pivot['hips'], 8: pivot['hips'], 7: pivot['neck']}
    for s, (ua, fa, hd, th, sh, ft) in (('R', (1, 2, 3, 9, 10, 11)), ('L', (4, 5, 6, 12, 13, 14))):
        for part, g in (('shoulder', 0), ('arm', ua), ('arm2', ua), ('fore', fa), ('fore2', fa), ('hand', hd),
                        ('thigh', th), ('thigh2', th), ('shin', sh), ('shin2', sh), ('foot', ft), ('toe', ft)):
            n = b(s, part)
            if n:
                bone[n] = g
        for k, part in ((ua, 'arm'), (fa, 'fore'), (hd, 'hand'), (th, 'thigh'), (sh, 'shin'), (ft, 'foot')):
            piv[k] = b(s, part)
        limb[ua] = (b(s, 'fore'), fa)
        limb[fa] = (b(s, 'hand'), hd)
        limb[hd] = (fingers(s)[2][1][0] if len(fingers(s)) > 2 else fingers(s)[-1][1][0], hd)  # the middle finger
        limb[th] = (b(s, 'shin'), sh)
        limb[sh] = (b(s, 'foot'), ft)
    fl = [(hd, g, names) for s, hd in (('R', 3), ('L', 6)) for g, names in fingers(s)]
    return {'name': name, 'fit': True, 'bone': bone, 'pivot': piv, 'limb': limb, 'fingers': fl, 'palm': 'joints', 'soft': soft,
            'hair': [], 'scale': None, 'upright': upright, 'palmref': palmref}


_RIGIFY_PART = {'shoulder': 'DEF-shoulder.%s', 'arm': 'DEF-upper_arm.%s', 'arm2': 'DEF-upper_arm.%s.001',
                'fore': 'DEF-forearm.%s', 'fore2': 'DEF-forearm.%s.001', 'hand': 'DEF-hand.%s', 'thigh': 'DEF-thigh.%s',
                'thigh2': 'DEF-thigh.%s.001', 'shin': 'DEF-shin.%s', 'shin2': 'DEF-shin.%s.001', 'foot': 'DEF-foot.%s',
                'toe': 'DEF-toe.%s'}
RIGIFY = humanoid(
    'rigify', lambda s, p: _RIGIFY_PART[p] % s,
    {'hips': 'DEF-spine', 'neck': 'DEF-spine.004',
     'extra': dict([('DEF-spine', 8), ('DEF-pelvis.L', 8), ('DEF-pelvis.R', 8), ('DEF-spine.006', 7),
                    ('DEF-breast.L', 0), ('DEF-breast.R', 0)] +
                   [('DEF-spine.%03d' % k, 0) for k in range(1, 6)] +
                   [('DEF-palm.%02d.%s' % (k, s), 3 if s == 'R' else 6) for k in (1, 2, 3, 4) for s in 'RL'])},
    lambda s: [(1, ['DEF-thumb.%02d.%s' % (k, s) for k in (1, 2, 3)])] +
              [(2 if f == 'index' else 3, ['DEF-f_%s.%02d.%s' % (f, k, s) for k in (1, 2, 3)])
               for f in ('index', 'middle', 'ring', 'pinky')],
    (['DEF-breast.L'], ['DEF-breast.R']),
    {'rarm': 'DEF-upper_arm.R', 'larm': 'DEF-upper_arm.L', 'neck': 'DEF-spine.004', 'hips': 'DEF-spine',
     'rthigh': 'DEF-thigh.R', 'lthigh': 'DEF-thigh.L', 'head': 'DEF-spine.006', 'hipsup': 'DEF-spine.001'},
    {3: ('DEF-f_index.01.R', 'DEF-f_pinky.01.R'), 6: ('DEF-f_index.01.L', 'DEF-f_pinky.01.L')})


def mixamo(p):
    side = {'R': 'Right', 'L': 'Left'}
    part = {'shoulder': 'Shoulder', 'arm': 'Arm', 'fore': 'ForeArm', 'hand': 'Hand', 'thigh': 'UpLeg', 'shin': 'Leg',
            'foot': 'Foot', 'toe': 'ToeBase'}
    return humanoid(
        'mixamo', lambda s, q: p + side[s] + part[q] if q in part else None,
        {'hips': p + 'Hips', 'neck': p + 'Neck',
         'extra': dict([(p + 'Hips', 8), (p + 'Spine', 0), (p + 'Spine1', 0), (p + 'Spine2', 0), (p + 'Neck', 0),
                        (p + 'Head', 7), (p + 'HeadTop_End', 7), (p + 'LeftToe_End', 14), (p + 'RightToe_End', 11)])},
        lambda s: [(1 if f == 'Thumb' else (2 if f == 'Index' else 3), [p + side[s] + 'Hand%s%d' % (f, k) for k in (1, 2, 3)])
                   for f in ('Thumb', 'Index', 'Middle', 'Ring', 'Pinky')],
        None,
        {'rarm': p + 'RightArm', 'larm': p + 'LeftArm', 'neck': p + 'Neck', 'hips': p + 'Hips',
         'rthigh': p + 'RightUpLeg', 'lthigh': p + 'LeftUpLeg', 'head': p + 'Head', 'hipsup': p + 'Spine'},
        {3: (p + 'RightHandIndex1', p + 'RightHandPinky1'), 6: (p + 'LeftHandIndex1', p + 'LeftHandPinky1')})


_PLAIN_PART = {'shoulder': 'Shoulder.%s', 'arm': 'Arm.%s', 'fore': 'ForeArm.%s', 'hand': 'Hand.%s', 'thigh': 'UpLeg.%s',
               'shin': 'Leg.%s', 'foot': 'Foot.%s', 'toe': 'ToeBase.%s'}
PLAIN = humanoid(
    'plain', lambda s, q: _PLAIN_PART[q] % s if q in _PLAIN_PART else None,
    {'hips': 'Hips', 'neck': 'Neck',
     'extra': {'Root': 8, 'Hips': 8, 'Spine.001': 0, 'Spine1': 0, 'Spine2': 0, 'Neck': 0, 'Head': 7}},
    lambda s: [(1 if f == 'Thumb' else (2 if f == 'Index' else 3), ['Hand%s%d.%s' % (f, k, s) for k in (1, 2, 3)])
               for f in ('Thumb', 'Index', 'Middle', 'Ring', 'Pinky')],
    None,
    {'rarm': 'Arm.R', 'larm': 'Arm.L', 'neck': 'Neck', 'hips': 'Hips', 'rthigh': 'UpLeg.R', 'lthigh': 'UpLeg.L',
     'hipsup': 'Spine.001',
     'head': 'Head'},
    {3: ('HandIndex1.R', 'HandPinky1.R'), 6: ('HandIndex1.L', 'HandPinky1.L')})

# Maya joints (L_ / R_ prefixes: hip_jnt, L_shldr_jnt, L_knee, L_ball ...): the Grace Ashcroft and Samus
# models, read from FBX 6.1 by fbx6_scene.py. One joint drives the four fingers (mid), one the thumb.
_MAYA_PART = {'shoulder': '%s_clavic_jnt', 'arm': '%s_shldr_jnt', 'fore': '%s_elbow_jnt', 'hand': '%s_wrist_jnt',
              'thigh': '%s_hip', 'shin': '%s_knee', 'foot': '%s_ankle', 'toe': '%s_ball'}
MAYA = humanoid(
    'maya', lambda s, q: _MAYA_PART[q] % s if q in _MAYA_PART else None,
    {'hips': 'hip_jnt', 'neck': 'neck_jnt_02',
     'extra': {'root': 8, 'hip_jnt': 8, 'spine_jnt_01': 0, 'spine_jnt_02': 0, 'spine_jnt_03': 0, 'neck_jnt_02': 0,
               'neck_jnt_01': 0, 'head_jnt': 7}},
    lambda s: [(1, ['%s_thumb_jnt1' % s]), (3, ['%s_mid_jnt_001' % s])],
    None,
    {'rarm': 'R_shldr_jnt', 'larm': 'L_shldr_jnt', 'neck': 'neck_jnt_02', 'hips': 'hip_jnt', 'rthigh': 'R_hip',
     'lthigh': 'L_hip', 'hipsup': 'spine_jnt_02', 'head': 'head_jnt'},
    None)
MAYA['palm'] = 'down'

# Daz Genesis 8 (exported from Daz Studio as FBX): bend and twist bones on the arms and thighs, two abdomen,
# two chest and two neck bones, pectorals (the breasts' soft joints), eyes. Face bones, toes and carpals
# fall to their parents (head, foot, hand) through mapped().
_DAZ_PART = {'shoulder': '%sCollar', 'arm': '%sShldrBend', 'arm2': '%sShldrTwist', 'fore': '%sForearmBend',
             'fore2': '%sForearmTwist', 'hand': '%sHand', 'thigh': '%sThighBend', 'thigh2': '%sThighTwist',
             'shin': '%sShin', 'foot': '%sFoot', 'toe': '%sToe'}
DAZ = humanoid(
    'daz', lambda s, q: _DAZ_PART[q] % s.lower() if q in _DAZ_PART else None,
    {'hips': 'hip', 'neck': 'neckLower',
     'extra': {'hip': 8, 'pelvis': 8, 'abdomenLower': 0, 'abdomenUpper': 0, 'chestLower': 0, 'chestUpper': 0,
               'neckLower': 0, 'neckUpper': 0, 'head': 7, 'lPectoral': 0, 'rPectoral': 0}},
    lambda s: [(1 if f == 'Thumb' else (2 if f == 'Index' else 3), ['%s%s%d' % (s.lower(), f, k) for k in (1, 2, 3)])
               for f in ('Thumb', 'Index', 'Mid', 'Ring', 'Pinky')],
    (['lPectoral'], ['rPectoral']),
    {'rarm': 'rShldrBend', 'larm': 'lShldrBend', 'neck': 'neckLower', 'hips': 'hip', 'rthigh': 'rThighBend',
     'lthigh': 'lThighBend', 'hipsup': 'abdomenLower', 'head': 'head', 'reye': 'rEye', 'leye': 'lEye'},
    {3: ('rIndex1', 'rPinky1'), 6: ('lIndex1', 'lPinky1')})

_flags = [a for a in sys.argv[1:] if a.startswith('--')]
_pos = [a for a in sys.argv[1:] if not a.startswith('--')]
STAND_BY_SHOULDERS = '--stand-by-shoulders' in _flags
ARMS_TO_SOCKETS = '--arms-to-sockets' in _flags
ARMS_OUT = next((float(a.split('=', 1)[1]) for a in _flags if a.startswith('--arms-out=')), 0.0)
TORSO_SCALE = next((float(a.split('=', 1)[1]) for a in _flags if a.startswith('--torso-scale=')), 1.0)
NECK_DROP = next((float(a.split('=', 1)[1]) for a in _flags if a.startswith('--neck-drop=')), 0.0)
HIPS_UPRIGHT = next((float(a.split('=', 1)[1]) for a in _flags if a.startswith('--hips-upright=')), 1.0)
EYE_JOINTS = '--eye-joints' in _flags  # step 148: the eyes as joints of their own (group 5), turned by the mod
HEAD_SCALE = next((float(a.split('=', 1)[1]) for a in _flags if a.startswith('--head-scale=')), 1.0)
path, out = _pos[0:2]
preview = _pos[2] if len(_pos) > 2 else None
raw = open(path, 'rb').read()
jlen = struct.unpack_from('<I', raw, 12)[0]
G = json.loads(raw[20:20 + jlen])
blob = raw[20 + jlen + 8:]
N = G['nodes']
parent = {c: i for i, nd in enumerate(N) for c in nd.get('children', [])}
SIZE = {5120: ('b', 1), 5121: ('B', 1), 5122: ('h', 2), 5123: ('H', 2), 5125: ('I', 4), 5126: ('f', 4)}
COUNT = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}


def accessor(i):
    a = G['accessors'][i]
    v = G['bufferViews'][a['bufferView']]
    fmt, size = SIZE[a['componentType']]
    n = COUNT[a['type']]
    off = v.get('byteOffset', 0) + a.get('byteOffset', 0)
    stride = v.get('byteStride', size * n)
    return [struct.unpack_from('<%d%s' % (n, fmt), blob, off + k * stride) for k in range(a['count'])]


def mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def inv(m):
    # Rigid plus scale: the 3x3's inverse by cofactors.
    a = m
    c = [[a[1][1] * a[2][2] - a[1][2] * a[2][1], a[0][2] * a[2][1] - a[0][1] * a[2][2], a[0][1] * a[1][2] - a[0][2] * a[1][1]],
         [a[1][2] * a[2][0] - a[1][0] * a[2][2], a[0][0] * a[2][2] - a[0][2] * a[2][0], a[0][2] * a[1][0] - a[0][0] * a[1][2]],
         [a[1][0] * a[2][1] - a[1][1] * a[2][0], a[0][1] * a[2][0] - a[0][0] * a[2][1], a[0][0] * a[1][1] - a[0][1] * a[1][0]]]
    d = a[0][0] * c[0][0] + a[0][1] * c[1][0] + a[0][2] * c[2][0]
    r = [[c[i][j] / d for j in range(3)] for i in range(3)]
    t = [-sum(r[i][j] * a[j][3] for j in range(3)) for i in range(3)]
    return [r[i] + [t[i]] for i in range(3)] + [[0, 0, 0, 1]]


def xform(m, p, w=1.0):
    return [m[i][0] * p[0] + m[i][1] * p[1] + m[i][2] * p[2] + m[i][3] * w for i in range(3)]


def local(nd):
    x, y, z, w = nd.get('rotation', [0, 0, 0, 1])
    s = nd.get('scale', [1, 1, 1])
    t = nd.get('translation', [0, 0, 0])
    r = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
         [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
         [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[r[i][j] * s[j] for j in range(3)] + [t[i]] for i in range(3)] + [[0, 0, 0, 1]]


def world(i):
    m = local(N[i])
    return mul(world(parent[i]), m) if i in parent else m


# Bind matrices by joint name.
bind = {}
for skin in G['skins']:
    ibm = accessor(skin['inverseBindMatrices'])
    for k, j in enumerate(skin['joints']):
        m = ibm[k]
        bind[j] = inv([[m[c * 4 + r] for c in range(4)] for r in range(4)])
byName = {N[j]['name']: j for j in bind}
if V + 'Head1' in byName:
    RIG = VALVE
elif 'DEF-spine.006' in byName:
    RIG = RIGIFY
elif any(n.endswith(':Hips') for n in byName):
    RIG = mixamo(next(n for n in byName if n.endswith(':Hips'))[:-4])
elif 'UpLeg.L' in byName and 'Hand.R' in byName:
    RIG = PLAIN
elif 'hip_jnt' in byName and 'L_shldr_jnt' in byName:
    RIG = MAYA
    # A hair chain under the head (Samus's ponytail: hair_jnt_...), root to tip, swung by the mod.
    _kids = {}
    for j in bind:
        for c in N[j].get('children', []):
            _kids.setdefault(N[j]['name'], []).append(N[c]['name'])
    _chain, _at = [], 'head_jnt'
    while True:
        nxt = [c for c in _kids.get(_at, []) if c.lower().startswith('hair') and c in byName]
        if not nxt:
            break
        _at = nxt[0]
        _chain.append(_at)
    if len(_chain) >= 3:
        RIG['hair'] = [_chain]
        print('hair chain:', _chain)
elif 'hip' in byName and 'lShldrBend' in byName:
    RIG = DAZ
else:
    RIG = CAREN
# What this model has of its rig: fingers it lacks are dropped (the PSX model has the index only), a
# hand's limb falls back to the first finger it has, soft joints it lacks leave the breasts to shape.
RIG['fingers'] = [(h, g, names) for h, g, names in RIG['fingers'] if all(n in byName for n in names)]
for hand in (3, 6):
    to, kid = RIG['limb'][hand]
    if to not in byName:
        have = [names[0] for h, g, names in RIG['fingers'] if h == hand and g != 1]
        if have:
            RIG['limb'][hand] = (have[0], kid)
        else:
            del RIG['limb'][hand]
if RIG['soft'] and not all(n in byName for side in RIG['soft'] for n in side):
    RIG['soft'] = None
if RIG.get('palmref') and not all(n in byName for pair in RIG['palmref'].values() for n in pair):
    RIG['palm'] = 'down'
BONE, PIVOT, LIMB = RIG['bone'], RIG['pivot'], RIG['limb']


def raw(name):
    return [bind[byName[name]][i][3] for i in range(3)]


def dist(a, b):
    return sum((a[i] - b[i]) ** 2 for i in range(3)) ** 0.5


SCALE = RIG['scale']
if SCALE is None:
    # Thigh to ankle as long as the game's.
    leg = (sum(OFFSET[k][i] ** 2 for i in range(3)) ** 0.5 for k in (10, 11))
    SCALE = sum(leg) / (dist(raw(PIVOT[9]), raw(PIVOT[10])) + dist(raw(PIVOT[10]), raw(PIVOT[11])))
print('rig %s, scale %.1f, %d fingers, soft %s' % (RIG['name'], SCALE, len(RIG['fingers']),
                                                    'joints' if RIG['soft'] else 'by shape'))


def rest(p):
    """Model bind space to the game's rest space."""
    return [-p[0] * SCALE, -p[1] * SCALE, p[2] * SCALE]


def restDir(n):
    return [-n[0], -n[1], n[2]]


def pos(name):
    return rest([bind[byName[name]][i][3] for i in range(3)])


def sub(a, b):
    return [a[i] - b[i] for i in range(3)]


def dot(a, b):
    return sum(a[i] * b[i] for i in range(3))


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def unit(a):
    n = dot(a, a) ** 0.5
    return [x / n for x in a]


def between(a, b):
    a, b = unit(a), unit(b)
    v = cross(a, b)
    c = dot(a, b)
    k = 1.0 / (1.0 + c)
    return [[v[0] * v[0] * k + c, v[0] * v[1] * k - v[2], v[0] * v[2] * k + v[1]],
            [v[1] * v[0] * k + v[2], v[1] * v[1] * k + c, v[1] * v[2] * k - v[0]],
            [v[2] * v[0] * k - v[1], v[2] * v[1] * k + v[0], v[2] * v[2] * k + c]]


IDENT = [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
def frame(across, up):
    """Rows: a rotation taking across onto +x and up (made square to it) onto the x = 0 plane's
    own direction; the frame's axes as rows."""
    x = unit(across)
    y = unit(sub(up, [x[i] * dot(up, x) for i in range(3)]))
    return [x, y, cross(x, y)]


def turn(fromFrame, toFrame):
    """The rotation taking one frame onto the other (both as rows): to^T from."""
    return [[sum(toFrame[k][r] * fromFrame[k][c] for k in range(3)) for c in range(3)] for r in range(3)]


def apply3(m, v):
    return [sum(m[r][c] * v[c] for c in range(3)) for r in range(3)]


def mul3(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(3)) for c in range(3)] for r in range(3)]


# A rig standing in a stance of its own (Valve: spine leaning 6 degrees aside and 6 forward, hips
# turned and tilted) is stood up: the chest by its shoulders and its spine, the hips by its thighs,
# the head by its eyes, each onto the game's (capture 2678).
UPRIGHT = {}
U = RIG.get('upright')
if U:
    chestM = frame(sub(pos(U['rarm']), pos(U['larm'])), sub(pos(U['neck']), pos(U['hips'])))
    chestG = frame(sub(OFFSET[1], OFFSET[4]), OFFSET[7])
    if STAND_BY_SHOULDERS and RIG.get('fit'):
        # The waist as the fit below places it (from the thighs), and the shoulders' middle from it.
        _p8 = [(pos(PIVOT[9])[i] + pos(PIVOT[12])[i]) / 2 - (OFFSET[9][i] + OFFSET[12][i]) / 2 for i in range(3)]
        _p0 = [_p8[i] - OFFSET[8][i] for i in range(3)]
        _sm = [(pos(U['rarm'])[i] + pos(U['larm'])[i]) / 2 for i in range(3)]
        chestM = frame(sub(pos(U['rarm']), pos(U['larm'])), sub(_sm, _p0))
        chestG = frame(sub(OFFSET[1], OFFSET[4]), [(OFFSET[1][i] + OFFSET[4][i]) / 2 for i in range(3)])
        print('chest stood up by its shoulders')
    UPRIGHT[0] = turn(chestM, chestG)
    mid = [(pos(U['rthigh'])[i] + pos(U['lthigh'])[i]) / 2 for i in range(3)]
    hipsG = frame(sub(OFFSET[9], OFFSET[12]), [-(OFFSET[9][i] + OFFSET[12][i]) / 2 for i in range(3)])
    # Up from between the thighs to the hips; Rigify's hip joint sits below its thighs, so the new
    # rigs measure up to the first spine joint instead.
    UPRIGHT[8] = turn(frame(sub(pos(U['rthigh']), pos(U['lthigh'])), sub(pos(U.get('hipsup', U['hips'])), mid)), hipsG)
    if HIPS_UPRIGHT != 1.0:
        # Only part of the hips' stand-up turn: the same axis, the angle times K (the sci-fi warrior's seat
        # jutted out when tipped the full 7.8 degrees).
        m = UPRIGHT[8]
        ang = math.acos(max(-1.0, min(1.0, (m[0][0] + m[1][1] + m[2][2] - 1) / 2)))
        if ang > 1e-6:
            ax = unit([m[2][1] - m[1][2], m[0][2] - m[2][0], m[1][0] - m[0][1]])
            a2 = ang * HIPS_UPRIGHT
            c, s_, t = math.cos(a2), math.sin(a2), 1 - math.cos(a2)
            x, y, z = ax
            UPRIGHT[8] = [[t * x * x + c, t * x * y - s_ * z, t * x * z + s_ * y],
                          [t * x * y + s_ * z, t * y * y + c, t * y * z - s_ * x],
                          [t * x * z - s_ * y, t * y * z + s_ * x, t * z * z + c]]
    # The head keeps its nod against the chest, not its roll or turn (by its eyes, where it has them).
    if U.get('reye') in byName and U.get('leye') in byName:
        up = apply3(UPRIGHT[0], sub(pos(U['head']), pos(U['neck'])))
        UPRIGHT[7] = turn(frame(sub(pos(U['reye']), pos(U['leye'])), sub(pos(U['head']), pos(U['neck']))),
                          frame([1.0, 0.0, 0.0], [0.0, up[1], up[2]]))
    for b, m in UPRIGHT.items():
        print('upright bone %d: %.1f degrees' % (b, math.degrees(math.acos(max(-1.0, min(1.0, (m[0][0] + m[1][1] + m[2][2] - 1) / 2))))))

joints = []
for b in range(15):
    C = UPRIGHT.get(b, IDENT)
    if b in LIMB:
        to, kid = LIMB[b]
        C = between(sub(pos(to), pos(PIVOT[b])), OFFSET[kid])
    pivot = pos(PIVOT[b])
    if b == 7:
        # The head turns at the game's neck, but sits where the model has it over the
        # chest: at the model's own neck it came out 3 cm low (burst 3436). Stood up, the model's
        # head joint stays where the chest puts it.
        if 7 in UPRIGHT:
            h, c0 = pos(U['head']), UPRIGHT[0]
            at = sub(apply3(c0, sub(h, pos(PIVOT[0]))), OFFSET[7])  # from the game's neck
            back = apply3([list(r) for r in zip(*C)], at)
            pivot = sub(h, back)
        else:
            pivot = [pos(PIVOT[8])[i] + OFFSET[7][i] for i in range(3)]
    joints.append({'parent': -1, 'bone': b, 'group': 0, 'pivot': pivot, 'c': C, 'axis': [1, 0, 0], 'curl': 0.0})

# Fitted to Regina's skeleton (step 112; not for the first two rigs, fitted by hand and seen right in the
# game). The game's chest and hips joints sit at her waist, 198 units above her hip joints; these rigs'
# hip joint is at the hip joints, so the whole upper body rode 198 units high: tall, the neck long, the arms
# hung from the game's shoulders below her own (captures 584-1531). The waist is now placed from the
# thighs as the game has it. Then each part is scaled about its joint so its length is the game bone's:
# torso to the shoulders' middle, upper arm, forearm, thigh, shin; the head with the torso (its pivot so
# the head joint stays where the torso puts it), the hands with the forearms, the feet with the shins; the
# hips keep the legs' scale. Into the joint's matrix, which the mod applies as it is (normals are made unit
# length again when lit).
if RIG.get('fit'):
    def mid2(a, b):
        return [(a[i] + b[i]) / 2 for i in range(3)]

    def length(v):
        return dot(v, v) ** 0.5

    P8 = sub(mid2(pos(PIVOT[9]), pos(PIVOT[12])), mid2(OFFSET[9], OFFSET[12]))
    P0 = sub(P8, OFFSET[8])
    joints[8]['pivot'], joints[0]['pivot'] = P8, P0
    chestModel = length(sub(mid2(pos(PIVOT[1]), pos(PIVOT[4])), P0))
    chestGame = length(mid2(OFFSET[1], OFFSET[4]))
    fit = {0: chestGame / chestModel}
    for up, fore, hand, thigh, shin, foot in ((1, 2, 3, 9, 10, 11), (4, 5, 6, 12, 13, 14)):
        fit[up] = length(OFFSET[fore]) / dist(pos(PIVOT[up]), pos(PIVOT[fore]))
        fit[fore] = length(OFFSET[hand]) / dist(pos(PIVOT[fore]), pos(PIVOT[hand]))
        fit[hand] = fit[fore]
        fit[thigh] = length(OFFSET[shin]) / dist(pos(PIVOT[thigh]), pos(PIVOT[shin]))
        fit[shin] = length(OFFSET[foot]) / dist(pos(PIVOT[shin]), pos(PIVOT[foot]))
        fit[foot] = fit[shin]
    fit[0] *= TORSO_SCALE  # --torso-scale: a shorter torso (and the head it carries) than the game's own
    fit[7], fit[8] = fit[0], 1.0
    for b in fit:
        fit[b] = min(1.6, max(0.6, fit[b]))
        joints[b]['c'] = [[x * fit[b] for x in row] for row in joints[b]['c']]
    # The head joint h lands where the torso puts it: chest(h) = game head + fit (h - pivot).
    h, R0 = pos(U['head']), UPRIGHT.get(0, IDENT)
    at = sub(apply3(R0, sub(h, P0)), [OFFSET[7][i] / fit[0] for i in range(3)])
    joints[7]['pivot'] = sub(h, at)
    if HEAD_SCALE != 1.0:
        joints[7]['c'] = [[x * HEAD_SCALE for x in row] for row in joints[7]['c']]
        print('head scaled %.2f' % HEAD_SCALE)
    if NECK_DROP:
        # The head set NECK_DROP game units lower on the neck: rest(v) = REST + c (v - pivot), so the pivot
        # moves by c^-1 of the drop (+y is down).
        c7 = joints[7]['c']
        k7 = sum(c7[0][i] ** 2 for i in range(3)) ** 0.5
        back = apply3([list(r) for r in zip(*c7)], [0.0, NECK_DROP, 0.0])
        joints[7]['pivot'] = sub(joints[7]['pivot'], [x / (k7 * k7) for x in back])
        print('head lowered %d units on the neck' % NECK_DROP)
    if TORSO_SCALE != 1.0:
        print('torso scaled %.2f' % TORSO_SCALE)
    print('fit to the game: torso %.2f, upper arms %.2f %.2f, forearms %.2f %.2f, thighs %.2f %.2f, shins %.2f %.2f' % (
        fit[0], fit[1], fit[4], fit[2], fit[5], fit[9], fit[12], fit[10], fit[13]))
    # Where the torso puts each shoulder joint against where the game hangs the arm (game units, +x her
    # right, +y down, +z forward): a gap shows as the arm sitting off its socket.
    for up, side in ((1, 'right'), (4, 'left')):
        sock = [x * fit[0] for x in apply3(R0, sub(pos(PIVOT[up]), P0))]
        print('shoulder %s: torso socket %s, game %s, off by %s' % (
            side, [round(x) for x in sock], [round(x) for x in OFFSET[up]], [round(sock[i] - OFFSET[up][i]) for i in range(3)]))
        if ARMS_TO_SOCKETS:
            # The arm's root onto the socket (across, down and back: front-back too since her arms sat 3 cm
            # ahead of her torso, capture 3279), its elbow onto the game's: rest(v) = REST + c (v - pivot).
            fore = up + 1
            d = [sock[i] - OFFSET[up][i] for i in range(3)]
            # Further out by --arms-out (game units): the shoulder cap stands past the frame (user, capture 853).
            d[0] += ARMS_OUT if OFFSET[up][0] > 0 else -ARMS_OUT
            root, elb = pos(PIVOT[up]), pos(PIVOT[fore])
            tgt = sub(OFFSET[fore], d)
            k = min(1.6, max(0.6, length(tgt) / dist(root, elb)))
            C = between(sub(elb, root), tgt)
            joints[up]['c'] = [[x * k for x in row] for row in C]
            back = apply3([list(r) for r in zip(*C)], d)
            joints[up]['pivot'] = sub(root, [x / k for x in back])
            fit[up] = k
            print('arm %s to its socket: root %+d across, %+d down, %+d forward, upper arm fit %.2f' % (
                side, round(d[0]), round(d[1]), round(d[2]), k))
index = {}


def palm(hand):
    """The palm's normal and the way to the little finger, rest space."""
    if RIG['palm'] == 'down':
        # In the model's bind pose the palm faces down (+y), the little finger at rest -z.
        return [0.0, 1.0, 0.0], [0.0, 0.0, -1.0]
    side = 'R' if hand == 3 else 'L'
    wrist, first, little = pos(PIVOT[hand]), pos(RIG['palmref'][hand][0]), pos(RIG['palmref'][hand][1])
    across = unit(sub(little, first))
    n = unit(cross(sub(first, wrist), sub(little, wrist)))
    # In a T or A pose the palm faces down or in, toward her middle (the fingers' rest bend is
    # too slight to tell).
    if dot(n, [-1.0 if wrist[0] > 0 else 1.0, 1.0, 0.0]) < 0:
        n = [-x for x in n]
    print('palm %s: normal %s' % (side, [round(x, 2) for x in n]))
    return n, across


palms = {3: palm(3), 6: palm(6)}
for hand, f, names in RIG['fingers']:
    prev = hand
    d = None
    n, across = palms[hand]
    for k, nm in enumerate(names):
        if k < 2 and k + 1 < len(names):
            d = unit(sub(pos(names[k + 1]), pos(nm)))
        elif d is None:
            d = unit(sub(pos(nm), pos(PIVOT[hand])))  # a one-joint finger (Maya rigs): from the wrist
        # A thumb folds across the palm, toward the little finger, more than into it; the
        # fingers close into the palm (burst 1864).
        into = unit([0.35 * n[i] + 0.94 * across[i] for i in range(3)]) if f == 1 else n
        axis = unit(cross(d, into))
        joints.append({'parent': prev, 'bone': -1, 'group': f, 'pivot': pos(nm), 'c': IDENT, 'axis': axis,
                       'curl': (0.9, 1.0, 0.7)[k]})
        prev = len(joints) - 1
        index[nm] = prev
# Hair (group 4): a chain from the head, swung by the mod. Each joint's axis is its segment, pivot
# to the next joint; the chain's last joint is only the tip, its vertices on the joint before.
for chain in RIG['hair']:
    prev = 7
    for k, nm in enumerate(chain[:-1]):
        joints.append({'parent': prev, 'bone': -1, 'group': 4, 'pivot': pos(nm), 'c': IDENT,
                       'axis': sub(pos(chain[k + 1]), pos(nm)), 'curl': 0.0})
        prev = len(joints) - 1
        index[nm] = prev
    index[chain[-1]] = prev
# Eyes (group 5, --eye-joints): each eye bone a joint under the head, pivot at the eyeball's centre (the bone's
# head), so the mod can turn the eyes; without it they hang from the head as before.
if EYE_JOINTS:
    for key in ('reye', 'leye'):
        nm = (U or {}).get(key)
        if nm in byName:
            joints.append({'parent': 7, 'bone': -1, 'group': 5, 'pivot': pos(nm), 'c': IDENT, 'axis': [0.0, 0.0, 1.0],
                           'curl': 0.0})
            index[nm] = len(joints) - 1
            print('eye joint %s: pivot %s' % (nm, [round(x, 1) for x in pos(nm)]))
        else:
            print('eye joint %s: no such bone, the eyes stay on the head' % key)
assert len(joints) <= 128


def mapped(node):
    n = node
    while n is not None:
        name = N[n].get('name', '')
        if name in index:
            return index[name]
        if name in BONE:
            return BONE[name]
        n = parent.get(n)
    # Not under a listed bone (Rigify's face bones, exported without their parents): the nearest one.
    if node in bind:
        here = raw(N[node]['name'])
        near = min((nm for nm in list(BONE) + list(index) if nm in byName), key=lambda nm: dist(raw(nm), here))
        if N[node]['name'] not in UNLISTED:
            UNLISTED[N[node]['name']] = near
        return index[near] if near in index else BONE[near]
    return 0


UNLISTED = {}


def poseAncestor(node):
    n = node
    while n is not None:
        if n in bind and (N[n]['name'] in BONE or N[n]['name'] in index):
            return n
        n = parent.get(n)
    return None


verts, batches, indices = [], [], []
vmat, vsoft = [], []  # per vertex: its material's name, its soft parts' weights by joint
materials = G['materials']
order = sorted(((i, nd) for i, nd in enumerate(N) if 'mesh' in nd), key=lambda t: t[0])
softNames = RIG['soft'] or ([], [])
for i, nd in order:
    for prim in G['meshes'][nd['mesh']]['primitives']:
        a = prim['attributes']
        P, Nrm, UV = accessor(a['POSITION']), accessor(a['NORMAL']), accessor(a['TEXCOORD_0'])
        base = len(verts)
        matName = materials[prim['material']].get('name', '')
        vmat.extend([matName] * len(P))
        if 'skin' in nd:
            jl = G['skins'][nd['skin']]['joints']
            Js, Ws = accessor(a['JOINTS_0']), accessor(a['WEIGHTS_0'])
            for k in range(len(P)):
                w = {}
                sw = [0.0, 0.0]
                for q in range(4):
                    if Ws[k][q] > 0:
                        j = mapped(jl[Js[k][q]])
                        w[j] = w.get(j, 0.0) + Ws[k][q]
                        for s in (0, 1):
                            if N[jl[Js[k][q]]].get('name') in softNames[s]:
                                sw[s] += Ws[k][q]
                top = sorted(w.items(), key=lambda t: -t[1])[:4]
                t = sum(x[1] for x in top)
                total = sum(Ws[k]) or 1.0
                vsoft.append([min(1.0, x / total) for x in sw])
                verts.append((rest(P[k]), restDir(Nrm[k]), UV[k], [x[0] for x in top], [x[1] / t for x in top]))
        else:
            # A rigid part (eyes, teeth, tongue): the nearest posed joint, as the node tree
            # hung the eyes from the chest and they showed inside the neck (burst 1420).
            M = world(i)
            mid = [sum(xform(M, p)[k] for p in P) / len(P) for k in range(3)]
            cands = [n for n in bind if N[n]['name'] in BONE or N[n]['name'] in index]
            anc = min(cands, key=lambda n: sum((world(n)[k][3] - mid[k]) ** 2 for k in range(3)))
            to = mul(bind[anc], inv(world(anc)))
            j = mapped(anc)
            print('rigid part %s -> %s' % (nd.get('name'), N[anc]['name']))
            vsoft.extend([[0.0, 0.0]] * len(P))
            for k in range(len(P)):
                p = xform(to, xform(M, P[k]))
                n = xform(to, xform(M, Nrm[k], 0.0), 0.0)
                verts.append((rest(p), restDir(unit(n)), UV[k], [j], [1.0]))
        idx = accessor(prim['indices'])
        tex = materials[prim['material']].get('pbrMetallicRoughness', {}).get('baseColorTexture')
        # By image: an exporter may give each material its own texture of a shared image.
        batches.append((len(indices), len(idx), G['textures'][tex['index']]['source'] if tex else 0,
                        1 if materials[prim['material']].get('alphaMode') == 'MASK' else 0))
        indices.extend(x[0] + base for x in idx)

images = []
for img in G['images']:
    v = G['bufferViews'][img['bufferView']]
    im = Image.open(io.BytesIO(blob[v.get('byteOffset', 0):v.get('byteOffset', 0) + v['byteLength']])).convert('RGBA')
    b = bytearray(im.tobytes())
    b[0::4], b[2::4] = b[2::4], b[0::4]
    images.append((im.size, b))

# Soft parts: on each side the chest's front-most point at bust height, the centre a little
# inside it; the chest's vertices around it take its spring, fading to nothing at the radius
# and behind the centre.
SOFT_R = 110.0
soft = [[0.0, 0.0] for _ in verts]
centres = []
# The rig's soft joints only when they carry weight (Beka has Rigify's breast joints, unweighted).
byJoints = bool(RIG['soft']) and any(w[0] > 0 or w[1] > 0 for w in vsoft)
for side, sign in ((0, -1.0), (1, 1.0)) if byJoints else ():
    # The rig's own soft-part joints: their weights, the centre their vertices' middle.
    for i in range(len(verts)):
        soft[i][side] = vsoft[i][side]
    tw = sum(w[side] for w in soft) or 1.0
    centres.append([sum(verts[i][0][k] * soft[i][side] for i in range(len(verts))) / tw for k in range(3)])
for side, sign in ((0, -1.0), (1, 1.0)) if not byJoints else ():
    cand = [v[0] for v in verts if v[3][0] == 0 and -1400.0 < v[0][1] < -1180.0 and v[0][0] * sign > 20.0]
    if not cand:  # no chest at bust height (a PS1 model's rigid torso): no soft part on this side
        centres.append([0.0, 0.0, 0.0])
        continue
    tip = max(cand, key=lambda p: p[2])
    c = [tip[0], tip[1], tip[2] - SOFT_R * 0.55]
    centres.append(c)
    for i, v in enumerate(verts):
        if v[3][0] != 0:
            continue
        p = v[0]
        d = dot(sub(p, c), sub(p, c)) ** 0.5
        back = c[2] - 0.2 * SOFT_R
        if d >= SOFT_R or p[2] <= back:
            continue
        front = min(1.0, (p[2] - back) / (0.4 * SOFT_R))
        t = min(1.0, (SOFT_R - d) / (0.6 * SOFT_R))
        soft[i][side] = t * t * (3.0 - 2.0 * t) * front * v[4][0]
print('soft parts: centres %s, %d and %d vertices' % ([[round(x) for x in c] for c in centres],
                                                    sum(1 for w in soft if w[0] > 0), sum(1 for w in soft if w[1] > 0)))

# Glutes (version 4): neither rig has bones for them, so by shape, as the first rig's breasts, but
# on the model stood as the game stands it (a bind pose's turned hips would put them askew): on
# each side the back-most point of the hips and thigh between the hips and a little below the hip
# joint, the centre inside it; the hips' and that thigh's vertices around it take its spring (on
# the hips, so the centre is kept in the hips' bind space), fading to nothing at the radius and in
# front of the centre.
GLUTE_R = 130.0
REST = {}
for b in range(15):
    REST[b] = [(REST[PARENT[b]][a] if PARENT[b] >= 0 else 0.0) + OFFSET[b][a] for a in range(3)]
XR = [None] * len(joints)
for ji, j in enumerate(joints):
    if j['bone'] >= 0:
        c = j['c']
        XR[ji] = [[c[a][0], c[a][1], c[a][2], REST[j['bone']][a] - sum(c[a][k] * j['pivot'][k] for k in range(3))]
                  for a in range(3)] + [[0, 0, 0, 1]]
    else:
        XR[ji] = XR[j['parent']]
stood = [[sum(xform(XR[a], v[0])[k] * b for a, b in zip(v[3], v[4])) for k in range(3)] for v in verts]
print('height as stood: %d units from the soles to the top (the game head joint %d above them)' % (
    round(max(p[1] for p in stood) - min(p[1] for p in stood)), round(max(p[1] for p in stood) - REST[7][1])))
hipY = REST[8][1]
thighY = REST[9][1]
glute = [[0.0, 0.0] for _ in verts]
gcentres = []
for side, sign, thigh in ((0, -1.0, 12), (1, 1.0, 9)):
    def share(v):
        return sum(w for j, w in zip(v[3], v[4]) if j in (8, thigh))
    cand = [stood[i] for i, v in enumerate(verts)
            if v[3][0] in (8, thigh) and hipY < stood[i][1] < thighY + 120.0 and stood[i][0] * sign > 30.0]
    tip = min(cand, key=lambda p: p[2])
    c = [tip[0], tip[1], tip[2] + GLUTE_R * 0.55]
    gcentres.append(xform(inv(XR[8]), c))
    for i, v in enumerate(verts):
        p = stood[i]
        d = dot(sub(p, c), sub(p, c)) ** 0.5
        front = c[2] + 0.2 * GLUTE_R
        if d >= GLUTE_R or p[2] >= front or p[0] * sign < 0.0:
            continue
        back = min(1.0, (front - p[2]) / (0.4 * GLUTE_R))
        t = min(1.0, (GLUTE_R - d) / (0.6 * GLUTE_R))
        glute[i][side] = t * t * (3.0 - 2.0 * t) * back * share(v)
    print('glute %s: stood centre %s, %d vertices' % ('left' if side == 0 else 'right', [round(x) for x in c],
                                                    sum(1 for w in glute if w[side] > 0)))

# Hair collision: spheres the swinging hair is kept out of, on the head, the chest (upper and
# lower) and the hips, from the skin's vertices on each bone: the middle, and the width across.
spheres = []
if RIG['hair']:
    skin = {'Body', 'Head', 'Neck'}
    for bone, part in ((7, None), (0, 'upper'), (0, 'lower'), (8, None)):
        ps = [v[0] for i, v in enumerate(verts) if v[3][0] == bone and vmat[i] in skin]
        if not ps:  # no materials by those names (Samus): every vertex on the bone
            ps = [v[0] for i, v in enumerate(verts) if v[3][0] == bone]
        if part:
            ys = sorted(p[1] for p in ps)
            mid = ys[len(ys) // 2]
            ps = [p for p in ps if (p[1] < mid) == (part == 'upper')]
        c = [sum(p[k] for p in ps) / len(ps) for k in range(3)]
        across = sorted(((p[0] - c[0]) ** 2 + (p[2] - c[2]) ** 2) ** 0.5 for p in ps)
        r = across[int(len(across) * 0.75)]
        spheres.append((bone, c, r))
        print('hair sphere: bone %d %s centre %s radius %.0f' % (bone, part or '', [round(x) for x in c], r))

assert len(verts) < 65536
with open(out, 'wb') as f:
    f.write(b'DCBM' + struct.pack('<6I', 4, len(joints), len(verts), len(indices), len(batches), len(images)))
    for j in joints:
        f.write(struct.pack('<3i', j['parent'], j['bone'], j['group']))
        f.write(struct.pack('<3f', *j['pivot']))
        for r in j['c']:
            f.write(struct.pack('<3f', *r))
        f.write(struct.pack('<3f', *j['axis']))
        f.write(struct.pack('<f', j['curl']))
    for p, n, uv, ji, w in verts:
        ji = ji + [0] * (4 - len(ji))
        w = w + [0.0] * (4 - len(w))
        f.write(struct.pack('<3f3f2f4B4f', *p, *n, *uv, *ji, *w))
    for b in batches:
        f.write(struct.pack('<4I', *b))
    f.write(struct.pack('<%dH' % len(indices), *indices))
    for (w, h), b in images:
        f.write(struct.pack('<II', w, h))
        f.write(b)
    f.write(b'SOFT' + struct.pack('<7f', *centres[0], *centres[1], SOFT_R))
    for w in soft:
        f.write(struct.pack('<2f', *w))
    f.write(b'HAIR' + struct.pack('<I', len(spheres)))
    for bone, c, r in spheres:
        f.write(struct.pack('<i4f', bone, *c, r))
    f.write(b'GLUT' + struct.pack('<7f', *gcentres[0], *gcentres[1], GLUTE_R))
    for w in glute:
        f.write(struct.pack('<2f', *w))
print('%d joints, %d vertices, %d triangles, %d batches, textures %s' % (len(joints), len(verts), len(indices) // 3, len(batches),
                                                                      [s for s, _ in images]))

if preview:
    # The rest pose as the game would pose it, front and side, and a closed hand.
    T = {}
    for b in range(15):
        o = OFFSET[b]
        p = T[PARENT[b]] if PARENT[b] >= 0 else [0, 0, 0]
        T[b] = [p[i] + o[i] for i in range(3)]
    X = {}
    for ji, j in enumerate(joints):
        if j['bone'] >= 0:
            c = j['c']
            r = [[c[a][0], c[a][1], c[a][2], T[j['bone']][a] - sum(c[a][k] * j['pivot'][k] for k in range(3))] for a in range(3)]
            X[ji] = r + [[0, 0, 0, 1]]
    import math
    CURL = 1.3

    def rot(axis, ang):
        x, y, z = axis
        c, s = math.cos(ang), math.sin(ang)
        t = 1 - c
        return [[t * x * x + c, t * x * y - s * z, t * x * z + s * y], [t * x * y + s * z, t * y * y + c, t * y * z - s * x],
                [t * x * z - s * y, t * y * z + s * x, t * z * z + c]]
    Xc = dict(X)
    for ji, j in enumerate(joints):
        if j['group'] == 4:
            X[ji] = Xc[ji] = X[j['parent']]
        elif j['bone'] < 0:
            R = rot(j['axis'], CURL * j['curl'])
            p = j['pivot']
            L = [R[a] + [p[a] - sum(R[a][k] * p[k] for k in range(3))] for a in range(3)] + [[0, 0, 0, 1]]
            Xc[ji] = mul(Xc[j['parent']], L)
            X[ji] = X[j['parent']]
    def pose(tbl, v):
        p, n, uv, ji, w = v
        o = [0.0, 0.0, 0.0]
        for a, b in zip(ji, w):
            q = xform(tbl[a], p)
            o = [o[i] + q[i] * b for i in range(3)]
        return o
    for side, hand in (('right', 3), ('left', 6)):
        tipNames = [names[-1] for h, f, names in RIG['fingers'] if h == hand and f != 1]
        if not tipNames:
            continue
        k = index[tipNames[0]]
        tip = max((v for v in verts if v[3][0] == k), key=lambda v: abs(v[0][1]))
        print(side, 'fingertip open', [round(x) for x in pose(X, tip)], 'closed', [round(x) for x in pose(Xc, tip)])
    pv = Image.new('RGB', (1300, 1000), (20, 20, 20))
    d = ImageDraw.Draw(pv)
    S = 0.5
    PV = [pose(X, v) for v in verts]
    for t in range(0, len(indices), 3):
        a = [PV[indices[t + k]] for k in range(3)]
        q = [(300 - p[0] * S, 980 + p[1] * S) for p in a]
        d.line(q + [q[0]], fill=(255, 200, 120))
        q = [(700 + p[2] * S, 980 + p[1] * S) for p in a]
        d.line(q + [q[0]], fill=(120, 200, 255))
    # Right hand, open and closed, large.
    rightHand = {3} | {index[nm] for h, f, names in RIG['fingers'] if h == 3 for nm in names}
    PC = [pose(Xc, v) for v in verts]
    for tbl, oy, oz in ((PV, 150, 1050), (PC, 500, 1050)):
        for t in range(0, len(indices), 3):
            ids = [indices[t + k] for k in range(3)]
            if verts[ids[0]][3][0] not in rightHand:
                continue
            hx = T[3]
            q = [(oz + (tbl[i][2] - hx[2]) * 2.2, oy - 100 + (tbl[i][1] - hx[1]) * 2.2) for i in ids]
            d.line(q + [q[0]], fill=(200, 255, 160))
    pv.save(preview)
