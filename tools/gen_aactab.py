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
"""Make aactab.h, the tables of the AAC decoder (aacdec.c), from FFmpeg's
(libavcodec/aactab.c and aacdectab.h of FFmpeg 0.5, LGPL-2.1-or-later):
    gen_aactab.py FFMPEG_LIBAVCODEC_DIR

The Huffman tables are in code order, as in gen_msmpeg4tab.py; a code's
symbol is its index in FFmpeg's table (the quantized values follow from
it). The scalefactor band tables are given once each."""
import re, sys
import gen_msmpeg4tab as g

def floats(name, f):
    s = g.src[f]
    m = re.search(r'\b' + name + r'\s*\[[^=]*\]\s*=\s*\{(.*?)\};', s, re.S)
    return [x.strip() for x in m.group(1).split(',') if x.strip()]

def main():
    d = sys.argv[1]
    for f in ['aactab.c', 'aacdectab.h']:
        g.src[f] = open(d + '/' + f).read()
    A = lambda n, f='aactab.c': g.arr(n, f)
    o = ['/* aactab.h: tables of the AAC decoder (aacdec.c).',
         ' * Made by tools/gen_aactab.py from FFmpeg 0.5 (libavcodec/aactab.c,',
         ' * aacdectab.h; LGPL-2.1-or-later). The code tables are in code order:',
         ' * the codes follow from the lengths. */', '']
    g.emit(o, 'aac_sf', [(c, l, i) for i, (c, l) in
           enumerate(zip(A('ff_aac_scalefactor_code'), A('ff_aac_scalefactor_bits')))], 'uint16_t')
    sizes = []
    for k in range(1, 12):
        n = g.emit(o, 'aac_cb%d' % k, [(c, l, i) for i, (c, l) in
                   enumerate(zip(A('codes%d' % k), A('bits%d' % k)))], 'uint16_t')
        sizes.append(n)
    o.append('static const uint8_t *const aac_cb_len[11] = {')
    o.append('    ' + ', '.join('aac_cb%d_len' % k for k in range(1, 12)) + ',')
    o.append('};')
    o.append('static const uint16_t *const aac_cb_sym[11] = {')
    o.append('    ' + ', '.join('aac_cb%d_sym' % k for k in range(1, 12)) + ',')
    o.append('};')
    o.append('static const uint16_t aac_cb_n[11] = { %s };' % ', '.join(map(str, sizes)))
    o.append('')

    # scalefactor bands: each distinct table once, then one per sampling index
    names = ['96', '64', '48', '32', '24', '16', '8']
    long_ = {}
    short = {}
    for nm in names:
        try:
            long_[nm] = A('swb_offset_1024_' + nm, 'aacdectab.h')
        except AttributeError:
            pass
        try:
            short[nm] = A('swb_offset_128_' + nm, 'aacdectab.h')
        except AttributeError:
            pass
    for nm, v in long_.items():
        o.append('static const uint16_t aac_swb_long_%s[%d] = {' % (nm, len(v)))
        o += g.wrap([str(x) for x in v], 16)
        o.append('};')
    for nm, v in short.items():
        o.append('static const uint16_t aac_swb_short_%s[%d] = {' % (nm, len(v)))
        o += g.wrap([str(x) for x in v], 16)
        o.append('};')
    def ptrs(table, kind):
        s = g.src['aacdectab.h']
        m = re.search(r'\*' + table + r'\[\]\s*=\s*\{(.*?)\};', s, re.S)
        body = re.sub(r'/\*.*?\*/', '', m.group(1), flags=re.S)
        return [kind + x.split('_')[-1] for x in re.findall(r'swb_offset_\d+_\d+', body)]
    o.append('static const uint16_t *const aac_swb_long[13] = {')
    o += g.wrap(ptrs('swb_offset_1024', 'aac_swb_long_'), 4)
    o.append('};')
    o.append('static const uint16_t *const aac_swb_short[13] = {')
    o += g.wrap(ptrs('swb_offset_128', 'aac_swb_short_'), 4)
    o.append('};')
    for nm, f in [('ff_aac_num_swb_1024', 'aactab.c'), ('ff_aac_num_swb_128', 'aactab.c'),
                  ('tns_max_bands_1024', 'aacdectab.h'), ('tns_max_bands_128', 'aacdectab.h')]:
        v = A(nm, f)
        short_nm = nm.replace('ff_aac_', '')
        o.append('static const uint8_t aac_%s[13] = { %s };' % (short_nm, ', '.join(map(str, v))))
    o.append('')
    o.append('/* TNS coefficients by coef_compress * 2 + coef_res */')
    for k, nm in enumerate(['0_3', '0_4', '1_3', '1_4']):
        v = floats('tns_tmp2_map_' + nm, 'aacdectab.h')
        o.append('static const float aac_tns_%s[%d] = {' % (nm, len(v)))
        o += g.wrap([x + 'f' if not x.endswith('f') else x for x in v], 4)
        o.append('};')
    o.append('static const float *const aac_tns_map[4] = {')
    o.append('    aac_tns_0_3, aac_tns_0_4, aac_tns_1_3, aac_tns_1_4,')
    o.append('};')
    print('\n'.join(o))

main()
