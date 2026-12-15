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
"""Make wmatab.h, the tables of the WMA decoder (wmadec.c), from FFmpeg's
(libavcodec/wmadata.h of FFmpeg 0.5, LGPL-2.1-or-later):
    gen_wmatab.py FFMPEG_LIBAVCODEC_DIR

The code tables are in code order, as in gen_msmpeg4tab.py; a coefficient
code is one 16-bit number, its length << 11 | its symbol."""
import re, sys
from gen_msmpeg4tab import load, arr, pairs, code_order, wrap, src

def floats(name):
    s = src['wmadata.h']
    m = re.search(r'\b' + name + r'\[[^=]*\]\s*=\s*\{(.*?)\n\};', s, re.S)
    rows = re.findall(r'\{([^}]*)\}', m.group(1))
    return [[x.strip() for x in r.split(',') if x.strip()] for r in rows]

def main():
    load(sys.argv[1])
    A = lambda n: arr(n, 'wmadata.h')
    o = ['/* wmatab.h: tables of the WMA decoder (wmadec.c).',
         ' * Made by tools/gen_wmatab.py from FFmpeg 0.5 (libavcodec/wmadata.h;',
         ' * LGPL-2.1-or-later). The code tables are in code order: the codes',
         ' * follow from the lengths. */', '']
    o.append('static const uint16_t wma_critical_freqs[25] = {')
    o += wrap([str(x) for x in A('wma_critical_freqs')], 13)
    o.append('};')
    for r in ('22050', '32000', '44100'):
        s = src['wmadata.h']
        m = re.search(r'exponent_band_' + r + r'\[3\]\[25\]\s*=\s*\{(.*?)\n\};', s, re.S)
        o.append('static const uint8_t wma_band_%s[3][25] = {' % r)
        for row in re.findall(r'\{([^}]*)\}', m.group(1)):
            o.append('    { ' + ', '.join(x.strip() for x in row.split(',') if x.strip()) + ' },')
        o.append('};')
    for name, t in (('wma_hgain', 'ff_wma_hgain'), ('wma_scale', 'ff_wma_scale')):
        c = A(t + '_huffcodes'); l = A(t + '_huffbits')
        e = code_order([(c[i], l[i], i) for i in range(len(c))])
        o.append('static const uint8_t %s_len[%d] = {' % (name, len(e)))
        o += wrap([str(x[1]) for x in e], 24)
        o.append('};')
        o.append('static const uint8_t %s_sym[%d] = {' % (name, len(e)))
        o += wrap([str(x[2]) for x in e], 24)
        o.append('};')
    for k in range(6):
        c = A('coef%d_huffcodes' % k); l = A('coef%d_huffbits' % k)
        e = code_order([(c[i], l[i], i) for i in range(len(c))])
        assert all(x[1] < 32 and x[2] < 2048 for x in e)
        o.append('static const uint16_t wma_coef%d[%d] = {' % (k, len(e)))
        o += wrap([str(x[1] << 11 | x[2]) for x in e], 12)
        o.append('};')
        lv = A('levels%d' % k)
        o.append('static const uint16_t wma_levels%d[%d] = {' % (k, len(lv)))
        o += wrap([str(x) for x in lv], 16)
        o.append('};')
    o.append('static const float wma_lsp_codebook[10][16] = {')
    for row in floats('ff_wma_lsp_codebook'):
        o.append('    { ' + ', '.join(x + 'f' for x in row) + ' },')
    o.append('};')
    print('\n'.join(o))

if __name__ == '__main__':
    main()
