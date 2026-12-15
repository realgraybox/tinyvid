/*
 * msmpeg4.c: DivX 3 / MS-MPEG4 v3 video decoder for aviplay.
 *
 * Copyright (c) 2000-2001 Fabrice Bellard
 * Copyright (c) 2002-2004 Michael Niedermayer <michaelni@gmx.at>
 * Copyright (C) 2026 M. Glargaard, aka graybox (this version for tinyvid)
 *
 * This file is a port of the MS-MPEG4 v3 decoder of FFmpeg 0.5
 * (libavcodec/msmpeg4.c with the parts of h263.c and mpegvideo.c it uses),
 * and like it is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or (at
 * your option) any later version. It is distributed in the hope that it
 * will be useful, but WITHOUT ANY WARRANTY; without even the implied
 * warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License (dist/licenses/LGPL-2.1.txt).
 *
 * DivX 3 is H.263-like: 16x16 macroblocks, half-pel motion vectors, no
 * B-frames; Microsoft gave it its own code tables (msmpeg4tab.h), DC/AC
 * prediction and escape codes. Decoded pictures are the same, bit for bit,
 * as FFmpeg's with its "xvid" IDCT.
 *
 * The inverse DCT, the motion compensation, the picture edges and the
 * conversion to RGB are Xvid's (xvid_global must have initialised them).
 */
#include <stdlib.h>
#include <string.h>

#include "portab.h"
#include "global.h"
#include "xvid.h"
#include "image/image.h"
#include "image/interpolate8x8.h"
#include "dct/idct.h"
#include "utils/mem_transfer.h"
#include "bitstream/zigzag.h"

#include "msmpeg4.h"
#include "msmpeg4tab.h"

#define NO_CODE 0xFFFE
#define ESCAPE  0xFFFF

/* ------------------------------------------------------------ code tables */

/* A code table: a lookup by the next `bits` bits; an entry with len < 0
 * sends to a table of -len bits at sym, for the codes that are longer. */
typedef struct { uint16_t sym; int16_t len; } vlc_e;
typedef struct { vlc_e *t; int bits, n, cap; } vlc_t;

static int vlc_alloc(vlc_t *v, int bits)
{
    int at = v->n, k;
    if (v->n + (1 << bits) > v->cap) {
        vlc_e *t;
        v->cap = (v->n + (1 << bits)) * 2;
        if (!(t = realloc(v->t, (size_t)v->cap * sizeof(*t))))
            return -1;
        v->t = t;
    }
    v->n += 1 << bits;
    for (k = at; k < v->n; k++)
        v->t[k].sym = NO_CODE, v->t[k].len = 0;
    return at;
}

/* Fill the table at base (bits wide) with codes i..j-1, whose first plen
 * bits are dealt with already. */
static int vlc_fill(vlc_t *v, int base, int bits, int plen, const uint32_t *c,
                    const uint8_t *l, const uint16_t *s, int i, int j)
{
    while (i < j) {
        int rem = l[i] - plen;
        uint32_t sub = c[i] & ((1u << rem) - 1);
        if (rem <= bits) {
            int at = base + (int)(sub << (bits - rem)), k;
            for (k = 0; k < 1 << (bits - rem); k++)
                v->t[at + k].sym = s[i], v->t[at + k].len = (int16_t)rem;
            i++;
        } else {
            uint32_t top = sub >> (rem - bits);
            int k = i, more = 0, sb, nb;
            while (k < j && l[k] - plen > bits &&
                   ((c[k] >> (l[k] - plen - bits)) & ((1u << bits) - 1)) == top) {
                if (l[k] - plen - bits > more)
                    more = l[k] - plen - bits;
                k++;
            }
            sb = more > 9 ? 9 : more;
            if ((nb = vlc_alloc(v, sb)) < 0 ||
                vlc_fill(v, nb, sb, plen + bits, c, l, s, i, k) < 0)
                return -1;
            v->t[base + (int)top].sym = (uint16_t)nb;
            v->t[base + (int)top].len = (int16_t)-sb;
            i = k;
        }
    }
    return 0;
}

/* The codes follow from the lengths: the tables are in code order. */
static int vlc_init(vlc_t *v, const uint8_t *len, const uint16_t *sym, int n)
{
    uint32_t c[1100], code = 0;
    int k;

    for (k = 0; k < n; k++) {
        if (k) {
            code++;
            code = len[k] >= len[k - 1] ? code << (len[k] - len[k - 1])
                                        : code >> (len[k - 1] - len[k]);
        }
        c[k] = code;
    }
    v->bits = 9;
    return vlc_alloc(v, 9) < 0 ? -1 : vlc_fill(v, 0, 9, 0, c, len, sym, 0, n);
}

static int vlc_init8(vlc_t *v, const uint8_t *len, const uint8_t *sym, int n)
{
    uint16_t s[128];
    int k;
    for (k = 0; k < n; k++)
        s[k] = sym[k];
    return vlc_init(v, len, s, n);
}

#define NTAB(t) ((int)sizeof(t##_len))

static struct {
    int ready;
    vlc_t mbi, mbp, dc[2][2], rl[6], mv[2];
    uint8_t max_level[6][2][64];    /* by run */
    uint8_t max_run[6][2][32];      /* by level */
} T;

static int tables_init(void)
{
    static const uint8_t *const rl_len[6] = { ms_rl0_len, ms_rl1_len, ms_rl2_len,
                                              ms_rl3_len, ms_rl4_len, ms_rl5_len };
    static const uint16_t *const rl_sym[6] = { ms_rl0_sym, ms_rl1_sym, ms_rl2_sym,
                                               ms_rl3_sym, ms_rl4_sym, ms_rl5_sym };
    static const int rl_n[6] = { NTAB(ms_rl0), NTAB(ms_rl1), NTAB(ms_rl2),
                                 NTAB(ms_rl3), NTAB(ms_rl4), NTAB(ms_rl5) };
    int t, k;

    if (T.ready)
        return T.ready > 0 ? 0 : -1;
    T.ready = -1;
    if (vlc_init8(&T.mbi, ms_mbi_len, ms_mbi_sym, NTAB(ms_mbi)) ||
        vlc_init8(&T.mbp, ms_mbp_len, ms_mbp_sym, NTAB(ms_mbp)) ||
        vlc_init8(&T.dc[0][0], ms_dc0l_len, ms_dc0l_sym, NTAB(ms_dc0l)) ||
        vlc_init8(&T.dc[0][1], ms_dc0c_len, ms_dc0c_sym, NTAB(ms_dc0c)) ||
        vlc_init8(&T.dc[1][0], ms_dc1l_len, ms_dc1l_sym, NTAB(ms_dc1l)) ||
        vlc_init8(&T.dc[1][1], ms_dc1c_len, ms_dc1c_sym, NTAB(ms_dc1c)) ||
        vlc_init(&T.mv[0], ms_mv0_len, ms_mv0_sym, NTAB(ms_mv0)) ||
        vlc_init(&T.mv[1], ms_mv1_len, ms_mv1_sym, NTAB(ms_mv1)))
        return -1;
    for (t = 0; t < 6; t++) {
        if (vlc_init(&T.rl[t], rl_len[t], rl_sym[t], rl_n[t]))
            return -1;
        for (k = 0; k < rl_n[t]; k++) {
            int s = rl_sym[t][k], last, run, level;
            if (s >= NO_CODE)
                continue;
            last = s >> 11, run = (s >> 5) & 63, level = s & 31;
            if (level > T.max_level[t][last][run])
                T.max_level[t][last][run] = (uint8_t)level;
            if (run > T.max_run[t][last][level])
                T.max_run[t][last][level] = (uint8_t)run;
        }
    }
    T.ready = 1;
    return 0;
}

/* ------------------------------------------------------------ decoder */

struct ms_dec {
    int width, height, mbw, mbh, ew, eh;
    IMAGE cur, ref;
    int have_ref;
    /* prediction state, with a border row above and a column to the left */
    int16_t *dc[3];             /* DC (dequantised), luma per 8x8 block */
    int16_t (*ac[3])[16];       /* first column (1..7), first row (9..15) */
    uint8_t *coded;             /* luma: block had coefficients (I-frames) */
    int16_t (*mv)[2];           /* per macroblock; also a column to the right */
    int ls, cs, ms;             /* strides of those */
    /* the bitstream */
    const uint8_t *buf;
    int pos, end;
    /* the picture */
    int intra_frame, qscale, ys, cscale, rl_i, rl_c, dc_tab, mv_tab;
    int use_skip, slice_h, flipflop, no_rounding, first_line, ac_pred;
    int16_t blk[6][64];
};

static inline uint32_t show(const ms_dec *d, int n)
{
    const uint8_t *p = d->buf + (d->pos >> 3);
    uint32_t w = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    return (w << (d->pos & 7)) >> (32 - n);
}

static inline uint32_t get(ms_dec *d, int n)
{
    uint32_t v = show(d, n);
    d->pos += n;
    return v;
}

static inline int vlc(ms_dec *d, const vlc_t *v)
{
    int n = v->bits;
    const vlc_e *e = &v->t[show(d, n)];
    while (e->len < 0) {
        d->pos += n;
        n = -e->len;
        e = &v->t[e->sym + show(d, n)];
    }
    d->pos += e->len;
    return e->sym;
}

static int get012(ms_dec *d)
{
    return get(d, 1) ? 1 + (int)get(d, 1) : 0;
}

ms_dec *ms_create(int width, int height)
{
    ms_dec *d;
    int k, nl, nc;

    if (width <= 0 || height <= 0 || width > 4096 || height > 4096 || tables_init())
        return NULL;
    if (!(d = calloc(1, sizeof(*d))))
        return NULL;
    d->width = width;
    d->height = height;
    d->mbw = (width + 15) >> 4;
    d->mbh = (height + 15) >> 4;
    d->ew = d->mbw * 16 + 2 * EDGE_SIZE;
    d->eh = d->mbh * 16 + 2 * EDGE_SIZE;
    d->ls = 2 * d->mbw + 1;
    d->cs = d->mbw + 1;
    d->ms = d->mbw + 2;
    nl = d->ls * (2 * d->mbh + 1);
    nc = d->cs * (d->mbh + 1);
    d->dc[0] = malloc(nl * sizeof(int16_t));
    d->dc[1] = malloc(nc * sizeof(int16_t));
    d->dc[2] = malloc(nc * sizeof(int16_t));
    d->ac[0] = calloc(nl, sizeof(*d->ac[0]));
    d->ac[1] = calloc(nc, sizeof(*d->ac[0]));
    d->ac[2] = calloc(nc, sizeof(*d->ac[0]));
    d->coded = calloc(nl, 1);
    d->mv = calloc((size_t)d->ms * (d->mbh + 1), sizeof(*d->mv));
    if (!d->dc[0] || !d->dc[1] || !d->dc[2] || !d->ac[0] || !d->ac[1] || !d->ac[2] ||
        !d->coded || !d->mv || image_create(&d->cur, d->ew, d->eh) ||
        image_create(&d->ref, d->ew, d->eh)) {
        ms_destroy(d);
        return NULL;
    }
    for (k = 0; k < nl; k++)
        d->dc[0][k] = 1024;
    for (k = 0; k < nc; k++)
        d->dc[1][k] = d->dc[2][k] = 1024;
    return d;
}

void ms_destroy(ms_dec *d)
{
    int k;
    if (!d)
        return;
    for (k = 0; k < 3; k++) {
        free(d->dc[k]);
        free(d->ac[k]);
    }
    free(d->coded);
    free(d->mv);
    if (d->cur.y)
        image_destroy(&d->cur, d->ew, d->eh);
    if (d->ref.y)
        image_destroy(&d->ref, d->ew, d->eh);
    free(d);
}

/* Where block n (0-3 luma, 4-5 chroma) of macroblock x,y keeps its state */
static inline int blk_at(const ms_dec *d, int x, int y, int n)
{
    return n < 4 ? (2 * y + (n >> 1) + 1) * d->ls + 2 * x + (n & 1) + 1
                 : (y + 1) * d->cs + x + 1;
}

/* An inter or skipped macroblock: what intra ones next to it predict from */
static void clean_intra(ms_dec *d, int x, int y)
{
    int n;
    for (n = 0; n < 6; n++) {
        int at = blk_at(d, x, y, n), p = n < 4 ? 0 : n - 3;
        d->dc[p][at] = 1024;
        memset(d->ac[p][at], 0, sizeof(d->ac[0][0]));
        if (n < 4)
            d->coded[at] = 0;
    }
}

/* The DC coefficient of an intra block (quantised), or -1. *dir: 0 if
 * predicted from the left, 1 from above. */
static int decode_dc(ms_dec *d, int x, int y, int n, int *dir)
{
    int p = n < 4 ? 0 : n - 3, at = blk_at(d, x, y, n);
    int stride = n < 4 ? d->ls : d->cs, scale = n < 4 ? d->ys : d->cscale;
    int16_t *dc = d->dc[p] + at;
    int level = vlc(d, &T.dc[d->dc_tab][n >= 4]), a, b, c, pred;

    if (level == NO_CODE)
        return -1;
    if (level == 119) {
        level = (int)get(d, 8);
        if (get(d, 1))
            level = -level;
    } else if (level && get(d, 1)) {
        level = -level;
    }
    a = dc[-1];
    b = dc[-1 - stride];
    c = dc[-stride];
    if (d->first_line && !(n & 2))
        b = c = 1024;
    a = (a + (scale >> 1)) / scale;
    b = (b + (scale >> 1)) / scale;
    c = (c + (scale >> 1)) / scale;
    if (abs(a - b) <= abs(b - c)) {
        pred = c;
        *dir = 1;
    } else {
        pred = a;
        *dir = 0;
    }
    level += pred;
    *dc = (int16_t)(level * scale);
    if (level < 0 || level > 256 * scale)
        return -1;
    return level;
}

/* The coefficients of a block, quantised for intra blocks, dequantised for
 * inter ones. Returns -1 if damaged. */
static int decode_coefs(ms_dec *d, int16_t *blk, int intra, const vlc_t *v, int t,
                        const uint16_t *scan)
{
    int i = intra ? 0 : -1;
    int qmul = intra ? 1 : 2 * d->qscale, qadd = intra ? 0 : (d->qscale - 1) | 1;

    for (;;) {
        int s, last, run, level, neg;

        if (d->pos > d->end)
            return -1;
        s = vlc(d, v);
        if (s == NO_CODE)
            return -1;
        if (s != ESCAPE) {
            last = s >> 11, run = (s >> 5) & 63, level = s & 31;
            neg = (int)get(d, 1);
        } else if (get(d, 1)) {             /* escape 1: a larger level */
            if ((s = vlc(d, v)) >= NO_CODE)
                return -1;
            last = s >> 11, run = (s >> 5) & 63;
            level = (s & 31) + T.max_level[t][last][run];
            neg = (int)get(d, 1);
        } else if (get(d, 1)) {             /* escape 2: a longer run */
            if ((s = vlc(d, v)) >= NO_CODE)
                return -1;
            last = s >> 11, level = s & 31;
            run = ((s >> 5) & 63) + T.max_run[t][last][level] + !intra;
            neg = (int)get(d, 1);
        } else {                            /* escape 3: as they are */
            last = (int)get(d, 1);
            run = (int)get(d, 6);
            level = (int8_t)get(d, 8);
            neg = 0;
        }
        if (neg)
            level = -level;
        if (!intra)
            level = level > 0 ? level * qmul + qadd : level * qmul - qadd;
        i += run + 1;
        if (i > 63 || (!last && i > 62))
            return 0;                       /* too many: FFmpeg ignores them */
        blk[scan[i]] = (int16_t)level;
        if (last)
            return 0;
    }
}

static int decode_intra_block(ms_dec *d, int x, int y, int n, int coded)
{
    int16_t *blk = d->blk[n];
    int p = n < 4 ? 0 : n - 3, at = blk_at(d, x, y, n), stride = n < 4 ? d->ls : d->cs;
    int dir, level, k, scale = n < 4 ? d->ys : d->cscale;
    int t = n < 4 ? d->rl_i : 3 + d->rl_c;
    int16_t *ac = d->ac[p][at];
    int qmul = 2 * d->qscale, qadd = (d->qscale - 1) | 1;

    memset(blk, 0, 64 * sizeof(*blk));
    if ((level = decode_dc(d, x, y, n, &dir)) < 0)
        return -1;
    blk[0] = (int16_t)level;
    if (coded && decode_coefs(d, blk, 1, &T.rl[t], t,
                              scan_tables[d->ac_pred ? 2 - dir : 0]) < 0)
        return -1;
    if (d->ac_pred) {
        if (dir == 0) {
            const int16_t *l = d->ac[p][at - 1];
            for (k = 1; k < 8; k++)
                blk[k << 3] += l[k];
        } else {
            const int16_t *u = d->ac[p][at - stride];
            for (k = 1; k < 8; k++)
                blk[k] += u[k + 8];
        }
    }
    for (k = 1; k < 8; k++) {
        ac[k] = blk[k << 3];
        ac[k + 8] = blk[k];
    }
    blk[0] = (int16_t)(blk[0] * scale);
    for (k = 1; k < 64; k++)
        if (blk[k])
            blk[k] = (int16_t)(blk[k] > 0 ? blk[k] * qmul + qadd : blk[k] * qmul - qadd);
    return 0;
}

/* Where block n of macroblock x,y is in picture img */
static uint8_t *blk_pixels(const ms_dec *d, IMAGE *img, int x, int y, int n)
{
    if (n < 4)
        return img->y + (16 * y + 8 * (n >> 1)) * d->ew + 16 * x + 8 * (n & 1);
    return (n == 4 ? img->u : img->v) + 8 * y * (d->ew / 2) + 8 * x;
}

static int median(int a, int b, int c)
{
    if (a > b) { int t = a; a = b; b = t; }
    return c < a ? a : c > b ? b : c;
}

static int decode_mb(ms_dec *d, int x, int y)
{
    int16_t (*mv)[2] = d->mv + (y + 1) * d->ms + x + 1;
    int cbp, intra, n, k;

    if (d->intra_frame) {
        int code = vlc(d, &T.mbi);
        if (code == NO_CODE)
            return -1;
        cbp = 0;
        for (n = 0; n < 6; n++) {
            int val = (code >> (5 - n)) & 1;
            if (n < 4) {
                int at = blk_at(d, x, y, n);
                int a = d->coded[at - 1], b = d->coded[at - 1 - d->ls], c = d->coded[at - d->ls];
                val ^= b == c ? a : c;
                d->coded[at] = (uint8_t)val;
            }
            cbp |= val << (5 - n);
        }
        intra = 1;
    } else {
        int code;
        if (d->use_skip && get(d, 1)) {
            mv[0][0] = mv[0][1] = 0;
            clean_intra(d, x, y);
            for (n = 0; n < 6; n++)
                transfer8x8_copy(blk_pixels(d, &d->cur, x, y, n), blk_pixels(d, &d->ref, x, y, n),
                                 n < 4 ? d->ew : d->ew / 2);
            return 0;
        }
        if ((code = vlc(d, &T.mbp)) == NO_CODE)
            return -1;
        intra = !(code & 0x40);
        cbp = code & 0x3f;
    }

    if (!intra) {
        int px, py, mx, my, cx, cy, s = vlc(d, &T.mv[d->mv_tab]);
        if (d->first_line) {
            px = x ? mv[-1][0] : 0;
            py = x ? mv[-1][1] : 0;
        } else {
            px = median(mv[-1][0], mv[-d->ms][0], mv[1 - d->ms][0]);
            py = median(mv[-1][1], mv[-d->ms][1], mv[1 - d->ms][1]);
        }
        if (s == NO_CODE)
            return -1;
        if (s == ESCAPE) {
            mx = (int)get(d, 6);
            my = (int)get(d, 6);
        } else {
            mx = s >> 6;
            my = s & 63;
        }
        mx += px - 32;
        my += py - 32;
        if (mx <= -64) mx += 64; else if (mx >= 64) mx -= 64;
        if (my <= -64) my += 64; else if (my >= 64) my -= 64;
        mv[0][0] = (int16_t)mx;
        mv[0][1] = (int16_t)my;
        clean_intra(d, x, y);

        /* the prediction; chroma vectors are rounded towards half-pels */
        for (n = 0; n < 4; n++)
            interpolate8x8_switch(d->cur.y, d->ref.y, 16 * x + 8 * (n & 1), 16 * y + 8 * (n >> 1),
                                  mx, my, d->ew, d->no_rounding);
        cx = 2 * (mx >> 2) + ((mx & 3) != 0);
        cy = 2 * (my >> 2) + ((my & 3) != 0);
        interpolate8x8_switch(d->cur.u, d->ref.u, 8 * x, 8 * y, cx, cy, d->ew / 2, d->no_rounding);
        interpolate8x8_switch(d->cur.v, d->ref.v, 8 * x, 8 * y, cx, cy, d->ew / 2, d->no_rounding);

        for (n = 0; n < 6; n++) {
            int t = 3 + d->rl_i;
            if (!((cbp >> (5 - n)) & 1))
                continue;
            memset(d->blk[n], 0, sizeof(d->blk[n]));
            if (decode_coefs(d, d->blk[n], 0, &T.rl[t], t, scan_tables[0]) < 0)
                return -1;
            idct(d->blk[n]);
            transfer_16to8add(blk_pixels(d, &d->cur, x, y, n), d->blk[n],
                              n < 4 ? d->ew : d->ew / 2);
        }
        return 0;
    }

    mv[0][0] = mv[0][1] = 0;
    d->ac_pred = (int)get(d, 1);
    for (n = 0; n < 6; n++)
        if (decode_intra_block(d, x, y, n, (cbp >> (5 - n)) & 1) < 0)
            return -1;
    for (k = 0; k < 6; k++) {
        idct(d->blk[k]);
        transfer_16to8copy(blk_pixels(d, &d->cur, x, y, k), d->blk[k],
                           k < 4 ? d->ew : d->ew / 2);
    }
    return 0;
}

static int decode_header(ms_dec *d)
{
    int type = (int)get(d, 2);

    if (type > 1 || !(d->qscale = (int)get(d, 5)))
        return -1;
    d->intra_frame = type == 0;
    d->ys = ms_y_dc_scale[d->qscale];
    d->cscale = ms_c_dc_scale[d->qscale];
    if (d->intra_frame) {
        int code = (int)get(d, 5);
        if (code < 0x17 || !(d->slice_h = d->mbh / (code - 0x16)))
            return -1;
        d->rl_c = get012(d);
        d->rl_i = get012(d);
        d->dc_tab = (int)get(d, 1);
        d->no_rounding = 1;
    } else {
        if (!d->slice_h)
            return -1;
        d->use_skip = (int)get(d, 1);
        d->rl_i = d->rl_c = get012(d);
        d->dc_tab = (int)get(d, 1);
        d->mv_tab = (int)get(d, 1);
        d->no_rounding = d->flipflop ? d->no_rounding ^ 1 : 0;
    }
    return 0;
}

int ms_decode(ms_dec *d, const uint8_t *buf, int len, uint8_t *out, int stride, int csp)
{
    int x = 0, y, err = 0;

    d->buf = buf;
    d->pos = 0;
    d->end = 8 * len;
    if (len < 1 || decode_header(d) < 0)
        return -1;
    if (!d->intra_frame && !d->have_ref)
        return 0;

    for (y = 0; y < d->mbh && !err; y++) {
        if (y % d->slice_h == 0) {          /* a new slice: start predicting afresh */
            d->first_line = 1;
            if (y) {
                memset(d->ac[0] + (2 * y) * d->ls, 0, d->ls * sizeof(d->ac[0][0]));
                memset(d->ac[1] + y * d->cs, 0, d->cs * sizeof(d->ac[0][0]));
                memset(d->ac[2] + y * d->cs, 0, d->cs * sizeof(d->ac[0][0]));
            }
        } else {
            d->first_line = 0;
        }
        for (x = 0; x < d->mbw; x++)
            if (d->pos > d->end || decode_mb(d, x, y) < 0) {
                err = 1;
                break;
            }
    }
    if (err) {                              /* keep the rest of the last picture */
        int n;
        for (y--; y < d->mbh; y++, x = 0)
            for (; x < d->mbw; x++)
                for (n = 0; n < 6; n++)
                    transfer8x8_copy(blk_pixels(d, &d->cur, x, y, n), blk_pixels(d, &d->ref, x, y, n),
                                     n < 4 ? d->ew : d->ew / 2);
    } else if (d->intra_frame) {
        /* the extended header after an I-frame: frame rate, bit rate and
         * whether rounding alternates between P-frames */
        int left = d->end - d->pos;
        if (left >= 17 && left < 25) {
            get(d, 16);
            d->flipflop = (int)get(d, 1);
        } else if (left < 17) {
            d->flipflop = 0;
        }
    }
    image_setedges(&d->cur, d->ew, d->eh, d->mbw * 16, d->mbh * 16, 0);
    image_swap(&d->cur, &d->ref);
    d->have_ref = 1;

    if (out) {
        uint8_t *dst[4] = { out, NULL, NULL, NULL };
        int dst_stride[4] = { stride, 0, 0, 0 };
        if (csp == XVID_CSP_I420) {
            dst[1] = out + stride * d->height;
            dst[2] = dst[1] + (stride / 2) * ((d->height + 1) / 2);
            dst_stride[1] = dst_stride[2] = stride / 2;
        }
        image_output(&d->ref, d->width, d->height, d->ew, dst, dst_stride, csp, 0);
    }
    return err ? -1 : 1;
}
