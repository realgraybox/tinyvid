#!/usr/bin/env python3
"""Takes the tables of mpeg12dec.c out of the text of ITU-T H.262 (02/2000).

  pdftotext -layout T-REC-H.262-200002.pdf h262.txt
  h262_tables.py h262.txt                 prints the C tables
  h262_tables.py h262.txt mpeg12dec.c     checks that the source has just these

A code is stored with a 1 in front of it, so that its length shows:
'0011' is 0x13. Same license as mpeg12dec.c.
"""
import re, sys

L = open(sys.argv[1], errors='replace').read().split('\n')
BODY = 1100                         # after the table of contents


def at(title, start=BODY):
    for i in range(start, len(L)):
        if L[i].strip().startswith(title):
            return i
    raise SystemExit('not found: ' + title)


def code(s):
    return int('1' + s.replace(' ', ''), 2)


def pairs(a, b, pat):
    r = {}
    for l in L[a:b]:
        for m in re.finditer(pat, l):
            v = m.group(2)
            v = 34 if v == 'macroblock_escape' else int(v)
            assert v not in r, (l, v)
            r[v] = m.group(1).replace(' ', '')
    return r


B = {n: at('Table B.%d ' % n, 7780) for n in range(1, 17)}
CODE = r'(?:^|(?<=\s\s))([01]{1,4}(?: [01]{1,4})*)'


def simple(n, to, count, val=r'(\d+|macroblock_escape)'):
    r = pairs(B[n], to, CODE + r'\s{2,}' + val + r'(?=\s|$)')
    assert len(r) == count, (n, len(r), sorted(r))
    return [r[k] for k in sorted(r)]


def coef(a, b):
    out = []
    for l in L[a:b]:
        m = re.match(r'^\s*([01][01 ]*?)\s*s(?:\s\(Note \d\))?\s+(\d+)\s+(\d+)\s*$', l)
        if m and m.group(1) != '1':     # '1s' (note 3) is dealt with in the code
            out.append((code(m.group(1)) << 11) | int(m.group(2)) << 6 | int(m.group(3)))
    assert len(set(x & 2047 for x in out)) == len(out)
    return out


def grid(title):
    a, rows = at(title), []
    step = -1 if title.startswith('Figure') else 1
    i = a + step
    while len(rows) < 8:
        n = [int(x) for x in re.findall(r'\d+', L[i])]
        if len(n) == 9 and n[0] == (7 - len(rows) if step < 0 else len(rows)):
            rows.append(n[1:])
        i += step
    return sum(rows[::step], [])


def motion():
    r = {}
    for l in L[B[10]:B[11]]:
        m = re.match(r'^\s*([01][01 ]*?)\s{2,}(\D?)(\d+)\s*$', l)
        if m:
            r[int(m.group(3)) * (-1 if m.group(2) else 1)] = m.group(1).replace(' ', '')
    assert len(r) == 33
    for k in range(1, 17):              # the last bit is the sign
        assert r[k][:-1] == r[-k][:-1] and r[k][-1] == '0' and r[-k][-1] == '1'
    return [r[0]] + [r[k][:-1] for k in range(1, 17)]


def qscale():
    r = []
    for l in L[at('Table 7-6 '):at('Table 7-6 ') + 60]:
        n = re.match(r'^\s*(\d+)\s+(\d+)\s+(\d+)\s*$', l)
        if n:
            assert int(n.group(1)) == len(r) + 1 and int(n.group(2)) == 2 * int(n.group(1))
            r.append(int(n.group(3)))
    assert len(r) == 31
    return [0] + r


zero, one = coef(B[14], B[15]), coef(B[15], B[16])
assert len(zero) == 111 and len(one) == 111
tail = [x for x in zero if x in one]
T = [
    ('uint16_t', 'code_addr', [code(x) for x in simple(1, B[2], 34)], 8),
    ('uint16_t', 'code_cbp', [code(x) for x in simple(9, B[10], 64, r'(\d{1,2})')], 8),
    ('uint16_t', 'code_motion', [code(x) for x in motion()], 8),
    ('uint16_t', 'code_dc_y', [code(x) for x in simple(12, B[13], 12)], 8),
    ('uint16_t', 'code_dc_c', [code(x) for x in simple(13, B[14], 12)], 8),
    ('uint32_t', 'code_both', tail, 7),
    ('uint32_t', 'code_zero', [x for x in zero if x not in tail], 7),
    ('uint32_t', 'code_one', [x for x in one if x not in tail], 7),
    ('uint8_t', 'scan_zigzag', grid('Figure 7-2 –'), 8),
    ('uint8_t', 'scan_alternate', grid('Figure 7-3 –'), 8),
    ('uint8_t', 'default_intra', grid('The default matrix for intra'), 8),
    ('uint8_t', 'scale_nonlinear', qscale(), 16),
]
for n in ('scan_zigzag', 'scan_alternate'):
    assert sorted([t for t in T if t[1] == n][0][2]) == list(range(64))

src = open(sys.argv[2]).read() if len(sys.argv) > 2 else None
bad = 0
for ty, name, v, per in T:
    if src is None:
        f = '0x%07x' if ty == 'uint32_t' else '0x%03x' if ty == 'uint16_t' else '%2d'
        print('static const %s %s[%d] = {' % (ty, name, len(v)))
        for i in range(0, len(v), per):
            print('    ' + ', '.join(f % x for x in v[i:i + per]) + (',' if i + per < len(v) else ''))
        print('};')
    else:
        m = re.search(r'%s\[\d+\] = \{([^}]*)\}' % name, src)
        got = [int(x, 0) for x in re.findall(r'0x[0-9a-f]+|\d+', m.group(1))] if m else None
        ok = got == v
        bad |= not ok
        print('%-16s %3d values  %s' % (name, len(v), 'as in the standard' if ok else 'DIFFERENT'))
sys.exit(bad)
