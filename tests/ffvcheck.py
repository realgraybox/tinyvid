#!/usr/bin/env python3
"""ffvcheck.py TRACE FILE [LUMA]: the pictures a player showed (TRACE h264 lines:
the luma's CRC-32 and the time it was shown at) against ffmpeg's decoding
of FILE: each picture must be one of ffmpeg's, shown at that picture's own
time (its frame on the frame rate's grid, where the players put ASF's
millisecond times), and each of ffmpeg's pictures in the
part played must be shown. LUMA: the pictures' luma planes in display order as
another decoder gave them (FFmpeg 0.6/0.7, which decode some streams a
little differently from today's), to check the times alone.
FFV_IDCT=simple: ffmpeg decodes with that inverse DCT, in C, as tinyvid's
FFmpeg does (ffmpeg takes Xvid's for Xvid files). FFV_SHIFT=1: the player
shows each picture a frame earlier than ffmpeg does (AVI files with
B-frames), and one more at the end, which ffmpeg leaves out."""
import os, subprocess, sys, zlib
tr, f = sys.argv[1], sys.argv[2]
info = subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                                'stream=width,height,r_frame_rate', '-of', 'csv=p=0', f]).decode().strip().split(',')
w, h = int(info[0]), int(info[1])
num, den = info[2].split('/')
fps = float(num) / float(den)
pts = [float(x) for x in subprocess.check_output(
    ['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'frame=best_effort_timestamp_time',
     '-of', 'csv=p=0', f]).decode().split() if x not in ('', 'N/A')]
if len(sys.argv) > 3:
    d = open(sys.argv[3], 'rb').read()
    fs = w * h
else:
    idct = os.environ.get('FFV_IDCT')
    opts = ['-cpuflags', '0', '-flags', '+bitexact', '-idct', idct] if idct else []
    d = subprocess.check_output(['ffmpeg', '-v', 'error'] + opts + ['-i', f, '-fps_mode', 'passthrough',
                                 '-f', 'rawvideo', '-pix_fmt', 'yuv420p', '-'])
    fs = w * h * 3 // 2
n = min(len(d) // fs, len(pts))
ref = [(pts[k], zlib.crc32(d[k * fs:k * fs + w * h]) & 0xffffffff) for k in range(n)]
t0 = int(os.environ.get('FFV_SHIFT', '0')) / fps    # (ASF: both count from the file's start)
shown = []
for line in open(tr):
    if line.startswith('TRACE h264 frame') and ' pts ' in line:
        a = line.split()
        shown.append((float(a[7]), int(a[5], 16)))
bad = wrong_time = 0
seen = set()
for t, c in shown:
    k = [i for i, r in enumerate(ref) if r[1] == c]
    if not k:
        bad += 1
        continue
    best = min(k, key=lambda i: abs(ref[i][0] - t0 - t))
    seen.add(best)
    if round((ref[best][0] - t0) * fps) != round(t * fps):
        wrong_time += 1
if seen:
    lo, hi = min(seen), max(seen)
    missing = sum(1 for i in range(lo, hi + 1) if i not in seen)
else:
    lo = hi = missing = 0
print('%d pictures shown (%d..%d of ffmpeg\'s %d): %d not one of ffmpeg\'s, %d at another time, %d missing between'
      % (len(shown), lo, hi, n, bad, wrong_time, missing))
