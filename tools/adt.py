#!/usr/bin/env python3
"""Print an Apple device tree: adt.py FILE"""
import struct, sys
d = open(sys.argv[1], 'rb').read()
def node(p, depth):
    np, nc = struct.unpack_from('<II', d, p); p += 8
    props = []
    for _ in range(np):
        k = d[p:p+32].split(b'\0')[0].decode(); n = struct.unpack_from('<I', d, p+32)[0] & 0x7fffffff
        props.append((k, d[p+36:p+36+n])); p += 36 + ((n + 3) & ~3)
    name = dict(props).get('name', b'?').rstrip(b'\0').decode('latin1')
    print('  ' * depth + name + ' {')
    for k, v in props:
        s = v.rstrip(b'\0')
        t = repr(s.decode()) if s and all(32 <= c < 127 for c in s) and len(s) > 2 else v[:64].hex() + ('...' if len(v) > 64 else '')
        print('  ' * (depth + 1) + f'{k} = {t}')
    for _ in range(nc): p = node(p, depth + 1)
    print('  ' * depth + '}')
    return p
node(0, 0)
