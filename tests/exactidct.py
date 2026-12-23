#!/usr/bin/env python3
"""How far is the decoder from one with a mathematically exact inverse DCT?

  exactidct.py workdir file...

Builds mpeg12dec.c as it is and with its inverse DCT replaced by annex A's
formula in double (rounded as annex A says), and compares both, and ffmpeg's
"simple" one with the exact one too. A test that doesn't depend on another
decoder's rounding. Same license as mpeg12dec.c.
"""
import os, subprocess, sys
import numpy as np
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
from compare import probe, psnr
work, files = sys.argv[1], sys.argv[2:]
s = open(here + '/../mpeg12dec.c').read()
call = 'if (flat(F, n))'
assert s.count(call) == 1
s = s.replace(call, 'if (1) exact(F, dst, st, s->mode.intra); else if (flat(F, n))')
mark = 'static int read_vector('
i = s.rindex('/* motion_vector(r, s)', 0, s.index(mark))
s = s[:i] + r'''
#include <math.h>
static void exact(int16_t *F, uint8_t *dst, int stride, int intra)
{
    static double K[8][8];
    double t[64], v;
    int x, y, u;
    if (K[0][0] == 0)
        for (u = 0; u < 8; u++)
            for (x = 0; x < 8; x++)
                K[u][x] = (u ? 0.5 : 0.5 * sqrt(0.5)) * cos((2 * x + 1) * u * 3.14159265358979323846 / 16);
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            for (v = 0, u = 0; u < 8; u++)
                v += K[u][x] * F[8 * y + u];
            t[8 * y + x] = v;
        }
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            for (v = 0, u = 0; u < 8; u++)
                v += K[u][y] * t[8 * u + x];
            v = v < 0 ? -floor(-v + 0.5 + 1e-9) : floor(v + 0.5 + 1e-9);
            dst[y * stride + x] = (uint8_t)clip((intra ? 0 : dst[y * stride + x]) + (int)v);
        }
    memset(F, 0, 64 * sizeof(*F));
}
''' + s[i:]
open(work + '/exact.c', 'w').write(s)
for out, src in ('d_own', here + '/../mpeg12dec.c'), ('d_exact', work + '/exact.c'):
    subprocess.run(['gcc', '-O2', '-w', '-I' + here + '/..', '-o', work + '/' + out, here + '/m12dump.c', src, '-lm'], check=True)
print('worst frame, Y, against the exact transform:       own  ffmpeg simple')
for f in files:
    w, h, fmt = probe(f)
    n = w * h * 2 if '422' in fmt else w * h + 2 * ((w + 1) // 2) * ((h + 1) // 2)
    for t in 'own', 'exact':
        subprocess.run([work + '/d_' + t, f, work + '/' + t], stderr=subprocess.DEVNULL, check=True)
    subprocess.run(['ffmpeg', '-v', 'quiet', '-y', '-cpuflags', '0', '-flags', '+bitexact', '-idct', 'simple', '-i', f,
                    '-map', '0:v:0', '-fps_mode', 'passthrough', '-f', 'rawvideo', work + '/ff'])
    r = []
    for t in 'own', 'ff':
        with open(work + '/' + t, 'rb') as a, open(work + '/exact', 'rb') as b:
            v = []
            while True:
                x, y = np.frombuffer(a.read(n), np.uint8), np.frombuffer(b.read(n), np.uint8)
                if len(x) < n or len(y) < n:
                    break
                v.append(psnr(x[:w * h], y[:w * h]))
            r.append(min(v, default=0))
    print('%-48s %6.1f  %6.1f' % (os.path.basename(f), r[0], r[1]), flush=True)
for t in 'own', 'exact', 'ff':
    os.remove(work + '/' + t)
