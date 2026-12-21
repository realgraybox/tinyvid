#!/usr/bin/env python3
"""h264drop.py IN.mp4 OUT.mp4 EVERY: a copy of an MP4 in which every
EVERY-th sample that is a B-frame no other refers to (its first NAL unit
a slice with nal_ref_idc 0) is made filler (NAL type 12): the decoder
gives no picture for it, and all others stay as they were. Prints the
frames dropped, as display numbers counted from the samples' order."""
import struct, sys

src, dst, every = sys.argv[1], sys.argv[2], int(sys.argv[3])
d = bytearray(open(src, 'rb').read())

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
    hdlr = find(a, b, [b'mdia', b'hdlr'])
    if d[hdlr[0] + 8:hdlr[0] + 12] != b'vide':
        continue
    stbl = find(a, b, [b'mdia', b'minf', b'stbl'])
    tab = {t2: (a2, b2) for t2, a2, b2 in atoms(*stbl)}
    a2 = tab[b'stsz'][0]; const, cnt = struct.unpack('>II', d[a2 + 4:a2 + 12])
    sizes = [const] * cnt if const else list(struct.unpack('>%dI' % cnt, d[a2 + 12:a2 + 12 + 4 * cnt]))
    a2 = tab[b'stco'][0]; k = struct.unpack('>I', d[a2 + 4:a2 + 8])[0]
    offs = struct.unpack('>%dI' % k, d[a2 + 8:a2 + 8 + 4 * k])
    a2 = tab[b'stsc'][0]; k = struct.unpack('>I', d[a2 + 4:a2 + 8])[0]
    stsc = [struct.unpack('>III', d[a2 + 8 + 12 * j:a2 + 20 + 12 * j]) for j in range(k)]
    pos = []; s = 0
    for c, off in enumerate(offs):
        spc = [e[1] for e in stsc if e[0] <= c + 1][-1]
        for _ in range(spc):
            if s >= cnt: break
            pos.append(off); off += sizes[s]; s += 1
    seen = 0; dropped = []
    for i, p in enumerate(pos):
        nal = d[p + 4]
        if (nal & 0x60) == 0 and (nal & 0x1f) == 1:
            seen += 1
            if seen % every == 0:
                q = p                       # every NAL unit of the sample: filler
                while q + 4 < p + sizes[i]:
                    n = struct.unpack('>I', d[q:q + 4])[0]
                    d[q + 4] = 0x0C
                    q += 4 + n
                dropped.append(i)
    break
open(dst, 'wb').write(d)
print('samples made filler:', ' '.join(map(str, dropped)))
