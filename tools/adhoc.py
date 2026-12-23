#!/usr/bin/env python3
"""Ad hoc code signature for a thin 32-bit Mach-O of ours: adhoc.py FILE [IDENTIFIER] [entitlements.plist]"""
import hashlib, struct, sys, os
f = sys.argv[1]; ident = (sys.argv[2] if len(sys.argv) > 2 else os.path.basename(f)).encode() + b'\0'
ent = open(sys.argv[3], 'rb').read() if len(sys.argv) > 3 else None
d = bytearray(open(f, 'rb').read()); assert struct.unpack_from('<I', d)[0] == 0xfeedface
n, sz = struct.unpack_from('<II', d, 16); p = 28; le = text = None; first = len(d)
for _ in range(n):
    c, s = struct.unpack_from('<II', d, p); assert c != 0x1d, 'signed already'
    if c == 1:
        name = d[p+8:p+24].rstrip(b'\0')
        if name == b'__LINKEDIT': le = p
        if name == b'__TEXT': text = struct.unpack_from('<II', d, p + 32)
        for i in range(struct.unpack_from('<I', d, p + 48)[0]):
            o = struct.unpack_from('<I', d, p + 56 + 68 * i + 40)[0]
            if o: first = min(first, o)
    p += s
assert p + 16 <= first, 'no room for a load command'
d += bytes(-len(d) % 16); code = len(d); PAGE = 4096; slots = (code + PAGE - 1) // PAGE
blob = lambda magic, body: struct.pack('>II', magic, 8 + len(body)) + body
req = blob(0xfade0c01, struct.pack('>I', 0)); entb = blob(0xfade7171, ent) if ent else None
special = 5 if ent else 2; hashes = 44 + 8 + len(ident) + special * 32; cdlen = hashes + slots * 32
size = 12 + 8 * (4 if ent else 3) + cdlen + len(req) + (len(entb) if ent else 0) + 8; size += -size % 16
struct.pack_into('<4I', d, p, 0x1d, 16, code, size); struct.pack_into('<II', d, 16, n + 1, sz + 16)
fo = struct.unpack_from('<I', d, le + 32)[0]; fs = code + size - fo; struct.pack_into('<I', d, le + 36, fs); struct.pack_into('<I', d, le + 28, (fs + 0x3fff) & ~0x3fff)
H = lambda b: hashlib.sha256(b).digest()
sp = {2: H(req)}
if ent: sp[5] = H(entb)
cd = struct.pack('>9I4BI', 0xfade0c02, cdlen, 0x20400, 2, hashes, 88, special, slots, code, 32, 2, 0, 12, 0) + struct.pack('>IIIQ', 0, 0, 0, 0) + struct.pack('>QQQ', text[0], text[1], 1)
idoff = len(cd); hashes = idoff + len(ident) + special * 32; cdlen = hashes + slots * 32
cd = bytearray(cd); struct.pack_into('>I', cd, 4, cdlen); struct.pack_into('>II', cd, 16, hashes, idoff)
# the final size, then the header is fixed and can be hashed
parts = [(0, None), (2, req)] + ([(5, entb)] if ent else []) + [(0x10000, blob(0xfade0b01, b''))]
size = 12 + 8 * len(parts) + cdlen + sum(len(x) for _, x in parts if x); size += -size % 16
struct.pack_into('<I', d, p + 12, size); fs = code + size - fo; struct.pack_into('<I', d, le + 36, fs); struct.pack_into('<I', d, le + 28, (fs + 0x3fff) & ~0x3fff)
cd += ident + b''.join(sp.get(i, bytes(32)) for i in range(special, 0, -1)) + b''.join(H(bytes(d[i:min(i + PAGE, code)])) for i in range(0, code, PAGE)); assert len(cd) == cdlen
idx = b''; body = b''; o = 12 + 8 * len(parts)
for k, x in parts: x = bytes(cd) if x is None else x; idx += struct.pack('>II', k, o); body += x; o += len(x)
sig = struct.pack('>III', 0xfade0cc0, o, len(parts)) + idx + body
open(f, 'wb').write(bytes(d) + sig + bytes(size - len(sig)))
