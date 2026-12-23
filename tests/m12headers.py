#!/usr/bin/env python3
"""Cases no stream at hand has, made by changing bits of ones that are.

  m12headers.py m12dump kitdir workdir     (after m12check.py, for its clips)

Same license as mpeg12dec.c.
"""
import random, re, subprocess, sys
dump, kit, work = sys.argv[1:4]
bad = 0


def run(b, *opt):
    open(work + '/t.bin', 'wb').write(b)
    return subprocess.run([dump, '-i', *opt, work + '/t.bin'], capture_output=True, text=True).stderr


def units(b):                       # (offset, start code value) of each
    return [(m.start(), b[m.start() + 3]) for m in re.finditer(b'\0\0\1', b) if m.start() + 3 < len(b)]


def check(what, ok, got=''):
    global bad
    bad += not ok
    print('%-62s %s' % (what, 'ok' if ok else 'FAILED %s' % got))


m1 = bytearray(open(work + '/m1.m1v', 'rb').read())
want = {9: (15, 1), 10: (5, 1), 11: (10, 1), 12: (12, 1), 13: (15, 1), 1: (24000, 1001), 4: (30000, 1001), 7: (60000, 1001), 0: (0, 1), 14: (0, 1)}
r = {}
for c in want:
    m1[7] = m1[7] & 0xF0 | c
    r[c] = tuple(map(int, re.search(r'(\d+)/(\d+) fps', run(bytes(m1))).groups()))
check('rate codes, also 9-13 and unknown ones (6.3.3)', r == want, r)
m1[7] = m1[7] & 0xF0 | 3
ok = True
for c in range(1, 15):
    m1[7] = m1[7] & 0x0F | c << 4
    a, b = map(int, re.search(r'pixel (\d+):(\d+)', run(bytes(m1))).groups())
    p = subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'stream=sample_aspect_ratio', '-of', 'csv=p=0', work + '/t.bin'],
                       capture_output=True, text=True).stdout.split()[0].strip(',').split(':')
    ok &= abs(a / b / (int(p[0]) / int(p[1])) - 1) < 2e-4
check('MPEG-1 pixel shapes, against ffprobe (D.9.8)', ok)

# repeated frames: progressive_sequence 1, repeat_first_field and top_field_first set
m2 = bytearray(open(work + '/m2_288.m2v', 'rb').read())
for tff in 0, 1:
    b = bytearray(m2)
    for at, c in units(b):
        if c == 0xB5 and b[at + 4] >> 4 == 1:
            b[at + 5] |= 8          # progressive_sequence
        if c == 0xB5 and b[at + 4] >> 4 == 8:
            b[at + 7] = b[at + 7] & 0x7F | tff << 7
            b[at + 7] |= 2          # repeat_first_field
    f = set(re.findall(r'fields (\d)', run(bytes(b))))
    check('repeat_first_field in a progressive sequence, top_field_first %d' % tff, f == {'46'[tff]}, f)

# a field picture that is lost: still one frame for the pair, the rest the same
s = open(kit + '/conformance/sony-ct2.mpv', 'rb').read()
full = len(re.findall('^frame', run(s), re.M))
u = [x for x in units(s) if x[1] in (0, 0xB3, 0xB8, 0xB7)] + [(len(s), 0)]
fields = [k for k in range(len(u) - 1) if u[k][1] == 0 and s[s.index(b'\0\0\1\xb5', u[k][0]) + 6] & 3 != 3]
n = {}
for k in fields:
    t = s[:u[k][0]] + s[u[k + 1][0]:]
    n[k] = len(re.findall('^frame', run(t), re.M))
check('one field picture cut out (%d cases): as many frames' % len(fields), len(fields) > 5 and set(n.values()) == {full}, n)

# damage inside slices: every picture still gives a frame
rnd = random.Random(1)
ok = True
for name in 'm2_b.m2v', 'm2_lace.m2v', 'm1_b.m1v':
    b = open(work + '/' + name, 'rb').read()
    full = len(re.findall('^frame', run(b), re.M))
    for k in range(10):
        t = bytearray(b)
        u = units(b)
        for i in range(len(u) - 1):
            if 1 <= u[i][1] <= 0xAF and rnd.random() < 0.05 and u[i + 1][0] - u[i][0] > 12:
                for j in range(3):
                    t[rnd.randrange(u[i][0] + 5, u[i + 1][0] - 2)] = rnd.randrange(3, 256)
        ok &= len(re.findall('^frame', run(bytes(t)), re.M)) == full
check('damaged slices: as many frames', ok)

# after a jump with the sequence kept, a stream whose only header is at the start
b = open(work + '/m2_b.m2v', 'rb').read()
u = units(b)
first = next(i for i, x in enumerate(u) if x[1] == 0xB8)
out, i = b[:u[first][0]], first
while i < len(u):                   # leave out later sequence headers
    end = u[i + 1][0] if i + 1 < len(u) else len(b)
    if u[i][1] == 0xB3:
        i += 1
        while u[i][1] in (0xB5, 0xB2):
            i += 1
        continue
    out += b[u[i][0]:end]
    i += 1
o = run(out, '-s', '20')
check('m12_reset(d, 1): goes on without a new sequence header', o.count('sequence:') == 1 and len(re.findall('^frame', o, re.M)) > 40, o[-200:])
sys.exit(bad != 0)
