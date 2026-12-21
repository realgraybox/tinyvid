#!/usr/bin/env python3
"""ptscheck.py TRACE FILE [FROM]: the times the player showed pictures at
(TRACE pts lines) against the video's own times (ffprobe: the packets'
presentation times), on the frame grid. For files that skip frames
(ASF): each picture must be at its time, none in the gaps."""
import subprocess, sys
tr, f = sys.argv[1], sys.argv[2]
start = float(sys.argv[3]) if len(sys.argv) > 3 else 0
fps = eval(subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
       'stream=r_frame_rate', '-of', 'csv=p=0', f]).decode().strip())
out = subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
      'packet=pts_time', '-of', 'csv=p=0', f]).decode().split()
want = sorted({round(float(t) * fps) for t in out if t not in ('', 'N/A')})
shown = []
for line in open(tr):
    if line.startswith('TRACE pts='):
        shown.append(round(float(line.split()[1][4:]) * fps))
shown = sorted(set(shown))
if not shown:
    print('no pictures shown'); sys.exit()
lo, hi = shown[0], shown[-1]
exp = [k for k in want if lo <= k <= hi]
missing = [k for k in exp if k not in set(shown)]
extra = [k for k in shown if k not in set(want)]
print('%d pictures shown (frames %d..%d): %d at no frame of the file, %d of the file\'s frames there not shown'
      % (len(shown), lo, hi, len(extra), len(missing)) + (' (first extra %d)' % extra[0] if extra else ''))
