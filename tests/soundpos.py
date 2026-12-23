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
"""soundpos.py DUMP WHOLE SECONDS: where in WHOLE (the film's sound from its
start, stereo 16-bit) the sound DUMP begins that a player gave from SECONDS
on; prints how far off it is, at 48 kHz."""
import sys, numpy as np

x, r = (np.fromfile(f, '<i2')[:].reshape(-1, 2).astype(float).sum(1) for f in sys.argv[1:3])
t = round(float(sys.argv[3]) * 48000)
w, n = 4800, 16384                  # searched: 100 ms either way
y, seg = x[:n], r[t - w:t + w + n]
size = 2 * (n + len(seg))
c = np.fft.irfft(np.fft.rfft(seg, size) * np.conj(np.fft.rfft(y, size)))[:2 * w + 1]
k = int(np.argmax(c))
z = seg[k:k + n]
like = (z @ y) / np.sqrt((z @ z) * (y @ y) + 1e-9)
print("%s s: %+.2f ms, likeness %.3f%s" % (sys.argv[3], (k - w) / 48, like,
      "" if k == w and like > 0.99 else "  WRONG"))
