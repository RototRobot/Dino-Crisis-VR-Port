import sys, re
cap, a, b, f = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), float(sys.argv[4])
pts = [tuple(map(float, p.split(','))) for p in sys.argv[5:]]
L = open(cap, errors='replace').read().splitlines()[a-1:b]
draws = []; cur = None
for k, l in enumerate(L):
    if l.startswith('DrawPrimitiveUP('):
        cur = {'line': a+k, 'v': [], 'xy': [], 'vr': '', 'tex': ''}; draws.append(cur)
    elif cur is not None:
        m = re.match(r'\s+v\d+: view=\(([-\d.]+) ([-\d.]+) ([-\d.]+)\)', l)
        if m: cur['v'].append(tuple(float(x) for x in m.groups())); continue
        m = re.match(r'\s+v\d+: xyzrhw=\(([-\d.]+) ([-\d.]+) [-\d.]+ ([-\d.]+)\).*uv0=\(([-\d.]+) ([-\d.]+)\)', l)
        if m: cur['xy'].append(tuple(float(x) for x in m.groups()))
        elif l.strip().startswith('vr:'): cur['vr'] = l.strip()
        elif l.strip().startswith('state:'): cur['tex'] = l.split('tex0=')[1][:12]
N = 1514; c = N/2
def inside(p, t):
    (x1,y1),(x2,y2),(x3,y3) = t
    d1 = (p[0]-x2)*(y1-y2)-(x1-x2)*(p[1]-y2); d2 = (p[0]-x3)*(y2-y3)-(x2-x3)*(p[1]-y3); d3 = (p[0]-x1)*(y3-y1)-(x3-x1)*(p[1]-y1)
    return not ((d1<0 or d2<0 or d3<0) and (d1>0 or d2>0 or d3>0))
for p in pts:
    print('pixel', p)
    hits = []
    for i, dr in enumerate(draws):
        for t in range(len(dr['v'])//3):
            tri = dr['v'][3*t:3*t+3]
            if min(v[2] for v in tri) <= 50: continue
            s = [(c + f*v[0]/v[2], c + f*v[1]/v[2]) for v in tri]
            if inside(p, s):
                hits.append((sum(v[2] for v in tri)/3, i, t, dr['line'], dr['tex'], tri, dr['xy'][3*t:3*t+3] if dr['xy'] else None))
    for h in sorted(hits)[:8]:
        print('  z%7.0f draw %d tri %d line %d %s view %s' % (h[0], h[1], h[2], h[3], h[4], [tuple(round(x) for x in v) for v in h[5]]))
        if h[6]: print('        uv', [(round(x[3],3), round(x[4],3)) for x in h[6]])
