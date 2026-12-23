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
"""damage.py IN OUT SEED: an AVI with damaged video: bits flipped, bytes
overwritten in the video chunks (their sizes and the index stay right).
The same SEED gives the same damage."""
import random, struct, sys

d = bytearray(open(sys.argv[1], 'rb').read())
r = random.Random(int(sys.argv[3]))
i = d.find(b'movi') + 4
while i + 8 <= len(d) and d[i:i + 4] != b'idx1':
    n = struct.unpack('<I', d[i + 4:i + 8])[0]
    if d[i:i + 3] == b'00d' and n and r.random() < 0.5:
        for _ in range(r.choice([1, 2, 5, 20])):
            k = i + 8 + r.randrange(n if r.random() < 0.7 else min(n, 40))
            d[k] = d[k] ^ 1 << r.randrange(8) if r.random() < 0.8 else r.randrange(256)
    i += 8 + n + (n & 1)
open(sys.argv[2], 'wb').write(d)
