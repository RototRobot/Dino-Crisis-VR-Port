"""Grip tool: pose a body pack's hands and fingers on a gun pack, in a 3D view in the browser.

    python tools/grip_tool.py ["C:\\GOG Games\\Dino Crisis"] [--port 8765] [--no-browser]

Opens http://127.0.0.1:8765/ (this PC only). Pick a Regina pack and a pistol pack, then move and turn the
hand and bend each finger joint against the gun. Save writes the grip into the body pack's grip.ini,
one section per pistol pack ([game] for the game's own gun). The mod reloads grip.ini within a second, so
the headset shows each save while the game runs. The pistol's own placement (pack.ini up / forward / side,
tilt / yaw / roll) can be changed here too; the hand rides along with it.

2026-11-09: the shotgun and grenade gun too ([shotgun:<pack>], [grenade_gun:<pack>], <pack> "game" for the
game's own), the off hand on the gun (off_hand, off_<finger>_<n>; the mod puts it there while two hands are on
the gun) and each gun's support spot, written to dcvr.ini [controls] support_pistol / support_shotgun /
support_grenade_gun (metres in the gun hand controller's frame, x right, y up, z back, right-handed: the mod
mirrors x when left-handed).

Everything is in the game's hand bone space (game units, x right, y down, z forward), the space the mod
draws the hand and the gun in. The game's gun frame (its grip point and axes) comes from dcvr.log's
"hands: gun mesh" line, written when the game first draws her gun.
"""
import argparse
import base64
import configparser
import json
import os
import re
import sys
import threading
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import grip_model  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
PAGE = os.path.join(HERE, 'grip_tool.html')
# The game's gun frame when dcvr.log has none (the log of 2026-11-07, two decimals).
DEFAULT_AXES = {'barrel': [-0.04, 1.00, 0.08], 'down': [0.04, 0.09, -1.00], 'at': [-13.0, 80.0, 24.0], 'source': 'built in'}
PLACEMENT_KEYS = ['up', 'forward', 'side', 'tilt', 'yaw', 'roll']
FINGER_ORDER = ['thumb', 'index', 'middle', 'ring', 'pinky', 'others']
SLOTS = ['pistol', 'shotgun', 'grenade_gun']
LOG_NAMES = {'handgun': 'pistol', 'shotgun': 'shotgun', 'grenade gun': 'grenade_gun'}
SUPPORT_KEYS = {'pistol': 'support_pistol', 'shotgun': 'support_shotgun', 'grenade_gun': 'support_grenade_gun'}

GAME = r'C:\GOG Games\Dino Crisis'
_cache = {}
_lock = threading.Lock()


def mods(slot):
    d = os.path.join(GAME, 'mods', 'player', slot)
    want = 'body.bin' if slot == 'regina' else 'gun.bin'
    if not os.path.isdir(d):
        return []
    return sorted(n for n in os.listdir(d) if os.path.isfile(os.path.join(d, n, want)))


def chosen():
    ini = configparser.ConfigParser(strict=False, interpolation=None, inline_comment_prefixes=(';',))
    try:
        ini.read(os.path.join(GAME, 'dcvr.ini'), encoding='utf-8-sig')
    except configparser.Error:
        return {}
    return {k: ini.get('models', k, fallback='').strip() for k in ['regina'] + SLOTS}


def vr_settings():
    """What the support spot's conversion to the controller's frame needs, and the spots now."""
    ini = configparser.ConfigParser(strict=False, interpolation=None, inline_comment_prefixes=(';',))
    try:
        ini.read(os.path.join(GAME, 'dcvr.ini'), encoding='utf-8-sig')
    except configparser.Error:
        pass

    def num(sec, key, dflt):
        try:
            return float(ini.get(sec, key, fallback=str(dflt)).strip() or dflt)
        except ValueError:
            return dflt
    out = {'fp_gun_pitch': num('vr', 'fp_gun_pitch', 33.0), 'units_per_metre': num('vr', 'units_per_metre', 1000.0),
           'world_scale': num('vr', 'world_scale', 1.0), 'left_handed': int(num('controls', 'left_handed', 0)),
           'support': {}}
    for slot, key in SUPPORT_KEYS.items():
        out['support'][slot] = numbers(ini.get('controls', key, fallback=''), 3)
    return out


def slot_for_length(n):
    # gun_model.cpp GunSlotForLength
    return 'pistol' if n <= 350 else ('shotgun' if n <= 580 else 'grenade_gun')


def gun_axes():
    """Each gun's frame from dcvr.log: the exact lines first, else the two-decimal ones. Kept in
    mods/grip_frames.json, as dcvr.log starts again each run and may not have drawn every gun."""
    cache_path = os.path.join(GAME, 'mods', 'grip_frames.json')
    try:
        with open(cache_path, encoding='utf-8') as f:
            known = json.load(f)
    except (OSError, ValueError):
        known = {}
    exact = re.compile(r'hands: (handgun|shotgun|grenade gun) frame exact: barrel \(([-\d. ]+)\), grip down '
                       r'\(([-\d. ]+)\), grip at \(([-\d. ]+)\)')
    rough = re.compile(r'hands: gun mesh \S+, \d+ vertices: barrel \(([-\d. ]+)\), grip down \(([-\d. ]+)\), '
                       r'grip at \(([-\d. ]+)\), length (\d+)')
    found = {}
    try:
        with open(os.path.join(GAME, 'dcvr.log'), encoding='utf-8', errors='replace') as f:
            for line in f:
                m = exact.search(line)
                if m:
                    v = [[float(x) for x in g.split()] for g in m.groups()[1:]]
                    found[LOG_NAMES[m.group(1)]] = {'barrel': v[0], 'down': v[1], 'at': v[2], 'exact': True}
                    continue
                m = rough.search(line)
                if m:
                    slot = slot_for_length(float(m.group(4)))
                    if not found.get(slot, {}).get('exact'):
                        v = [[float(x) for x in g.split()] for g in m.groups()[:3]]
                        found[slot] = {'barrel': v[0], 'down': v[1], 'at': v[2], 'exact': False}
    except OSError:
        pass
    changed = False
    for slot, a in found.items():
        old = known.get(slot)
        if not old or a['exact'] or not old.get('exact'):
            if old != a:
                known[slot] = a
                changed = True
    if changed:
        try:
            with open(cache_path, 'w', encoding='utf-8') as f:
                json.dump(known, f, indent=1)
        except OSError:
            pass
    out = {}
    for slot in SLOTS:
        if slot in known:
            out[slot] = dict(known[slot], source='dcvr.log' if slot in found else 'an earlier dcvr.log')
        elif slot == 'pistol':
            out[slot] = dict(DEFAULT_AXES)
    return out


def cached(kind, pack, slot='pistol'):
    if kind != 'body' and slot not in SLOTS:
        raise ValueError('bad slot')
    folder = os.path.join(GAME, 'mods', 'player', 'regina' if kind == 'body' else slot, pack)
    path = os.path.join(folder, 'body.bin' if kind == 'body' else 'gun.bin')
    if not os.path.isfile(path) or os.path.dirname(os.path.abspath(path)) != os.path.abspath(folder):
        raise FileNotFoundError(pack)
    key = (kind, slot, pack, os.path.getmtime(path))
    with _lock:
        if key not in _cache:
            _cache[key] = grip_model.read_body(path) if kind == 'body' else grip_model.read_gun(path)
        return _cache[key]


def read_ini_raw(path):
    # '=' only: grip.ini's style keys have a ':' in them ("teacup:off_hand").
    ini = configparser.ConfigParser(strict=False, interpolation=None, inline_comment_prefixes=(';',), delimiters=('=',))
    ini.optionxform = str
    if os.path.isfile(path):
        ini.read(path, encoding='utf-8-sig')
    return ini


def numbers(s, n):
    try:
        v = [float(x) for x in s.split()]
    except (AttributeError, ValueError):
        return None
    return v if len(v) == n else None


def placement(slot, gun):
    ini = read_ini_raw(os.path.join(GAME, 'mods', 'player', slot, gun, 'pack.ini'))
    out = {}
    for k in PLACEMENT_KEYS:
        try:
            out[k] = float(ini.get('model', k, fallback='0').strip() or 0)
        except ValueError:
            out[k] = 0.0
    try:
        out['scale'] = float(ini.get('model', 'scale', fallback='100').strip() or 100)
    except ValueError:
        out['scale'] = 100.0
    return out


def grip(body, section):
    path = os.path.join(GAME, 'mods', 'player', 'regina', body, 'grip.ini')
    ini = read_ini_raw(path)
    if not ini.has_section(section):
        return None
    s = ini[section]
    g = {'reference': numbers(s.get('reference', ''), 6), 'hand': numbers(s.get('hand', ''), 6) or [0.0] * 6,
         'trigger': numbers(s.get('trigger', '15'), 1) or [15.0], 'joints': {}, 'styles': {}}
    g['trigger'] = g['trigger'][0]
    # Off-hand styles: "" for the unprefixed off_hand / support / off_* keys, else "<name>:" in front.
    for k, v in s.items():
        name, _, rest = k.rpartition(':')
        if rest in ('off_hand', 'support'):
            st = g['styles'].setdefault(name, {'off_hand': None, 'support': None, 'joints': {}})
            st[rest] = numbers(v, 6 if rest == 'off_hand' else 3)
            continue
        m = re.fullmatch(r'(off_)?([a-z]+\d*)_(\d+)', rest)
        if m and re.sub(r'\d+$', '', m.group(2)) in FINGER_ORDER:
            n = numbers(v, 3)
            if not n:
                continue
            if m.group(1):
                g['styles'].setdefault(name, {'off_hand': None, 'support': None, 'joints': {}})['joints'][rest] = n
            elif not name:
                g['joints'][rest] = n
    return g


def finger_sort(k):
    off = k.startswith('off_')
    name, seg = (k[4:] if off else k).rsplit('_', 1)
    base = re.sub(r'\d+$', '', name)
    return (off, FINGER_ORDER.index(base) if base in FINGER_ORDER else 99, name, int(seg))


def fmt(v):
    s = ('%.3f' % v).rstrip('0').rstrip('.')
    return '0' if s in ('', '-0') else s


def write_section(path, section, lines, header):
    """Replaces one [section] of an ini, keeping the rest of the file (comments too) as it is."""
    old = []
    if os.path.isfile(path):
        with open(path, encoding='utf-8-sig') as f:
            old = f.read().splitlines()
    out, i, done = [], 0, False
    while i < len(old):
        m = re.match(r'\s*\[(.+)\]\s*$', old[i])
        if m and m.group(1).strip().lower() == section.lower():
            out.append('[%s]' % section)
            out += lines
            i += 1
            while i < len(old) and not re.match(r'\s*\[.+\]\s*$', old[i]):
                i += 1
            if i < len(old):
                out.append('')
            done = True
            continue
        out.append(old[i])
        i += 1
    if not done:
        if not out:
            out += header
        while out and out[-1].strip() == '':
            out.pop()
        if out:
            out.append('')
        out.append('[%s]' % section)
        out += lines
    if os.path.isfile(path):
        bak = path + '.bak'
        with open(path, 'rb') as a, open(bak, 'wb') as b:
            b.write(a.read())
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', newline='\r\n') as f:
        f.write('\n'.join(out) + '\n')
    os.replace(tmp, path)


def save_grip(data):
    body, section = data['body'], data['section']
    if body not in mods('regina') or not re.fullmatch(r'[^\[\]\r\n]+', section):
        raise ValueError('bad body or section')
    path = os.path.join(GAME, 'mods', 'player', 'regina', body, 'grip.ini')
    lines = ['; the gun placement the hands are measured from: up forward side tilt yaw roll',
             'reference = ' + ' '.join(fmt(x) for x in data['reference']),
             '; the hand against the gun: x right, y up, z forward (game units), tilt yaw roll (degrees)',
             'hand = ' + ' '.join(fmt(x) for x in data['hand']),
             '; degrees each index joint closes more at a full trigger pull',
             'trigger = ' + fmt(data['trigger'])]
    lines.append('; each finger joint from the hand out: bend spread twist (degrees)')
    for k in sorted(data['joints'], key=finger_sort):
        if not k.startswith('off_'):
            lines.append('%s = %s' % (k, ' '.join(fmt(x) for x in data['joints'][k])))
    # Off-hand styles (two hands on the gun): the game uses the one whose support spot the off hand is nearest
    # as it takes the gun.
    for st in data.get('styles', []):
        name = st.get('name', '')
        if not re.fullmatch(r'[a-z]*', name):
            raise ValueError('bad style')
        pre = name + ':' if name else ''
        if not st.get('off_hand'):
            continue
        lines += ['; off hand%s: its wrist in the gun frame (x y z) and its turn from the right hand bone\'s axes'
                  % (' "' + name + '"' if name else ''),
                  '; (tilt yaw roll); support = where the off controller takes the gun (gun frame); its fingers',
                  pre + 'off_hand = ' + ' '.join(fmt(x) for x in st['off_hand'])]
        if st.get('support'):
            lines.append(pre + 'support = ' + ' '.join(fmt(x) for x in st['support']))
        for k in sorted(st.get('joints', {}), key=finger_sort):
            if k.startswith('off_'):
                lines.append('%s%s = %s' % (pre, k, ' '.join(fmt(x) for x in st['joints'][k])))
    header = ['; Gun grips for this model, made with tools/grip_tool.py: one section per gun pack',
              '; ([game] = the game\'s own handgun; [shotgun:<pack>], [grenade_gun:<pack>] the long guns).',
              '; The mod reloads this file while the game runs.']
    write_section(path, section, lines, header)
    return path


def save_support(data):
    """One support_<slot> line of dcvr.ini [controls] changed in place (the file keeps its line ends)."""
    slot = data['slot']
    if slot not in SUPPORT_KEYS:
        raise ValueError('bad slot')
    v = [float(x) for x in data['support']]
    if len(v) != 3 or any(abs(x) > 2.0 for x in v):
        raise ValueError('bad support spot')
    key = SUPPORT_KEYS[slot]
    value = ' '.join(fmt(x) for x in v)
    path = os.path.join(GAME, 'dcvr.ini')
    with open(path, 'rb') as f:
        raw = f.read()
    text = raw.decode('utf-8-sig' if raw.startswith(b'\xef\xbb\xbf') else 'utf-8', errors='strict')
    bom = raw.startswith(b'\xef\xbb\xbf')
    lines = text.splitlines(keepends=True)
    section, done, controls_end = None, False, None
    for i, line in enumerate(lines):
        m = re.match(r'\s*\[(.+)\]\s*$', line)
        if m:
            if section == 'controls' and controls_end is None:
                controls_end = i
            section = m.group(1).strip().lower()
            continue
        km = re.match(r'(\s*)' + key + r'(\s*)=', line)
        if section == 'controls' and km:
            end = line[len(line.rstrip('\r\n')):]
            lines[i] = '%s = %s%s' % (key, value, end or '\r\n')
            done = True
            break
    if not done:
        if controls_end is None and section != 'controls':
            raise ValueError('no [controls] section in dcvr.ini')
        at = controls_end if controls_end is not None else len(lines)
        lines.insert(at, '%s = %s\r\n' % (key, value))
    with open(path + '.bak', 'wb') as b:
        b.write(raw)
    tmp = path + '.tmp'
    with open(tmp, 'wb') as f:
        f.write((b'\xef\xbb\xbf' if bom else b'') + ''.join(lines).encode('utf-8'))
    os.replace(tmp, path)
    return '%s [controls] %s = %s' % (path, key, value)


def save_placement(data):
    gun, slot = data['gun'], data.get('slot', 'pistol')
    if slot not in SLOTS or gun not in mods(slot):
        raise ValueError('bad gun')
    path = os.path.join(GAME, 'mods', 'player', slot, gun, 'pack.ini')
    ini_lines = []
    if os.path.isfile(path):
        with open(path, encoding='utf-8-sig') as f:
            ini_lines = f.read().splitlines()
    # Edit the keys inside [model] in place; missing ones go after its last key.
    keys = PLACEMENT_KEYS + ['scale']
    values = {k: fmt(data['placement'][k]) for k in keys if k in data['placement']}
    if 'scale' in values and not float(values['scale']) > 0:
        raise ValueError('bad scale')
    out, in_model, seen, last_key = [], False, set(), None
    for line in ini_lines:
        m = re.match(r'\s*\[(.+)\]\s*$', line)
        if m:
            in_model = m.group(1).strip().lower() == 'model'
            if in_model:
                last_key = len(out)
            out.append(line)
            continue
        km = re.match(r'\s*([A-Za-z_]+)\s*=', line)
        if in_model and km:
            k = km.group(1).lower()
            if k in values:
                line = '%s = %s' % (k, values[k])
                seen.add(k)
            out.append(line)
            last_key = len(out) - 1
            continue
        out.append(line)
    missing = ['%s = %s' % (k, values[k]) for k in keys if k in values and k not in seen]
    if last_key is None:
        out = ['[model]'] + missing + [''] + out
    else:
        out[last_key + 1:last_key + 1] = missing
    if os.path.isfile(path):
        with open(path, 'rb') as a, open(path + '.bak', 'wb') as b:
            b.write(a.read())
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', newline='\r\n') as f:
        f.write('\n'.join(out) + '\n')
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
                return self.send(200, {'bodies': mods('regina'), 'guns': {k: mods(k) for k in SLOTS},
                                       'chosen': chosen(), 'axes': gun_axes(), 'vr': vr_settings(), 'game': GAME})
            if u.path == '/api/body':
                b = cached('body', q['pack'])
                return self.send(200, {k: v for k, v in b.items() if k != 'textures'} |
                                 {'textures': ['data:image/png;base64,' + base64.b64encode(t).decode()
                                               for t in b['textures']]})
            if u.path == '/api/gun':
                slot = q.get('slot', 'pistol')
                g = cached('gun', q['pack'], slot)
                return self.send(200, {'anchor': g['anchor'], 'tris': g['tris'],
                                       'texture': 'data:image/png;base64,' + base64.b64encode(g['texture']).decode(),
                                       'placement': placement(slot, q['pack'])})
            if u.path == '/api/grip':
                return self.send(200, {'grip': grip(q['body'], q['section'])})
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
            if u.path == '/api/grip':
                return self.send(200, {'saved': save_grip(data)})
            if u.path == '/api/placement':
                return self.send(200, {'saved': save_placement(data)})
            if u.path == '/api/support':
                return self.send(200, {'saved': save_support(data)})
        except (KeyError, ValueError, TypeError, OSError) as e:
            return self.send(400, {'error': str(e)})
        self.send(404, {'error': 'not found'})


def main():
    global GAME
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('game', nargs='?', default=GAME)
    ap.add_argument('--port', type=int, default=8765)
    ap.add_argument('--no-browser', action='store_true')
    a = ap.parse_args()
    GAME = a.game
    if not os.path.isdir(os.path.join(GAME, 'mods', 'player')):
        sys.exit('no mods\\player folder in %s' % GAME)
    srv = ThreadingHTTPServer(('127.0.0.1', a.port), Handler)
    url = 'http://127.0.0.1:%d/' % a.port
    print('Grip tool: %s  (game folder %s; Ctrl+C to stop)' % (url, GAME))
    if not a.no_browser:
        threading.Timer(0.5, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
