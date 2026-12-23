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
"""rechunk.py IN OUT N: an AVI with its sound cut anew into chunks of N bytes,
whatever its frames are, as old programs wrote AC3 films (constant bit rate;
the stream header must give the byte rate: dwRate, dwScale 1, dwSampleSize 1,
which are set here)."""
import struct, sys

d = bytearray(open(sys.argv[1], 'rb').read())
n = int(sys.argv[3])
h = d.find(b'strh') + 8
while d[h:h + 4] != b'auds':
    h = d.find(b'strh', h) + 8
f = d.find(b'strf', h) + 8
rate = struct.unpack('<I', d[f + 8:f + 12])[0]
movi = d.find(b'movi')
i = movi + 4
video, sound = [], b''
while i + 8 <= len(d):
    tag, size = bytes(d[i:i + 4]), struct.unpack('<I', d[i + 4:i + 8])[0]
    if tag == b'idx1':
        break
    if tag[2:] == b'wb':
        sound += d[i + 8:i + 8 + size]
        atag = tag
    else:
        video.append((tag, bytes(d[i + 8:i + 8 + size])))
    i += 8 + size + (size & 1)
parts = [sound[k:k + n] for k in range(0, len(sound), n)]
struct.pack_into('<III', d, h + 20, 1, rate, 0)
struct.pack_into('<I', d, h + 32, len(sound))
struct.pack_into('<I', d, h + 44, 1)
struct.pack_into('<H', d, f + 12, 1)

chunks, k = [], 0
for j, v in enumerate(video):
    while k < len(parts) and k * len(video) <= j * len(parts):
        chunks.append((atag, parts[k]))
        k += 1
    chunks.append(v)
chunks += [(atag, p) for p in parts[k:]]
body, index = b'movi', b''
for tag, b in chunks:
    index += tag + struct.pack('<III', 0x10, len(body), len(b))
    body += tag + struct.pack('<I', len(b)) + b + (b'\0' if len(b) & 1 else b'')
f = bytes(d[:movi - 8]) + b'LIST' + struct.pack('<I', len(body)) + body + \
    b'idx1' + struct.pack('<I', len(index)) + index
open(sys.argv[2], 'wb').write(f[:4] + struct.pack('<I', len(f) - 8) + f[8:])
