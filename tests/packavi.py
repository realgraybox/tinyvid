#!/usr/bin/env python3
# Copyright (C) 2026 M. Glargaard, aka graybox
#
# This software is provided "as-is", without any express or implied
# warranty. In no event will the authors be held liable for any damages
# arising from the use of this software.
#
# Permission is granted to anyone to use this software for any purpose,
# including commercial applications, and to alter it and redistribute it
# freely, subject to the following restrictions:
#
# 1. The origin of this software must not be misrepresented; you must not
#    claim that you wrote the original software. If you use this software
#    in a product, an acknowledgment in the product documentation would
#    be appreciated but is not required.
#
# 2. Altered source versions must be plainly marked as such, and must not
#    be misrepresented as being the original software.
#
# 3. This notice may not be removed or altered from any source distribution.
#
"""packavi.py IN OUT: an MPEG-4 AVI with single B-frames, packed as DivX and
Xvid for Windows write them: a P-frame and the B-frame shown before it in one
chunk, then a placeholder (a frame that says "not coded"), and the encoder's
name in the stream saying so ("p")."""
import struct, sys

d = open(sys.argv[1], 'rb').read()
VOP = b'\0\0\1\xb6'


def vop_type(b):                    # 0 I, 1 P, 2 B; -1: none
    k = b.find(VOP)
    return b[k + 4] >> 6 if k >= 0 else -1


movi = d.find(b'movi')
i = movi + 4
chunks = []
while i + 8 <= len(d):
    tag, n = d[i:i + 4], struct.unpack('<I', d[i + 4:i + 8])[0]
    if tag == b'idx1':
        break
    chunks.append((tag, d[i + 8:i + 8 + n]))
    i += 8 + n + (n & 1)

at = [k for k, c in enumerate(chunks) if c[0] == b'00dc']
v = [chunks[k][1] for k in at]
v[0] = v[0].replace(VOP, b'\0\0\1\xb2DivX503b1393p' + VOP, 1)
out = []
k = 0
while k < len(v):
    if k + 1 < len(v) and vop_type(v[k]) != 2 and vop_type(v[k + 1]) == 2:
        out += [v[k] + v[k + 1], VOP + b'\x53\0\0\x01']
        k += 2
    else:
        out.append(v[k])
        k += 1
for k, b in zip(at, out):
    chunks[k] = (b'00dc', b)

body, index = b'movi', b''
for tag, b in chunks:
    key = 0x10 if tag != b'00dc' or vop_type(b) == 0 else 0
    index += tag + struct.pack('<III', key, len(body), len(b))
    body += tag + struct.pack('<I', len(b)) + b + (b'\0' if len(b) & 1 else b'')
f = d[:movi - 8] + b'LIST' + struct.pack('<I', len(body)) + body + \
    b'idx1' + struct.pack('<I', len(index)) + index
open(sys.argv[2], 'wb').write(f[:4] + struct.pack('<I', len(f) - 8) + f[8:])
