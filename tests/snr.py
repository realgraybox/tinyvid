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
#
# How close a player's sound (SIM_DUMP of aviplay-sim / mpegplay-sim:
# stereo 16-bit) is to ffmpeg's decoding of the same file (16-bit, mono
# or stereo: snr.py DUMP REF REF_CHANNELS). Prints the signal-to-noise
# ratio in dB over the shorter of the two; lossless decoders give > 100,
# a different but good decoder (another AC3 mixdown, ADPCM rounding) 15-60.
import sys, array, math
a = array.array('h', open(sys.argv[1], 'rb').read())
b = array.array('h', open(sys.argv[2], 'rb').read())
if sys.byteorder == 'big':
    a.byteswap(); b.byteswap()
if sys.argv[3] == '1':
    b = array.array('h', (v for v in b for _ in (0, 1)))
n = min(len(a), len(b))
sig = sum(v * v for v in b[:n]) / max(n, 1)
err = sum((x - y) * (x - y) for x, y in zip(a[:n], b[:n])) / max(n, 1)
print("%d of %d frames, SNR %.0f dB" % (len(a) // 2, len(b) // 2,
      10 * math.log10(max(sig, 1) / max(err, 1e-6))))
