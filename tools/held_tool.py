"""Held tool: pose Regina's custom model and the holding hand for god hands, in a 3D view in the browser.

    python tools/held_tool.py ["C:\\GOG Games\\Dino Crisis"] [--port 8766] [--no-browser]

Opens http://127.0.0.1:8766/ (this PC only). Pick a Regina pack; turn each of the game's 15 bones (sliders or
drag in the view) and set how the holding hand's fingers close and
where it sits on her -- one set per grab (waist, collar, either of her hands). Save writes the body pack's held.ini; the mod
reads it again within half a second, so while you hold her in the game (Diorama view, grip) the headset shows
each save. Format: src/vr/held_pose.h (keep both the same).
"""
import argparse
import base64
import configparser
import io
import json
import os
import struct
import sys
import threading
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
PAGE = os.path.join(HERE, 'held_tool.html')
GAME = r'C:\GOG Games\Dino Crisis'
# body_convert.py: the game's bone offsets (against the parent, game units, y down) and parents.
OFFSET = {0: (0, -1174, 0), 1: (145, -282, -49), 2: (50, 251, 1), 3: (42, 223, 36), 4: (-145, -282, -49),
          5: (-50, 251, 1), 6: (-42, 223, 36), 7: (0, -291, -41), 8: (0, -7, 0), 9: (87, 198, -20), 10: (-9, 433, 0),
          11: (-7, 444, -49), 12: (-87, 198, -20), 13: (9, 433, 0), 14: (7, 444, -49)}
PARENT = {0: -1, 1: 0, 2: 1, 3: 2, 4: 0, 5: 4, 6: 5, 7: 0, 8: 0, 9: 8, 10: 9, 11: 10, 12: 8, 13: 12, 14: 13}
BONE_NAMES = ['chest', 'right upper arm', 'right forearm', 'right hand', 'left upper arm', 'left forearm',
              'left hand', 'head', 'hips', 'right thigh', 'right shin', 'right foot', 'left thigh', 'left shin',
              'left foot']
_cache = {}
_lock = threading.Lock()


def packs(kind, want):
    d = os.path.join(GAME, 'mods', 'player', kind)
    if not os.path.isdir(d):
        return []
    return sorted(n for n in os.listdir(d) if os.path.isfile(os.path.join(d, n, want)))


def chosen():
    ini = configparser.ConfigParser(strict=False, interpolation=None, inline_comment_prefixes=(';',))
    try:
        ini.read(os.path.join(GAME, 'dcvr.ini'), encoding='utf-8')
    except (configparser.Error, UnicodeDecodeError):
        return {}
    out = {}
    for sec in ini.sections():
        for k in ('regina', 'hands'):  # [models]
            if ini.has_option(sec, k) and k not in out:
                out[k] = ini.get(sec, k).strip()
        for k in ('diorama_scale', 'units_per_metre'):
            if ini.has_option(sec, k) and k not in out:
                try:
                    out[k] = float(ini.get(sec, k).strip())
                except ValueError:
                    pass
    return out


def folder(kind, pack, want):
    base = os.path.abspath(os.path.join(GAME, 'mods', 'player', kind))
    d = os.path.abspath(os.path.join(base, pack))
    if os.path.dirname(d) != base or not os.path.isfile(os.path.join(d, want)):
        raise FileNotFoundError(pack)
    return d


def png(w, h, bgra, max_side=1024):
    im = Image.frombuffer('RGBA', (w, h), bytes(bgra), 'raw', 'BGRA', 0, 1)
    if max(w, h) > max_side:
        k = max_side / max(w, h)
        im = im.resize((max(1, int(w * k)), max(1, int(h * k))), Image.LANCZOS)
    b = io.BytesIO()
    im.save(b, 'PNG')
    return 'data:image/png;base64,' + base64.b64encode(b.getvalue()).decode()


def read_body(path):
    raw = open(path, 'rb').read()
    magic, version, nj, nv, ni, nb, nt = struct.unpack_from('<4s6I', raw, 0)
    if magic != b'DCBM' or not 1 <= version <= 4:
        raise ValueError('not a body.bin')
    off = 28
    joints = []
    for _ in range(nj):
        parent, bone, group = struct.unpack_from('<3i', raw, off)
        f = struct.unpack_from('<16f', raw, off + 12)
        joints.append({'parent': parent, 'bone': bone, 'pivot': list(f[0:3]), 'c': [list(f[3:6]), list(f[6:9]), list(f[9:12])]})
        off += 76
    pos, uv, jw = [], [], []
    for _ in range(nv):
        v = struct.unpack_from('<3f3f2f4B4f', raw, off)
        pos += v[0:3]
        uv += v[6:8]
        jw += list(v[8:12]) + list(v[12:16])
        off += 52
    batches = [list(struct.unpack_from('<4I', raw, off + 16 * i)) for i in range(nb)]
    off += 16 * nb
    indices = list(struct.unpack_from('<%dH' % ni, raw, off))
    off += 2 * ni
    textures = []
    for _ in range(nt):
        w, h = struct.unpack_from('<II', raw, off)
        off += 8
        textures.append(png(w, h, raw[off:off + w * h * 4]))
        off += w * h * 4
    return {'joints': joints, 'pos': pos, 'uv': uv, 'jw': jw, 'batches': batches, 'indices': indices,
            'textures': textures, 'offset': [OFFSET[b] for b in range(15)], 'parent': [PARENT[b] for b in range(15)],
            'names': BONE_NAMES}


def read_hands(path):
    raw = open(path, 'rb').read()
    magic, version, count = struct.unpack_from('<4sII', raw, 0)
    if magic != b'DCHN' or not 1 <= version <= 3:
        raise ValueError('not a hands.bin')
    off = 12
    p, n, col, curl = [], [], [], []
    for _ in range(count):
        t = struct.unpack_from('<18f', raw, off)
        off += 72
        p += t[0:9]
        n += t[9:18]
        if version >= 2:
            col += struct.unpack_from('<3I', raw, off)
            off += 12
        else:
            col += [0xFFE2B89C] * 3
        if version == 3:
            curl += struct.unpack_from('<108f', raw, off)
            off += 432
    return {'p': p, 'n': n, 'col': col, 'curl': curl if version == 3 else []}


def cached(kind, pack):
    want = 'body.bin' if kind == 'regina' else 'hands.bin'
    path = os.path.join(folder(kind, pack, want), want)
    key = (kind, pack, os.path.getmtime(path))
    with _lock:
        if key not in _cache:
            _cache[key] = read_body(path) if kind == 'regina' else read_hands(path)
        return _cache[key]


def held_path(body):
    return os.path.join(folder('regina', body, 'body.bin'), 'held.ini')


# Step 167: a set per grab; the waist's sections are [held], [hand], [place], the others' add a suffix.
GRABS = {'waist': '', 'collar': '.collar', 'right_hand': '.right_hand', 'left_hand': '.left_hand'}


def read_grab(ini, sfx):
    out = {'bones': {}, 'blend': 0.3, 'stiffness': 0.15, 'hand': {}, 'place': None}
    held, hand, place = 'held' + sfx, 'hand' + sfx, 'place' + sfx
    if ini.has_section(held):
        for b in range(15):
            k = 'bone_%d' % b
            if ini.has_option(held, k):
                try:
                    v = [float(x) for x in ini.get(held, k).split()[:3]]
                    if len(v) == 3:
                        out['bones'][b] = v
                except ValueError:
                    pass
        try:
            out['blend'] = float(ini.get(held, 'blend', fallback='0.3'))
            out['stiffness'] = float(ini.get(held, 'stiffness', fallback='0.15'))
        except ValueError:
            pass
    if ini.has_section(hand):
        for k in ('thumb', 'index', 'others'):
            if ini.has_option(hand, k):
                try:
                    out['hand'][k] = float(ini.get(hand, k))
                except ValueError:
                    pass
    if ini.has_option(place, 'hand'):
        try:
            v = [float(x) for x in ini.get(place, 'hand').split()[:6]]
            if len(v) == 6:
                out['place'] = v
        except ValueError:
            pass
    return out


def read_held(body):
    path = held_path(body)
    out = {'grabs': {}, 'exists': os.path.isfile(path)}
    if not out['exists']:
        return out
    ini = configparser.ConfigParser(strict=False, interpolation=None, inline_comment_prefixes=(';',))
    ini.read(path, encoding='utf-8')
    for g, sfx in GRABS.items():
        out['grabs'][g] = read_grab(ini, sfx)
    return out


def save_held(data):
    path = held_path(data['body'])
    lines = ['; held.ini: Regina\'s pose while god hands hold her (tools/held_tool.py; src/vr/held_pose.h)',
             '; bone_<n> = x y z: degrees, each game bone turned against its parent in its own axes',
             '; (x her right, y down, z forward), Rx * Ry * Rz. Bones: ' + ', '.join(
                 '%d %s' % (i, n) for i, n in enumerate(BONE_NAMES)),
             '; [place] hand = x y z yaw pitch roll: the right hand model against her chest bone (game units,',
             '; her axes) turned Ry * Rx * Rz degrees. One set per grab: waist [held] [hand] [place]; the others',
             '; [held.collar], [held.right_hand], [held.left_hand] and so on. The left hand mirrors them.']
    grabs = data.get('grabs') or {}
    for g, sfx in GRABS.items():
        s = grabs.get(g) or {}
        bones = s.get('bones') or {}
        hand = {k: v for k, v in (s.get('hand') or {}).items() if v is not None}
        place = s.get('place')
        if g != 'waist' and not bones and not hand and not place:
            continue
        lines += ['', '[held%s]' % sfx]
        for b in range(15):
            v = bones.get(str(b), bones.get(b))
            if v is None:
                continue
            v = [float(x) for x in v][:3]
            if len(v) != 3 or any(abs(x) > 360 for x in v):
                raise ValueError('bone %d' % b)
            lines.append('bone_%d = %s' % (b, ' '.join('%.1f' % x for x in v)))
        lines.append('blend = %.2f' % max(0.0, min(3.0, float(s.get('blend', 0.3)))))
        lines.append('stiffness = %.2f' % max(0.0, min(1.0, float(s.get('stiffness', 0.15)))))
        if hand:
            lines += ['; the holding hand\'s fingers: 0 open .. 1 closed (a finger left out: the controller\'s own)',
                      '[hand%s]' % sfx]
            for k in ('thumb', 'index', 'others'):
                if k in hand:
                    lines.append('%s = %.2f' % (k, max(0.0, min(1.0, float(hand[k])))))
        if place:
            v = [float(x) for x in place][:6]
            if len(v) != 6 or any(abs(x) > 20000 for x in v):
                raise ValueError('place')
            lines += ['[place%s]' % sfx, 'hand = %s' % ' '.join('%.1f' % x for x in v)]
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', newline='\r\n') as f:
        f.write('\n'.join(lines) + '\n')
    os.replace(tmp, path)
    return path


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body, ctype='application/json'):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        try:
            if u.path == '/':
                with open(PAGE, 'rb') as f:
                    return self.send(200, f.read(), 'text/html; charset=utf-8')
            if u.path == '/api/packs':
                return self.send(200, {'bodies': packs('regina', 'body.bin'), 'hands': packs('hands', 'hands.bin'),
                                       'chosen': chosen()})
            if u.path == '/api/body':
                return self.send(200, cached('regina', q['pack']))
            if u.path == '/api/hands':
                return self.send(200, cached('hands', q['pack']))
            if u.path == '/api/held':
                return self.send(200, read_held(q['body']))
        except (KeyError, FileNotFoundError, ValueError) as e:
            return self.send(404, {'error': str(e)})
        self.send(404, {'error': 'not found'})

    def do_POST(self):
        u = urlparse(self.path)
        if self.headers.get('Origin') not in (None, 'http://127.0.0.1:%d' % self.server.server_port,
                                              'http://localhost:%d' % self.server.server_port):
            return self.send(403, {'error': 'origin'})
        try:
            data = json.loads(self.rfile.read(int(self.headers.get('Content-Length', 0))))
            if u.path == '/api/held':
                return self.send(200, {'saved': save_held(data)})
        except (KeyError, ValueError, TypeError, OSError, FileNotFoundError) as e:
            return self.send(400, {'error': str(e)})
        self.send(404, {'error': 'not found'})


def main():
    global GAME
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('game', nargs='?', default=GAME)
    ap.add_argument('--port', type=int, default=8766)
    ap.add_argument('--no-browser', action='store_true')
    a = ap.parse_args()
    GAME = a.game
    if not os.path.isdir(os.path.join(GAME, 'mods', 'player')):
        sys.exit('no mods\\player folder in %s' % GAME)
    srv = ThreadingHTTPServer(('127.0.0.1', a.port), Handler)
    url = 'http://127.0.0.1:%d/' % a.port
    print('Held tool: %s  (game folder %s; Ctrl+C to stop)' % (url, GAME))
    if not a.no_browser:
        threading.Timer(0.5, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
