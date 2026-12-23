#!/usr/bin/env python3
"""Names for the addresses of UCRASH lines (stdin), from the shared cache: symbols by image. ucrash.py [NAME-FILTER]"""
import bisect, mmap, re, struct, sys
from pathlib import Path
W = Path(__file__).resolve().parent.parent
f = open(W / 'rootfs/System/Library/Caches/com.apple.dyld/dyld_shared_cache_armv7k', 'rb'); m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
mo, mc, io, ic = struct.unpack_from('<4I', m, 16); maps = [struct.unpack_from('<QQQII', m, mo + 32 * i) for i in range(mc)]
def off(a):
    for va, sz, fo, _, _ in maps:
        if va <= a < va + sz: return a - va + fo
def cs(o): return m[o:m.find(b'\0', o)].decode('latin1')
imgs = sorted((struct.unpack_from('<Q', m, io + 32 * i)[0], cs(struct.unpack_from('<I', m, io + 32 * i + 24)[0])) for i in range(ic))
# the cache's own table of the local symbols it took out of the images
lo, ls = struct.unpack_from('<QQ', m, 72); loc = {}
if lo:
    no, nc, so, ss, eo, ec = struct.unpack_from('<6I', m, lo)
    for i in range(ec): d, st, n = struct.unpack_from('<3I', m, lo + eo + 12 * i); loc[d] = (st, n)
cache = {}
def syms(base):
    if base in cache: return cache[base]
    o = off(base); r = []; p = o + 28
    for _ in range(struct.unpack_from('<I', m, o + 16)[0]):
        c, s = struct.unpack_from('<II', m, p)
        if c == 2:
            sy, n, st, _ = struct.unpack_from('<4I', m, p + 8)
            for i in range(n):
                x, t, se, d, v = struct.unpack_from('<IBBHI', m, sy + 12 * i)
                if t & 0xe == 0xe and not t & 0xe0: r.append((v & ~1, cs(st + x)))
        p += s
    if o in loc:
        for i in range(*[loc[o][0], sum(loc[o])]):
            x, t, se, d, v = struct.unpack_from('<IBBHI', m, lo + no + 12 * i)
            if t & 0xe == 0xe: r.append((v & ~1, cs(lo + so + x)))
    r.sort(); cache[base] = r; return r
def name(a):
    a &= ~1; i = bisect.bisect_right(imgs, (a, '\xff')) - 1
    if i < 0 or off(a) is None or a >= maps[0][0] + maps[0][1]: return f'{a:08x}'
    s = syms(imgs[i][0]); k = bisect.bisect_right(s, (a, '\xff')) - 1
    return f'{imgs[i][1].split("/")[-1]}`' + (f'{s[k][1]}+{a - s[k][0]:#x}' if k >= 0 else f'{a:08x}')
if __name__ == '__main__':
    seen = set()
    for l in sys.stdin:
        if 'UCRASH' not in l: continue
        h = re.search(r'UCRASH slide=(\w+) (.*?)\[(\d+)\] (exception.*?) pc (\w+) lr (\w+) (.*?):(.*)', l)
        if not h or (len(sys.argv) > 1 and sys.argv[1] not in h[2]): continue
        sl = int(h[1], 16); fr = [h[5], h[6]] + h[8].split(); key = (h[2], h[4][:16], len(fr))
        if key in seen: continue
        seen.add(key); print(f'== {h[2]} {h[4]} {h[7]}')
        for a in fr: print('     ', name(int(a, 16) - sl) if int(a, 16) > 0x10000000 else a)
