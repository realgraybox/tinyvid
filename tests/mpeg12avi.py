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
"""mpeg12avi.py M12DUMP FILM.m2v TRACE [PERIOD]: MPEG-1/2 in AVI: is each picture
aviplay-sim showed (TRACE: its stderr) the one the decoder alone gives for that
frame of FILM, the same video without the AVI file? PERIOD: every PERIODth
chunk of the AVI is empty (a dropped frame), so its frame f is frame
f - f // PERIOD of FILM."""
import re, subprocess, sys, zlib

dump, film, trace = sys.argv[1:4]
period = int(sys.argv[4]) if len(sys.argv) > 4 else 0
p = subprocess.run([dump, '-i', film, '/dev/stdout'], capture_output=True)
w, h = map(int, re.search(rb'MPEG-\d (\d+)x(\d+)', p.stderr).groups())
size = w * h + 2 * ((w + 1) // 2) * ((h + 1) // 2)
want = [zlib.crc32(p.stdout[i:i + w * h]) for i in range(0, len(p.stdout), size)]
got = [(int(m[1]), int(m[2], 16)) for m in
       re.finditer(r'TRACE h264 frame (-?\d+) luma (\w+)', open(trace, errors='replace').read())]
bad = [f for f, c in got if not 0 <= (g := f - f // period if period else f) < len(want) or want[g] != c]
print('%d pictures shown (%s..%s of %d): %d not the frame of their time%s' %
      (len(got), got[0][0] if got else '-', got[-1][0] if got else '-', len(want), len(bad),
       '  WRONG %s' % bad[:5] if bad or not got else ''))
