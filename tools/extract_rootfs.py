#!/usr/bin/env python3
"""Unpack the watchOS root filesystem from an OTA zip (payloadv2, pbzx + entry stream).

extract_rootfs.py OTA.zip OUTDIR MANIFEST.tsv
Owners need root to apply, so uid/gid/mode are recorded in MANIFEST.tsv instead.
Paths are confined to OUTDIR; nothing from the archive is executed.
"""
import collections, lzma, os, re, struct, sys, zipfile

def pbzx(f):
    assert f.read(4) == b'pbzx'
    f.read(8)
    while True:
        h = f.read(16)
        if len(h) < 16:
            return
        u, c = struct.unpack('>QQ', h)
        d = f.read(c)
        assert len(d) == c, 'truncated pbzx chunk'
        yield lzma.decompress(d) if d[:6] == b'\xfd7zXZ\0' else d

class Stream:
    def __init__(s, it): s.it, s.b, s.p = it, b'', 0
    def some(s, n):
        while s.p >= len(s.b):
            s.b, s.p = next(s.it, None), 0
            if s.b is None:
                s.b = b''
                return b''
        d = s.b[s.p:s.p + n]; s.p += len(d)
        return d
    def read(s, n):
        o = []
        while n:
            d = s.some(n)
            if not d: break
            o.append(d); n -= len(d)
        return b''.join(o)

def main(z, out, man):
    z = zipfile.ZipFile(z)
    out = os.path.realpath(out)
    names = sorted(n for n in z.namelist() if re.fullmatch(r'AssetData/payloadv2/payload\.\d{3}', n))
    kinds, total = collections.Counter(), 0
    with open(man, 'w') as m:
        for n in names:
            s = Stream(pbzx(z.open(n)))
            while True:
                h = s.read(30)
                if not h: break
                if len(h) != 30 or h[0] != 0x10:
                    sys.exit(f'{n}: bad entry header {h.hex()}')
                kind = h[1]
                size, = struct.unpack('>I', h[6:10])
                nl, uid, gid, mode = struct.unpack('>4H', h[22:30])
                name = s.read(nl).decode()
                p = os.path.normpath(os.path.join(out, name))
                if os.path.commonpath([out, os.path.realpath(os.path.dirname(p))]) != out:
                    sys.exit(f'unsafe path {name!r}')
                fmt = mode & 0o170000
                kinds[(kind, oct(fmt))] += 1
                m.write(f'{mode:o}\t{uid}\t{gid}\t{size}\t{name}\n')
                if fmt == 0o040000:
                    os.makedirs(p, exist_ok=True)
                elif fmt == 0o120000:
                    t = s.read(size).decode()
                    if os.path.lexists(p): os.unlink(p)
                    os.symlink(t, p)
                else:
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    if os.path.islink(p): os.unlink(p)
                    with open(p, 'wb') as f:
                        left = size
                        while left:
                            d = s.some(left)
                            if not d: sys.exit(f'truncated {name}')
                            f.write(d); left -= len(d)
                    os.chmod(p, (mode & 0o777) | 0o600)
                    total += size
            print(n, 'ok', flush=True)
    print(dict(kinds), total, 'bytes')

main(*sys.argv[1:])
