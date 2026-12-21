#!/usr/bin/env python3
"""mp4samples.py FILE AVCC_OUT SAMPLES_OUT: the first video track's 'avcC'
and its samples (each after its length, 4 bytes little-endian), for
tests/h264dump.c."""
import struct, sys

d = open(sys.argv[1], 'rb').read()

def atoms(s, e):
    while s + 8 <= e:
        n, t = struct.unpack('>I4s', d[s:s + 8]); h = 8
        if n == 1: n = struct.unpack('>Q', d[s + 8:s + 16])[0]; h = 16
        if n == 0: n = e - s
        yield t, s + h, s + n
        s += n

def find(s, e, path):
    for t, a, b in atoms(s, e):
        if t == path[0]:
            return (a, b) if len(path) == 1 else find(a, b, path[1:])

moov = find(0, len(d), [b'moov'])
for t, a, b in atoms(*moov):
    if t != b'trak':
        continue
    stbl = find(a, b, [b'mdia', b'minf', b'stbl'])
    hdlr = find(a, b, [b'mdia', b'hdlr'])
    if not stbl or d[hdlr[0] + 8:hdlr[0] + 12] != b'vide':
        continue
    tab = {t2: (a2, b2) for t2, a2, b2 in atoms(*stbl)}
    sd = tab[b'stsd'][0] + 8                    # first description
    i = d.find(b'avcC', sd)
    n = struct.unpack('>I', d[i - 4:i])[0]
    open(sys.argv[2], 'wb').write(d[i + 4:i - 4 + n])
    a2 = tab[b'stsz'][0]; const, cnt = struct.unpack('>II', d[a2 + 4:a2 + 12])
    sizes = [const] * cnt if const else list(struct.unpack('>%dI' % cnt, d[a2 + 12:a2 + 12 + 4 * cnt]))
    if b'stco' in tab:
        a2 = tab[b'stco'][0]; k = struct.unpack('>I', d[a2 + 4:a2 + 8])[0]
        offs = struct.unpack('>%dI' % k, d[a2 + 8:a2 + 8 + 4 * k])
    else:
        a2 = tab[b'co64'][0]; k = struct.unpack('>I', d[a2 + 4:a2 + 8])[0]
        offs = struct.unpack('>%dQ' % k, d[a2 + 8:a2 + 8 + 8 * k])
    a2 = tab[b'stsc'][0]; k = struct.unpack('>I', d[a2 + 4:a2 + 8])[0]
    stsc = [struct.unpack('>III', d[a2 + 8 + 12 * j:a2 + 20 + 12 * j]) for j in range(k)]
    o = open(sys.argv[3], 'wb'); s = 0
    for c, off in enumerate(offs):
        spc = [e[1] for e in stsc if e[0] <= c + 1][-1]
        for _ in range(spc):
            if s >= cnt: break
            o.write(struct.pack('<I', sizes[s]) + d[off:off + sizes[s]])
            off += sizes[s]; s += 1
    break
