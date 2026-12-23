#!/usr/bin/env python3
"""Find flattened device trees in a boot image, unpacking gzip members: extract_dtb.py BOOT OUTPREFIX"""
import struct, sys, zlib
b = open(sys.argv[1], 'rb').read()
blobs = [('raw', b)]
p = -1
while (p := b.find(b'\x1f\x8b\x08', p + 1)) >= 0:
    try: blobs.append((f'gz@{p:#x}', zlib.decompressobj(31).decompress(b[p:])))
    except zlib.error: pass
n = 0
for tag, d in blobs:
    p = -1
    while (p := d.find(b'\xd0\x0d\xfe\xed', p + 1)) >= 0:
        size, off_s, off_str, _, ver = struct.unpack('>5I', d[p+4:p+24])
        if 1000 < size <= len(d) - p and ver == 17:
            open(f'{sys.argv[2]}{n}.dtb', 'wb').write(d[p:p+size]); print(tag, hex(p), size); n += 1
sys.exit(0 if n else 'no device tree found')
