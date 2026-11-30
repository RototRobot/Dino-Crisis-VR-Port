r"""model_prep --scalp-tint [CM] (2026-11-29): the scalp under a --hair-mesh hair painted the hair's root colour.

A ready-made hair is strands with gaps between them (the parting): where the scalp shows through, or pokes through
where the hair sits close, it should read as hair, not skin (a wig's cap). Culling the scalp instead would open
the head (the gaps would show its empty inside). On the finished map (after the atlas and the light bake): every
body vertex above the hairline band (from --scalp-tint's top margin: the head's top less 9 cm) with hair within CM
(default 1.0) of it gets the hair's root colour (the mean of the top 15% of the hair texture's painted texels,
times 0.7), fully within 0.6 CM and fading out to CM, and over the lowest 2 cm of the band; each face of the body
on that map is filled texel by texel, the weight taken across the face from its corners.
"""
import bpy
import numpy as np
from mathutils.bvhtree import BVHTree


def _img(mat):
    if mat and mat.node_tree:
        for n in mat.node_tree.nodes:
            if n.type == 'TEX_IMAGE' and n.image:
                return n.image
    return None


def _px(img):
    a = np.empty(img.size[0] * img.size[1] * 4, dtype=np.float32)
    img.pixels.foreach_get(a)
    return a.reshape(img.size[1], img.size[0], 4)


def tint(hair, body, reach=0.01, band=0.09):
    himg = next((_img(m) for m in hair.data.materials if _img(m) is not None), None)
    if himg is None:
        print('PREP scalp-tint: the hair has no texture')
        return
    hp = _px(himg)
    # The roots: the top rows of the hair map (rows run bottom-up), its painted texels only (not the dark ground).
    top = hp[int(hp.shape[0] * 0.85):, :, :3].reshape(-1, 3)
    lum = top.mean(1)
    root = top[lum > np.percentile(lum, 40)].mean(0) * 0.7
    Mh = hair.matrix_world
    hv = [Mh @ v.co for v in hair.data.vertices]
    bvh = BVHTree.FromPolygons(hv, [p.vertices[:] for p in hair.data.polygons])
    Mb = body.matrix_world
    bco = np.array([tuple(Mb @ v.co) for v in body.data.vertices])
    z_top = bco[:, 2].max()
    z0 = z_top - band
    w = np.zeros(len(bco))
    for k, p in enumerate(bco):
        if p[2] < z0:
            continue
        loc, _, _, d = bvh.find_nearest(p, reach)
        if loc is None:
            continue
        wd = min(1.0, max(0.0, (reach - d) / (0.4 * reach)))
        wz = min(1.0, (p[2] - z0) / 0.02)
        w[k] = wd * wz
    me = body.data
    uvd = me.uv_layers.active.data
    done = {}
    for mi, m in enumerate(me.materials):
        img = _img(m)
        if img is None:
            continue
        polys = [p for p in me.polygons if p.material_index == mi and max(w[v] for v in p.vertices) > 0]
        if not polys:
            continue
        px = done.get(img.name)
        if px is None:
            px = done[img.name] = _px(img)
        H, W = px.shape[:2]
        n_tex = 0
        for p in polys:
            li = list(p.loop_indices)
            for t in range(1, len(li) - 1):
                tri = [li[0], li[t], li[t + 1]]
                uv = np.array([tuple(uvd[l].uv) for l in tri]) * [W - 1, H - 1]
                wt = np.array([w[me.loops[l].vertex_index] for l in tri])
                x0, y0 = np.floor(uv.min(0)).astype(int)
                x1, y1 = np.ceil(uv.max(0)).astype(int)
                x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, W - 1), min(y1, H - 1)
                if x1 < x0 or y1 < y0:
                    continue
                xs, ys = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
                a, b, c = uv
                den = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1])
                if abs(den) < 1e-9:
                    continue
                l1 = ((b[1] - c[1]) * (xs - c[0]) + (c[0] - b[0]) * (ys - c[1])) / den
                l2 = ((c[1] - a[1]) * (xs - c[0]) + (a[0] - c[0]) * (ys - c[1])) / den
                l3 = 1 - l1 - l2
                inside = (l1 >= -0.02) & (l2 >= -0.02) & (l3 >= -0.02)
                if not inside.any():
                    continue
                f = (l1 * wt[0] + l2 * wt[1] + l3 * wt[2])[inside].clip(0, 1)[:, None]
                yy, xx = ys[inside], xs[inside]
                px[yy, xx, :3] = px[yy, xx, :3] * (1 - f) + root * f
                n_tex += int(inside.sum())
        print('PREP scalp-tint: %s on %s: %d faces, %d texels toward the root colour %s' % (
            m.name, img.name, len(polys), n_tex, np.round(root, 3)))
    for name, px in done.items():
        img = bpy.data.images[name]
        img.pixels.foreach_set(px.ravel())
        img.update()
        img.pack()
    print('PREP scalp-tint: %d body vertices under the hair (top %.3f, band from %.3f, reach %.1f cm)' % (
        int((w > 0).sum()), z_top, z0, reach * 100))
