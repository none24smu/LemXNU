#!/usr/bin/env python3
"""A raw screen as a picture of the round panel: shot.py RAW PNG"""
import sys, zlib, struct
d = open(sys.argv[1], 'rb').read(); w = h = 640; px = bytearray(); lit = 0
for y in range(h):
    px.append(0)
    for x in range(w):
        i = (y * w + x) * 4
        if (x - 320) ** 2 + (y - 320) ** 2 < 320 ** 2: px += bytes((d[i+2], d[i+1], d[i])); lit += any(d[i:i+3])
        else: px += b'\x30\x30\x38'
c = lambda t, b: struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
open(sys.argv[2], 'wb').write(b'\x89PNG\r\n\x1a\n' + c(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + c(b'IDAT', zlib.compress(bytes(px))) + c(b'IEND', b''))
print(sys.argv[2], 'lit pixels', lit)
