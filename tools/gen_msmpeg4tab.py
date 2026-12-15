#!/usr/bin/env python3
# Copyright (C) 2026 M. Glargaard, aka graybox
#
# This software is provided "as-is", without any express or implied
# warranty. In no event will the authors be held liable for any damages
# arising from the use of this software.
#
# Permission is granted to anyone to use this software for any purpose,
# including commercial applications, and to alter it and redistribute it
# freely, subject to the following restrictions:
#
# 1. The origin of this software must not be misrepresented; you must not
#    claim that you wrote the original software. If you use this software
#    in a product, an acknowledgment in the product documentation would
#    be appreciated but is not required.
#
# 2. Altered source versions must be plainly marked as such, and must not
#    be misrepresented as being the original software.
#
# 3. This notice may not be removed or altered from any source distribution.
"""Make msmpeg4tab.h, the code tables of the DivX 3 decoder (msmpeg4.c),
from FFmpeg's tables (libavcodec/msmpeg4data.c, h263data.h, mpeg4data.h of
FFmpeg 0.5, LGPL-2.1-or-later):  gen_msmpeg4tab.py FFMPEG_LIBAVCODEC_DIR

Each code table is kept in the order of its codes, which are complete
prefix codes. In that order a code follows from the one before and the
lengths, so only the lengths and the symbols are stored; msmpeg4.c
rebuilds the codes when it starts. Where a table has a hole (the H.263
tables lack one code), a filler entry with symbol 0xFFFE plugs it."""
import re, sys

src = {}
def load(d):
    for f in ['msmpeg4data.c', 'h263data.h', 'mpeg4data.h', 'wmadata.h']:
        src[f] = open(d + '/' + f).read()

def arr(name, f='msmpeg4data.c'):
    s = src[f]
    m = re.search(r'\b' + re.escape(name) + r'\s*(\[[^=]*\])\s*=\s*\{', s)
    i = j = m.end(); depth = 1
    while depth:
        depth += {'{': 1, '}': -1}.get(s[j], 0); j += 1
    body = re.sub(r'/\*.*?\*/', '', s[i:j - 1], flags=re.S)
    body = re.sub(r'//[^\n]*', '', body)
    return [int(x, 0) for x in re.findall(r'-?(?:0x[0-9a-fA-F]+|\d+)', body)]

def pairs(name, f='msmpeg4data.c'):
    n = arr(name, f)
    return list(zip(n[0::2], n[1::2]))

def code_order(entries):
    """entries: (code, len, sym). Sorted by code, holes filled, checked."""
    e = sorted(entries, key=lambda t: t[0] << (32 - t[1]))
    out, nxt = [], 0          # nxt: next free code, as a 32-bit left-aligned value
    for c, l, s in e:
        v = c << (32 - l)
        while nxt < v:        # a hole: fill it with the largest aligned code
            fl = 1
            while (nxt & ((1 << (32 - fl)) - 1)) or nxt + (1 << (32 - fl)) > v:
                fl += 1
            out.append((nxt >> (32 - fl), fl, 0xFFFE))
            nxt += 1 << (32 - fl)
        assert nxt == v, 'overlapping codes'
        out.append((c, l, s))
        nxt = v + (1 << (32 - l))
    assert nxt == 1 << 32, 'incomplete code'
    # check that the codes follow from the lengths
    code, prev = 0, out[0][1]
    for k, (c, l, s) in enumerate(out):
        if k:
            code += 1
            code = code << (l - prev) if l >= prev else code >> (prev - l)
        assert code == c, 'not reproducible'
        prev = l
    return out

def emit(o, name, entries, symtype):
    e = code_order(entries)
    o.append('static const uint8_t %s_len[%d] = {' % (name, len(e)))
    o += wrap([str(l) for c, l, s in e], 24)
    o.append('};')
    o.append('static const %s %s_sym[%d] = {' % (symtype, name, len(e)))
    o += wrap([str(s) for c, l, s in e], 16 if symtype == 'uint16_t' else 24)
    o.append('};')
    return len(e)

def wrap(items, n):
    return ['    ' + ','.join(items[i:i + n]) + ',' for i in range(0, len(items), n)]

def main():
    load(sys.argv[1])
    o = ['/* msmpeg4tab.h: code tables of the DivX 3 (MS-MPEG4 v3) decoder.',
         ' * Made by tools/gen_msmpeg4tab.py from FFmpeg 0.5 (libavcodec',
         ' * msmpeg4data.c, h263data.h, mpeg4data.h; LGPL-2.1-or-later).',
         ' * Each table is in code order: the codes follow from the lengths.',
         ' * 0xFFFF: escape; 0xFFFE: no such code. */', '']
    n = {}
    n['mbi'] = emit(o, 'ms_mbi', [(c, l, i) for i, (c, l) in enumerate(pairs('ff_msmp4_mb_i_table'))], 'uint8_t')
    n['mbp'] = emit(o, 'ms_mbp', [(c, l, i) for i, (c, l) in enumerate(pairs('table_mb_non_intra'))], 'uint8_t')
    for t, nm in [('ff_table0_dc_lum', 'ms_dc0l'), ('ff_table0_dc_chroma', 'ms_dc0c'),
                  ('ff_table1_dc_lum', 'ms_dc1l'), ('ff_table1_dc_chroma', 'ms_dc1c')]:
        n[nm] = emit(o, nm, [(c, l, i) for i, (c, l) in enumerate(pairs(t))], 'uint8_t')
    # run-level tables, in FFmpeg's rl_table[] order: intra luma 0..2, chroma/inter 3..5.
    # symbol: last << 11 | run << 5 | level
    for k, (t, f, last) in enumerate([('table0', 'msmpeg4data.c', 85), ('table2', 'msmpeg4data.c', 119),
                                      ('intra', 'mpeg4data.h', 67), ('table1', 'msmpeg4data.c', 81),
                                      ('table4', 'msmpeg4data.c', 99), ('inter', 'h263data.h', 58)]):
        vlc = pairs(t + '_vlc', f); run = arr(t + '_run', f); lev = arr(t + '_level', f)
        ent = []
        for i, (c, l) in enumerate(vlc):
            if i == len(run):
                s = 0xFFFF
            else:
                assert run[i] < 64 and 0 < lev[i] < 32
                s = (i >= last) << 11 | run[i] << 5 | lev[i]
            ent.append((c, l, s))
        n['rl%d' % k] = emit(o, 'ms_rl%d' % k, ent, 'uint16_t')
    # motion vectors: x << 6 | y
    for t in '01':
        code = arr('table%s_mv_code' % t); bits = arr('table%s_mv_bits' % t)
        mx = arr('table%s_mvx' % t); my = arr('table%s_mvy' % t)
        ent = [(code[i], bits[i], mx[i] << 6 | my[i] if i < len(mx) else 0xFFFF) for i in range(len(code))]
        n['mv' + t] = emit(o, 'ms_mv' + t, ent, 'uint16_t')
    o.append('')
    o.append('static const uint8_t ms_y_dc_scale[32] = {')
    o += wrap([str(x) for x in arr('old_ff_y_dc_scale_table')], 32)
    o.append('};')
    o.append('static const uint8_t ms_c_dc_scale[32] = {')
    o += wrap([str(x) for x in arr('wmv1_c_dc_scale_table')], 32)
    o.append('};')
    print('\n'.join(o))

if __name__ == '__main__':
    main()
