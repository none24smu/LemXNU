#!/usr/bin/env python3
"""Make a case-sensitive HFS+ (HFSX) image from a folder, in one pass and without root.
mkhfs.py SRC OUT [--manifest M.tsv] [--free MB] [--label NAME] [--overlay DIR]... [--skip REGEX] [--only REGEX]
Manifest lines: mode(octal) uid gid size path (tools/extract_rootfs.py). Files not in it: root:wheel, the mode on disk.
An overlay's files replace or add to SRC's; owner root:wheel."""
import argparse, os, re, stat, struct, sys, time, unicodedata, uuid
ap = argparse.ArgumentParser(); ap.add_argument('src'); ap.add_argument('out'); ap.add_argument('--manifest'); ap.add_argument('--free', type=int, default=16)
ap.add_argument('--label', default='LEMX'); ap.add_argument('--overlay', action='append', default=[]); ap.add_argument('--skip'); ap.add_argument('--only'); a = ap.parse_args()
BS = 4096; NODE = 8192; NOW = int(time.time()) + 2082844800
meta = {}
if a.manifest:
    for l in open(a.manifest):
        m, u, g, s, p = l.rstrip('\n').split('\t', 4); meta[p] = (int(m, 8), int(u), int(g))
tree = {}       # path -> (kind, disk path, mode, uid, gid)
def scan(top, owned):
    for d, ds, fs in os.walk(top):
        r = os.path.relpath(d, top); r = '' if r == '.' else r
        for n in list(ds) + fs:
            q = os.path.join(d, n); p = f'{r}/{n}' if r else n
            if (a.skip and owned and re.search(a.skip, p)) or (a.only and owned and not re.search(a.only, p)):
                if n in ds: ds.remove(n)
                continue
            st = os.lstat(q); k = 'l' if stat.S_ISLNK(st.st_mode) else 'd' if stat.S_ISDIR(st.st_mode) else 'f'
            if k == 'l' and n in ds: ds.remove(n)
            if not owned and k == 'd' and p in tree: continue       # the folder is there already, with its owner and mode
            m, u, g = meta.get(p, (st.st_mode & 0o7777, 0, 0)) if owned else (st.st_mode & 0o7777, 0, 0)
            tree[p] = (k, q, m & 0o7777, u, g)
scan(a.src, True)
for o in a.overlay: scan(o, False)
nxt = 16; ids = {'': 2}
for p in sorted(tree): ids[p] = nxt; nxt += 1
u16 = lambda s: unicodedata.normalize('NFD', s.replace(':', '/')).encode('utf-16-be')
def ustr(s): b = u16(s); return struct.pack('>H', len(b) // 2) + b

# --- where the files' data goes: one extent each, after the metadata
files = []; sizes = {}
for p, (k, q, *_r) in tree.items():
    if k == 'f': sizes[p] = os.path.getsize(q)
    elif k == 'l': sizes[p] = len(os.readlink(q).encode())
val = {}; nf = nd = 0
for p, t in tree.items():
    par = os.path.dirname(p); val[par] = val.get(par, 0) + 1
    if t[0] == 'd': nd += 1
    else: nf += 1
blk = lambda n: (n + BS - 1) // BS
data = sum(blk(s) for s in sizes.values())
ncat = (nf + nd + 1) * 2
catnodes = int(ncat * 330 / NODE * 1.15) + ncat // 12 + 64
catnodes = (catnodes + 128 + 255) // 256 * 256      # room to spare: a file more must not move all the others (tools/put-system.py sends what changed)
catb = catnodes * NODE // BS; catb = (catb + 1) & ~1
total = 0
for _ in range(3): total = 1 + blk(total // 8 + 1) + 2 * 64 + catb + data + a.free * 256 + 1
bmb = blk(total // 8 + 1); at = 1; bm0 = at; at += bmb; ext0 = at; at += 64; att0 = at; at += 64; cat0 = at; at += catb
where = {}
for p in sorted(sizes, key=lambda p: ids[p]):
    n = blk(sizes[p]); where[p] = (at if n else 0, n); at += n
used = at; assert used < total

def fork(size, start, n): return struct.pack('>QII', size, 0, n) + struct.pack('>II', start, n) + bytes(56)
def bsd(uid, gid, mode, special=1): return struct.pack('>IIBBHI', uid, gid, 0, 0, mode, special)
recs = []
def add(cnid_parent, name, body): k = struct.pack('>I', cnid_parent) + ustr(name); recs.append(((cnid_parent, u16(name)), struct.pack('>H', len(k)) + k, body))
def folder(cnid, valence, uid, gid, mode): return struct.pack('>hHII5I', 1, 0, valence, cnid, NOW, NOW, NOW, NOW, 0) + bsd(uid, gid, 0o040000 | mode, 0) + bytes(16 + 16) + struct.pack('>II', 0, 0)
def thread(kind, parent, name): return struct.pack('>hhI', kind, 0, parent) + ustr(name)
add(1, a.label, folder(2, val.get('', 0), 0, 0, 0o755)); recs.append(((2, b''), struct.pack('>HIH', 6, 2, 0), thread(3, 1, a.label)))
for p, (k, q, m, u, g) in tree.items():
    par, name = os.path.split(p); c = ids[p]
    if k == 'd': add(ids[par], name, folder(c, val.get(p, 0), u, g, m))
    else:
        s, n = where[p]
        info = b'slnkrhap' + bytes(8) if k == 'l' else bytes(16)
        add(ids[par], name, struct.pack('>hHII5I', 2, 2, 0, c, NOW, NOW, NOW, NOW, 0) + bsd(u, g, (0o120000 if k == 'l' else 0o100000) | m) + info + bytes(16) + struct.pack('>II', 0, 0) + fork(sizes[p], s, n) + fork(0, 0, 0)[:16] + bytes(64))
    recs.append(((c, b''), struct.pack('>HIH', 6, c, 0), thread(3 if k == 'd' else 4, ids[par], name)))
recs.sort(key=lambda r: r[0])

def btree(records, nodes, maxkey, attrs, cmp):
    out = {}; level = []; free = 1
    def emit(kind, height, items):
        nonlocal free
        n = free; free += 1; out[n] = [kind, height, items, 0, 0]; return n
    def pack(kind, height, items):
        made = []; cur = []; size = 14 + 2
        for key, body in items:
            r = key + bytes(len(key) & 1) + body; r += bytes(len(r) & 1)
            if size + len(r) + 2 > NODE: made.append((cur[0][0], emit(kind, height, [x[1] for x in cur]))); cur = []; size = 16
            cur.append((key, r)); size += len(r) + 2
        if cur: made.append((cur[0][0], emit(kind, height, [x[1] for x in cur])))
        for i, (_, n) in enumerate(made): out[n][3] = made[i+1][1] if i + 1 < len(made) else 0; out[n][4] = made[i-1][1] if i else 0
        return made
    depth = root = first = last = 0
    if records:
        level = pack(-1, 1, records); depth = 1; first, last = level[0][1], level[-1][1]
        while len(level) > 1: depth += 1; level = pack(0, depth, [(k, struct.pack('>I', n)) for k, n in level])
        root = level[0][1]
    # the header node, and map nodes when the tree has more nodes than its bitmap covers
    inhead = (NODE - 14 - 106 - 128 - 8) * 8; maps = []
    rest = nodes - inhead
    while rest > 0: maps.append(free); free += 1; rest -= (NODE - 14 - 6) * 8
    assert free <= nodes, f'catalog too small: {free} > {nodes}'
    bits = bytearray(max(nodes, inhead) // 8 + NODE)
    for i in range(free): bits[i // 8] |= 0x80 >> (i % 8)
    def node(kind, height, items, f, b):
        r = bytearray(NODE); struct.pack_into('>IIbBHH', r, 0, f, b, kind, height, len(items), 0); o = 14
        for i, x in enumerate(items): r[o:o+len(x)] = x; struct.pack_into('>H', r, NODE - 2 * (i + 1), o); o += len(x)
        struct.pack_into('>H', r, NODE - 2 * (len(items) + 1), o); return bytes(r)
    head = struct.pack('>HIIIIHHIIHIBBI', depth, root, len(records), first, last, NODE, maxkey, nodes, nodes - free, 0, nodes * NODE, 0, cmp, attrs) + bytes(64)
    img = bytearray(nodes * NODE); img[:NODE] = node(1, 0, [head, bytes(128), bytes(bits[:inhead // 8])], maps[0] if maps else 0, 0)
    o = inhead // 8
    for i, n in enumerate(maps): img[n*NODE:(n+1)*NODE] = node(2, 0, [bytes(bits[o:o + NODE - 20])], maps[i+1] if i + 1 < len(maps) else 0, 0); o += NODE - 20
    for n, (k, h, items, f, b) in out.items(): img[n*NODE:(n+1)*NODE] = node(k, h, items, f, b)
    return img
cat = btree([(k, b) for _, k, b in recs], catb * BS // NODE, 516, 6, 0xBC)
ext = btree([], 32, 10, 2, 0); att = btree([], 32, 266, 6, 0)
bm = bytearray(bmb * BS)
for i in range(used): bm[i // 8] |= 0x80 >> (i % 8)
for i in range(total - 1, total): bm[i // 8] |= 0x80 >> (i % 8)
for i in range(total, bmb * BS * 8): bm[i // 8] |= 0
vh = struct.pack('>2sHI4sI4I2I5I2IIQ', b'HX', 5, 0x100, b'10.0', 0, NOW, NOW, 0, NOW, nf, nd, BS, total, total - used - 1, used, 65536, 65536, nxt, 1, 1) + bytes(24) + uuid.uuid4().bytes[:8]
vh += fork(bmb * BS, bm0, bmb) + fork(64 * BS, ext0, 64) + fork(catb * BS, cat0, catb) + fork(64 * BS, att0, 64) + bytes(80); assert len(vh) == 512, len(vh)
with open(a.out, 'wb') as f:
    f.truncate(total * BS); f.seek(1024); f.write(vh); f.seek(total * BS - 1024); f.write(vh)
    for o, x in ((bm0, bm), (ext0, ext), (att0, att), (cat0, cat)): f.seek(o * BS); f.write(x)
    for p, (s, n) in where.items():
        if not n: continue
        f.seek(s * BS)
        if tree[p][0] == 'l': f.write(os.readlink(tree[p][1]).encode()); continue
        with open(tree[p][1], 'rb') as i:
            while x := i.read(1 << 22): f.write(x)
print(f'{a.out}: {total * BS / 1e6:.0f} MB, {nf} files, {nd} folders')
