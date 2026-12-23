#!/usr/bin/env python3
"""Unwrap an IM4P (and LZFSE/LZSS if compressed): im4p.py IN OUT"""
import sys
from pyimg4 import IM4P, Compression
i = IM4P(open(sys.argv[1], 'rb').read())
p = i.payload
if getattr(p, 'encrypted', False):
    sys.exit('payload is encrypted')
if p.compression != Compression.NONE:
    p.decompress()
d = p.output().data
open(sys.argv[2], 'wb').write(d)
print(i.fourcc, i.description, len(d), 'bytes, magic', d[:4].hex())
