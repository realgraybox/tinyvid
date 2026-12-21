#!/usr/bin/env python3
"""chunkcheck.py TRACE FILE: the video frames as the player put them
together (TRACE chunk lines: size and CRC-32) against ffmpeg's packets
of the same file, frame for frame."""
import subprocess, sys
tr, f = sys.argv[1], sys.argv[2]
out = subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_packets',
      '-show_data_hash', 'crc32', '-of', 'compact=p=0', f]).decode().splitlines()
ref = []
for line in out:
    kv = dict(x.split('=', 1) for x in line.split('|') if '=' in x)
    ref.append((int(kv['size']), kv['data_hash'].split(':')[1].lower()))
got = {}
for line in open(tr):
    if line.startswith('TRACE chunk '):
        w = line.split()
        got[int(w[2])] = (int(w[4]), w[6])
bad = [i for i, v in got.items() if i >= len(ref) or ref[i] != v]
print('%d frames read, %d not as ffmpeg\'s packet (of %d)' % (len(got), len(bad), len(ref)) +
      (' (first: %d)' % min(bad) if bad else ''))
