#!/usr/bin/env python3
"""h264check.py TRACE REF.yuv W H: the pictures mp4play showed (TRACE
h264 lines: frame number and the CRC-32 of its luma) against ffmpeg's
frames of the same numbers."""
import sys, zlib
tr, ref, w, h = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
fs = w * h + 2 * ((w + 1) // 2) * ((h + 1) // 2)
d = open(ref, 'rb').read()
n = len(d) // fs
def luma(k):
    return zlib.crc32(d[k * fs:k * fs + w * h]) & 0xffffffff
shown = bad = 0
first = None
for line in open(tr):
    if not line.startswith('TRACE h264 frame'):
        continue
    f = line.split()
    k, v = int(f[3]), int(f[5], 16)
    shown += 1
    if k < 0 or k >= n or luma(k) != v:
        bad += 1
        if first is None:
            first = k
print('%d pictures shown, %d not the frame of their time' % (shown, bad) +
      (' (first: frame %d)' % first if bad else ''))
