"""Binary FBX reader (any version: the node format is the same; 7500+ uses 64-bit offsets)."""
import struct, zlib, sys


class Node:
    __slots__ = ('name', 'props', 'children')

    def __init__(self, name, props, children):
        self.name, self.props, self.children = name, props, children

    def find(self, name):
        return next((c for c in self.children if c.name == name), None)

    def all(self, name):
        return [c for c in self.children if c.name == name]

    def __repr__(self):
        return 'Node(%s %r, %d children)' % (self.name, [p if not isinstance(p, (list, bytes)) or len(p) < 8 else '<%d>' % len(p) for p in self.props][:4], len(self.children))


def _array(data, off, code):
    n, enc, clen = struct.unpack_from('<III', data, off)
    off += 12
    raw = data[off:off + clen]
    off += clen
    if enc == 1:
        raw = zlib.decompress(raw)
    fmt = {'f': 'f', 'd': 'd', 'l': 'q', 'i': 'i', 'b': 'B'}[code]
    return list(struct.unpack('<%d%s' % (n, fmt), raw)), off


def _prop(data, off):
    c = chr(data[off])
    off += 1
    if c == 'Y': return struct.unpack_from('<h', data, off)[0], off + 2
    if c == 'C': return data[off] != 0, off + 1
    if c == 'I': return struct.unpack_from('<i', data, off)[0], off + 4
    if c == 'F': return struct.unpack_from('<f', data, off)[0], off + 4
    if c == 'D': return struct.unpack_from('<d', data, off)[0], off + 8
    if c == 'L': return struct.unpack_from('<q', data, off)[0], off + 8
    if c in 'fdlib': return _array(data, off, c)
    if c in 'SR':
        n = struct.unpack_from('<I', data, off)[0]
        b = data[off + 4:off + 4 + n]
        return (b.decode('utf-8', 'replace') if c == 'S' else b), off + 4 + n
    raise ValueError('prop type %r at %d' % (c, off))


def _node(data, off, wide):
    if wide:
        end, nprops, plen = struct.unpack_from('<QQQ', data, off)
        off += 24
    else:
        end, nprops, plen = struct.unpack_from('<III', data, off)
        off += 12
    nlen = data[off]
    off += 1
    if end == 0:
        return None, off
    name = data[off:off + nlen].decode('ascii', 'replace')
    off += nlen
    props = []
    for _ in range(nprops):
        p, off = _prop(data, off)
        props.append(p)
    children = []
    while off < end:
        ch, off = _node(data, off, wide)
        if ch is None:
            break
        children.append(ch)
    return Node(name, props, children), end


def load(path):
    data = open(path, 'rb').read()
    assert data.startswith(b'Kaydara FBX Binary')
    ver = struct.unpack_from('<I', data, 23)[0]
    wide = ver >= 7500
    off, top = 27, []
    while off < len(data) - 13:
        n, off = _node(data, off, wide)
        if n is None:
            break
        top.append(n)
    return ver, Node('root', [], top)


def dump(n, depth=0, maxdepth=3, out=sys.stdout):
    if depth:
        out.write('  ' * (depth - 1) + repr(n) + '\n')
    if depth < maxdepth:
        for c in n.children:
            dump(c, depth + 1, maxdepth, out)


if __name__ == '__main__':
    ver, root = load(sys.argv[1])
    print('version', ver)
    dump(root, 0, int(sys.argv[2]) if len(sys.argv) > 2 else 3)
