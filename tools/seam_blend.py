r"""model_prep --blend-seam MAP[:CM] (2026-11-21): soft colour fades across a texture map's UV seams.

Wherever the model's surface runs on but its UVs jump to another island of that map (a vertex with two or more
UVs), the colour each side shows is measured (a 5x5 texel patch) and, if the step is small enough to be a mismatch
rather than a feature (under 0.12 in every channel), every texel of either side within CM (default 3) of the seam,
by its place on the model, moves toward the mean of the sides there, fading to nothing at CM (smoothstep). Regina
Reimagined's upper arm: two Body-map islands met with a step of 7 green / 9 blue (2026-11-21).

Runs at the end of model_prep, on the finished map (after the atlas and the light bake), so what is measured is
what the game shows.
"""
import bpy
import numpy as np
from mathutils import kdtree


def _pixels(img):
    a = np.empty(img.size[0] * img.size[1] * 4, dtype=np.float32)
    img.pixels.foreach_get(a)
    return a.reshape(img.size[1], img.size[0], 4)


def _patch(px, uv, r=2):
    h, w = px.shape[:2]
    x = int(min(max(uv[0], 0.0), 1.0) * (w - 1) + 0.5)
    y = int(min(max(uv[1], 0.0), 1.0) * (h - 1) + 0.5)
    return px[max(0, y - r):y + r + 1, max(0, x - r):x + r + 1, :3].reshape(-1, 3).mean(axis=0)


def _map_image(mat):
    if mat and mat.node_tree:
        for n in mat.node_tree.nodes:
            if n.type == 'TEX_IMAGE' and n.image:
                return n.image
    return None


def blend(map_name, width=0.03, max_step=0.12):
    jobs = []  # (object, material index, image)
    for o in bpy.data.objects:
        if o.type != 'MESH':
            continue
        for i, m in enumerate(o.data.materials):
            if m and (m.name == map_name or m.name.startswith(map_name + '.')):
                img = _map_image(m)
                if img is not None:
                    jobs.append((o, i, img))
    if not jobs:
        print('PREP blend-seam %s: no material of that name with a texture' % map_name)
        return
    for o, mi, img in jobs:
        me = o.data
        uvd = me.uv_layers.active.data
        M = o.matrix_world
        px = _pixels(img)
        # Each vertex's distinct UVs on faces of this material.
        uvs = {}
        for p in me.polygons:
            if p.material_index != mi:
                continue
            for v, li in zip(p.vertices, p.loop_indices):
                u = uvd[li].uv
                key = (round(u[0], 4), round(u[1], 4))
                uvs.setdefault(v, {})[key] = u.copy()
        seam, corr = [], []  # seam vertex -> [(uv, correction)]
        skipped = 0
        for v, d in uvs.items():
            if len(d) < 2:
                continue
            sides = [(u, _patch(px, u)) for u in d.values()]
            cols = np.array([c for _, c in sides])
            mean = cols.mean(axis=0)
            if np.abs(cols - mean).max() > max_step / 2:
                skipped += 1
                continue
            seam.append(M @ me.vertices[v].co)
            corr.append([(u, mean - c) for u, c in sides])
        if not seam:
            print('PREP blend-seam %s on %s: no seams to blend (%d left as features)' % (img.name, o.name, skipped))
            continue
        kd = kdtree.KDTree(len(seam))
        for i, p in enumerate(seam):
            kd.insert(p, i)
        kd.balance()
        h, w = px.shape[:2]
        acc = np.zeros((h, w, 3), dtype=np.float32)
        cnt = np.zeros((h, w), dtype=np.float32)
        me.calc_loop_triangles()
        for lt in me.loop_triangles:
            if lt.material_index != mi:
                continue
            P = [M @ me.vertices[v].co for v in lt.vertices]
            if min(kd.find(p)[2] for p in P) > width:
                continue
            U = [uvd[li].uv for li in lt.loops]
            xs = [u[0] * (w - 1) for u in U]
            ys = [u[1] * (h - 1) for u in U]
            den = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
            if abs(den) < 1e-9:
                continue
            for y in range(max(0, int(min(ys)) - 1), min(h - 1, int(max(ys)) + 2) + 1):
                for x in range(max(0, int(min(xs)) - 1), min(w - 1, int(max(xs)) + 2) + 1):
                    a = ((ys[1] - ys[2]) * (x - xs[2]) + (xs[2] - xs[1]) * (y - ys[2])) / den
                    b = ((ys[2] - ys[0]) * (x - xs[2]) + (xs[0] - xs[2]) * (y - ys[2])) / den
                    c = 1.0 - a - b
                    if min(a, b, c) < -0.15:  # the margin texels just outside the triangle too
                        continue
                    q = P[0] * a + P[1] * b + P[2] * c
                    _, j, dist = kd.find(q)
                    if dist >= width:
                        continue
                    # This texel's side: the seam vertex's UV nearest it (in this map).
                    tu, tv = x / (w - 1), y / (h - 1)
                    cj = min(corr[j], key=lambda t: (t[0][0] - tu) ** 2 + (t[0][1] - tv) ** 2)[1]
                    t = 1.0 - dist / width
                    k = t * t * (3.0 - 2.0 * t)
                    acc[y, x] += cj * k
                    cnt[y, x] += 1.0
        hit = cnt > 0
        px[hit, :3] = np.clip(px[hit, :3] + acc[hit] / cnt[hit][:, None], 0.0, 1.0)
        img.pixels.foreach_set(px.ravel())
        img.update()
        img.pack()
        steps = np.array([np.abs(c).max() for cs in corr for _, c in cs])
        print('PREP blend-seam %s on %s: %d seam vertices (%d left as features), half-steps mean %.3f max %.3f, %d texels '
              'faded' % (img.name, o.name, len(seam), skipped, steps.mean(), steps.max(), int(hit.sum())))
