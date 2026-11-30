"""Reads the mod's body.bin and gun.bin for tools/grip_tool.py, and works out both hands' fingers exactly
as src/vr/body_model.cpp does (its finger names, joint order, bend / spread / twist axes). The left hand's
(side 0, the off hand) are named as the right's with "off_" in front (2026-11-09).

Shared maths (the C++ side must match, src/vr/grip_pose.cpp):
  - A finger joint's direction: towards its first child (the lowest-numbered joint whose parent it is),
    or, at a tip, away from its parent. Its spread axis: axis x direction, normalised.
  - Its rotation in the model's rest space, about its pivot: Rot(axis, bend) * Rot(spread, spread)
    * Rot(direction, twist), with Rot as body_model.cpp's Rotation().
"""
import io
import math
import struct

from PIL import Image

BONES = 15
HAND_RIGHT, HAND_LEFT = 3, 6
GROUP_HAIR = 4
CURL_ANGLE, CURL_OPEN, THUMB_SHARE = 1.3, 0.08, 0.6


def _norm(v):
    n = math.sqrt(sum(x * x for x in v))
    return [x / n for x in v] if n > 1e-9 else None


def _cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def _texture_png(w, h, bgra, max_side):
    im = Image.frombuffer('RGBA', (w, h), bytes(bgra), 'raw', 'BGRA', 0, 1)
    if max(w, h) > max_side:
        k = max_side / max(w, h)
        im = im.resize((max(1, int(w * k)), max(1, int(h * k))), Image.LANCZOS)
    out = io.BytesIO()
    im.save(out, 'PNG')
    return out.getvalue()


def read_body(path, max_tex=2048):
    raw = open(path, 'rb').read()
    magic, version, nj, nv, ni, nb, nt = struct.unpack_from('<4s6I', raw, 0)
    if magic != b'DCBM' or not 1 <= version <= 4:
        raise ValueError('not a body.bin')
    off = 28
    joints = []
    for i in range(nj):
        parent, bone, group = struct.unpack_from('<3i', raw, off)
        f = struct.unpack_from('<16f', raw, off + 12)
        joints.append({'parent': parent, 'bone': bone, 'group': group, 'pivot': list(f[0:3]),
                       'c': [list(f[3:6]), list(f[6:9]), list(f[9:12])], 'axis': list(f[12:15]), 'curl': f[15]})
        off += 76
    verts = []
    for i in range(nv):
        v = struct.unpack_from('<3f3f2f4B4f', raw, off)
        verts.append({'p': v[0:3], 'uv': v[6:8], 'j': v[8:12], 'w': v[12:16]})
        off += 52
    batches = [struct.unpack_from('<4I', raw, off + 16 * i) for i in range(nb)]
    off += 16 * nb
    indices = struct.unpack_from('<%dH' % ni, raw, off)
    off += 2 * ni
    textures = []
    for i in range(nt):
        w, h = struct.unpack_from('<II', raw, off)
        off += 8
        textures.append(_texture_png(w, h, raw[off:off + w * h * 4], max_tex))
        off += w * h * 4

    # Hand side and root bone of each joint, as Load() does.
    root, side = [], []
    for i in range(nj):
        r = i
        while joints[r]['bone'] < 0:
            r = joints[r]['parent']
        root.append(r)
        side.append(1 if r == HAND_RIGHT else (0 if r == HAND_LEFT else -1))

    # Each hand's fingers: thumb (group 1), index (2), then the others (3) in order; one chain of
    # "others" stands for all three. seg: 1 at the joint on the hand, counting outwards (not capped).
    finger, seg = [None] * nj, [0] * nj
    others = [[], []]
    for i, j in enumerate(joints):
        if j['bone'] >= 0 or not 1 <= j['group'] <= 3 or side[i] < 0:
            continue
        p = j['parent']
        if joints[p]['bone'] >= 0:
            if j['group'] == 1:
                finger[i] = 'thumb'
            elif j['group'] == 2:
                finger[i] = 'index'
            else:
                finger[i] = 'other%d' % len(others[side[i]])
                others[side[i]].append(i)
            seg[i] = 1
        elif finger[p]:
            finger[i] = finger[p]
            seg[i] = seg[p] + 1
    names = ['middle', 'ring', 'pinky']
    for i in range(nj):
        if finger[i] and finger[i].startswith('other'):
            k = int(finger[i][5:])
            finger[i] = 'others' if len(others[side[i]]) == 1 else (names[k] if k < 3 else 'pinky%d' % k)

    hand = []
    for i, j in enumerate(joints):
        if not finger[i]:
            continue
        axis = _norm(j['axis']) or [1.0, 0.0, 0.0]
        child = next((k for k in range(i + 1, nj) if joints[k]['parent'] == i), None)
        if child is not None:
            d = [joints[child]['pivot'][a] - j['pivot'][a] for a in range(3)]
        else:
            pp = joints[j['parent']]['pivot']
            d = [j['pivot'][a] - pp[a] for a in range(3)]
        d = _norm(d)
        spread = _norm(_cross(axis, d)) if d else None
        if not d or not spread:
            # Degenerate: any directions square to the bend axis.
            t = [0.0, 0.0, 1.0] if abs(axis[2]) < 0.9 else [1.0, 0.0, 0.0]
            spread = _norm(_cross(axis, t))
            d = _norm(_cross(spread, axis))
        # The game's own holding pose (stereo.cpp DrawBodyModel, controllers at rest): the amounts.
        group = j['group'] - 1
        amount = [0.7, 0.45, 1.0][group]
        bend = j['curl'] * (CURL_OPEN + CURL_ANGLE * amount) * (THUMB_SHARE if group == 0 else 1.0)
        hand.append({'joint': i, 'finger': finger[i], 'seg': seg[i], 'side': side[i], 'axis': axis, 'dir': d,
                     'spread': spread, 'default_bend': math.degrees(bend)})

    # The hands' vertices: at least half their weight on a hand or its fingers; s = which (1 right, 0 left).
    in_hand = [r == HAND_RIGHT for r in root]
    keep = {}
    out_verts = []
    for i, v in enumerate(verts):
        for s_, want in ((1, HAND_RIGHT), (0, HAND_LEFT)):
            wh = sum(w for jj, w in zip(v['j'], v['w']) if w > 0 and root[jj] == want)
            if wh >= 0.5:
                keep[i] = len(out_verts)
                out_verts.append(dict(v, s=s_))
                break
    out_batches = []
    for first, count, tex, flags in batches:
        tri = []
        for t in range(first, first + count, 3):
            a, b, c = indices[t:t + 3]
            if a in keep and b in keep and c in keep:
                tri += [keep[a], keep[b], keep[c]]
        if tri:
            out_batches.append({'texture': tex, 'alpha': bool(flags & 1), 'indices': tri})
    return {
        'joints': [{'parent': j['parent'], 'bone': j['bone'], 'pivot': j['pivot'], 'c': j['c'],
                    'in_hand': in_hand[i]} for i, j in enumerate(joints)],
        'fingers': hand,
        'verts': [{'p': list(v['p']), 'uv': list(v['uv']), 'j': list(v['j']), 'w': list(v['w']), 's': v['s']}
                  for v in out_verts],
        'batches': out_batches,
        'textures': textures,
    }


def read_gun(path, max_tex=2048):
    raw = open(path, 'rb').read()
    magic, n, w, h = struct.unpack_from('<4s3I', raw, 0)
    anchor = struct.unpack_from('<3f', raw, 16)
    if magic != b'DCGN':
        raise ValueError('not a gun.bin')
    off = 28
    tris = []
    for t in range(n):
        f = struct.unpack_from('<18f', raw, off)
        tris.append(f)
        off += 72
    tex = _texture_png(w, h, raw[off:off + w * h * 4], max_tex)
    return {'anchor': list(anchor), 'tris': [list(t) for t in tris], 'texture': tex}


if __name__ == '__main__':
    import sys
    b = read_body(sys.argv[1])
    print(len(b['verts']), 'hand vertices', sum(len(x['indices']) for x in b['batches']) // 3, 'triangles')
    for f in b['fingers']:
        print('joint %3d %-7s %d  bend %6.1f  axis %s  dir %s' % (f['joint'], f['finger'], f['seg'], f['default_bend'],
              ['%.2f' % x for x in f['axis']], ['%.2f' % x for x in f['dir']]))
