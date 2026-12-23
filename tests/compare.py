#!/usr/bin/env python3
"""Compares m12dump's planes with ffmpeg's, frame by frame.

  compare.py m12dump file...      a line for each: frames of both, the worst
                                  and the mean PSNR of Y, the worst of Cb/Cr
Same license as mpeg12dec.c. Needs numpy, ffmpeg and ffprobe (the programs).
"""
import os, subprocess, sys, tempfile
import numpy as np


def probe(f):
    o = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                        'stream=width,height,pix_fmt', '-of', 'csv=p=0', f],
                       capture_output=True, text=True).stdout.split()[0].split(',')
    return int(o[0]), int(o[1]), o[2]


def psnr(a, b):
    d = a.astype(np.int16) - b
    m = float(np.mean(d * d.astype(np.int32)))
    return 99.0 if m == 0 else 10 * np.log10(255 * 255 / m)


def compare(dump, f, verbose=False):
    w, h, fmt = probe(f)
    fmt = 'yuv422p' if '422' in fmt else 'yuv420p'
    cw, ch = (w + 1) // 2, h if fmt == 'yuv422p' else (h + 1) // 2
    size = w * h + 2 * cw * ch
    with tempfile.TemporaryDirectory() as t:
        a, b = t + '/a', t + '/b'
        subprocess.run([dump, f, a], stderr=subprocess.DEVNULL, check=True)
        subprocess.run(['ffmpeg', '-v', 'quiet', '-cpuflags', '0', '-flags', '+bitexact', '-idct', os.environ.get('IDCT', 'simple'),
                        '-i', f, '-map', '0:v:0', '-fps_mode', 'passthrough', '-pix_fmt', fmt, '-f', 'rawvideo', b])
        na = os.path.getsize(a) / size
        nb = os.path.getsize(b) / size if os.path.exists(b) else 0
        ys, cs = [], []
        with open(a, 'rb') as fa, open(b, 'rb') as fb:
            for k in range(int(min(na, nb))):
                x = np.frombuffer(fa.read(size), np.uint8)
                y = np.frombuffer(fb.read(size), np.uint8)
                ys.append(psnr(x[:w * h], y[:w * h]))
                cs.append(psnr(x[w * h:], y[w * h:]))
    if verbose:
        print(' '.join('%.0f' % v for v in ys))
    return na, nb, min(ys, default=0), sum(ys) / max(len(ys), 1), min(cs, default=0), fmt, w, h


if __name__ == '__main__':
    v = '-v' in sys.argv
    args = [x for x in sys.argv[1:] if x != '-v']
    for f in args[1:]:
        r = compare(args[0], f, v)
        print('%-28s %4dx%-4d %s  frames %g/%g  worst Y %.1f  mean Y %.1f  worst C %.1f' %
              (os.path.basename(f)[:28], r[6], r[7], r[5][3:6], r[0], r[1], r[2], r[3], r[4]), flush=True)
