/*
 * aacdec.c: AAC-LC decoder for aviplay.
 *
 * Copyright (c) 2005-2006 Oded Shimon ( ods15 ods15 dyndns org )
 * Copyright (c) 2006-2007 Maxim Gavrilov ( maxim.gavrilov gmail com )
 * Copyright (C) 2026 M. Glargaard, aka graybox (this version for tinyvid)
 *
 * This file follows FFmpeg's AAC decoder (libavcodec/aac.c of FFmpeg
 * 0.5) and like it is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License as
 * published by the Free Software Foundation; either version 2.1 of the
 * License, or (at your option) any later version. It is distributed in
 * the hope that it will be useful, but WITHOUT ANY WARRANTY; without even
 * the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE. See the GNU Lesser General Public License
 * (dist/licenses/LGPL-2.1.txt).
 *
 * AAC (MPEG-4 Low Complexity profile) is an MDCT codec: an access unit
 * holds 1024 samples a channel, as one long window or eight short ones,
 * in channel elements (one channel, or a pair sharing their window). Per
 * scalefactor band a code book and a scale; Huffman-coded quantized
 * values; mid/side and intensity stereo, noise for bands not coded (PNS)
 * and temporal noise shaping. Left out: AAC Main's prediction, LTP,
 * coupling channels (rare in films; such units come out silent) and SBR
 * (HE-AAC: the core plays alone).
 *
 * Unlike FFmpeg 0.5 this decoder makes the windows exactly as the
 * standard gives them (long start and stop windows too), with a plainly
 * scaled inverse MDCT, and decodes the quantized values first, so the
 * pulses are added before they are scaled.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "aacdec.h"
#include "aactab.h"
#include "vlc.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { ONLY_LONG, LONG_START, EIGHT_SHORT, LONG_STOP };
enum { EL_SCE, EL_CPE, EL_CCE, EL_LFE, EL_DSE, EL_PCE, EL_FIL, EL_END };
enum { ZERO_BT = 0, ESC_BT = 11, NOISE_BT = 13, INTENSITY_BT2 = 14, INTENSITY_BT = 15 };
enum { ROLE_C, ROLE_L, ROLE_R, ROLE_SL, ROLE_SR, ROLE_BC, ROLE_LFE };

#define MAX_CH  8
#define PAD     1024                /* zero bytes after an access unit */

typedef struct {
    int nbits;
    float *tcos, *tsin;
    float (*w)[2];
    uint16_t *rev;
} mdct_t;

typedef struct {
    int ws, ws_prev;                /* window sequence, this unit's and before */
    int kb, kb_prev;                /* window shape: 1 = KBD, 0 = sine */
    int max_sfb, num_windows, num_groups;
    int group_len[8];
    const uint16_t *swb;
    int num_swb, tns_max;
} ics_t;

typedef struct {
    ics_t ics;
    uint8_t band[128], run_end[128];
    float sf[128];
    int tns, n_filt[8], tlen[8][4], order[8][4], dir[8][4];
    float tcoef[8][4][20];
    int npulse, ppos[4], pamp[4];
    int q[1024];
    float coef[1024];
    float saved[1024];
    float out[1024];
    int role;
} chan_t;

struct aac_dec {
    int sri, chan_config, object;
    vlc_t sf_vlc, cb_vlc[11];
    mdct_t m_long, m_short;
    float kbd_long[1024], kbd_short[128], sine_long[1024], sine_short[128];
    float iq[16];                   /* |q|^(4/3) */
    float buf[2048];
    int32_t rnd;
    chan_t ch[MAX_CH];
    int nch;                        /* channels of the last unit */
    uint8_t ms_mask[128];
    uint8_t *in;
    int in_cap;
    bits_t gb;
};

static inline int get(aac_dec *d, int n) { return (int)bits_get(&d->gb, n); }
static inline int get1(aac_dec *d) { return (int)bits_get(&d->gb, 1); }

/* 2^(x/4) */
static float pow2q(int x)
{
    static const float q[4] = { 1.0f, 1.18920712f, 1.41421356f, 1.68179283f };
    return (float)ldexp(q[x & 3], x >> 2);
}

/* ------------------------------------------------------------ MDCT */

static int mdct_init(mdct_t *m, int nbits)
{
    int n = 1 << nbits, n4 = n >> 2, fb = nbits - 2, i, j;

    m->nbits = nbits;
    m->tcos = malloc(n4 * sizeof(float));
    m->tsin = malloc(n4 * sizeof(float));
    m->w = malloc((n4 / 2 + 1) * sizeof(*m->w));
    m->rev = malloc(n4 * sizeof(uint16_t));
    if (!m->tcos || !m->tsin || !m->w || !m->rev)
        return -1;
    for (i = 0; i < n4; i++) {
        double alpha = 2 * M_PI * (i + 1.0 / 8.0) / n;
        m->tcos[i] = (float)-cos(alpha);
        m->tsin[i] = (float)-sin(alpha);
    }
    for (i = 0; i <= n4 / 2; i++) {
        double alpha = 2 * M_PI * i / n4;
        m->w[i][0] = (float)cos(alpha);
        m->w[i][1] = (float)sin(alpha);
    }
    for (i = 0; i < n4; i++) {
        int r = 0;
        for (j = 0; j < fb; j++)
            if (i & (1 << j))
                r |= 1 << (fb - 1 - j);
        m->rev[i] = (uint16_t)r;
    }
    return 0;
}

static void mdct_end(mdct_t *m)
{
    free(m->tcos);
    free(m->tsin);
    free(m->w);
    free(m->rev);
}

static void fft(const mdct_t *m, float (*z)[2], int n)
{
    int half, i, j;
    for (half = 1; half < n; half <<= 1) {
        int step = n / (2 * half);
        for (i = 0; i < n; i += 2 * half)
            for (j = 0; j < half; j++) {
                float *a = z[i + j], *b = z[i + j + half];
                float wr = m->w[j * step][0], wi = m->w[j * step][1];
                float tr = b[0] * wr - b[1] * wi, ti = b[0] * wi + b[1] * wr;
                b[0] = a[0] - tr;
                b[1] = a[1] - ti;
                a[0] += tr;
                a[1] += ti;
            }
    }
}

/* The inverse MDCT: n/2 coefficients in, n samples out, as the standard
 * has it: x[i] = 2/n sum X[k] cos(2 pi/n (i + n0) (k + 1/2)) */
static void imdct(const mdct_t *m, float *output, const float *input)
{
    int n = 1 << m->nbits, n2 = n >> 1, n4 = n >> 2, n8 = n >> 3, k;
    float (*z)[2] = (float (*)[2])(output + n4);
    const float *in1 = input, *in2 = input + n2 - 1;
    float scale = -2.0f / (float)n;

    for (k = 0; k < n4; k++, in1 += 2, in2 -= 2) {   /* pre-rotation */
        float *dd = z[m->rev[k]];
        dd[0] = (*in2 * m->tcos[k] - *in1 * m->tsin[k]) * scale;
        dd[1] = (*in2 * m->tsin[k] + *in1 * m->tcos[k]) * scale;
    }
    fft(m, z, n4);
    for (k = 0; k < n8; k++) {                      /* post-rotation */
        int a = n8 - k - 1, b = n8 + k;
        float r0 = z[a][1] * m->tsin[a] - z[a][0] * m->tcos[a];
        float i1 = z[a][1] * m->tcos[a] + z[a][0] * m->tsin[a];
        float r1 = z[b][1] * m->tsin[b] - z[b][0] * m->tcos[b];
        float i0 = z[b][1] * m->tcos[b] + z[b][0] * m->tsin[b];
        z[a][0] = r0;
        z[a][1] = i0;
        z[b][0] = r1;
        z[b][1] = i1;
    }
    for (k = 0; k < n4; k++) {
        output[k] = -output[n2 - k - 1];
        output[n - k - 1] = output[n2 + k];
    }
}

/* the rising half of a Kaiser-Bessel derived window */
static void kbd_window(float *w, double alpha, int n)
{
    double local[1024], sum = 0, a2 = (alpha * M_PI / n) * (alpha * M_PI / n);
    int i, j;
    for (i = 0; i < n; i++) {
        double t = i * (n - i) * a2, bessel = 1.0;
        for (j = 50; j > 0; j--)
            bessel = bessel * t / (j * j) + 1;
        sum += bessel;
        local[i] = sum;
    }
    sum++;
    for (i = 0; i < n; i++)
        w[i] = (float)sqrt(local[i] / sum);
}

/* ------------------------------------------------------------ set-up */

static const int srates[13] = {
    96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000,
    11025, 8000, 7350
};

/* Skip a program config element, after its instance tag. Its channels
 * are taken from the elements as they come instead. */
static void skip_pce(aac_dec *d)
{
    int nf, ns, nb, nl, na, nc, n;
    get(d, 2 + 4);                  /* object type, sampling index */
    nf = get(d, 4); ns = get(d, 4); nb = get(d, 4);
    nl = get(d, 2); na = get(d, 3); nc = get(d, 4);
    if (get1(d)) get(d, 4);         /* mono mixdown */
    if (get1(d)) get(d, 4);         /* stereo mixdown */
    if (get1(d)) get(d, 3);         /* matrix mixdown */
    d->gb.pos += 5 * (nf + ns + nb) + 4 * (nl + na) + 5 * nc;
    d->gb.pos = (d->gb.pos + 7) & ~7;
    n = get(d, 8);                  /* comment bytes */
    d->gb.pos += 8 * n;
}

static int read_object(aac_dec *d)
{
    int o = get(d, 5);
    return o == 31 ? 32 + get(d, 6) : o;
}

static int read_srate(aac_dec *d, int *sri)
{
    int i = get(d, 4), r, k;
    if (i < 13) {
        *sri = i;
        return srates[i];
    }
    r = i == 15 ? get(d, 24) : 0;
    for (k = 0, *sri = -1; k < 13; k++)     /* the nearest of the table */
        if (r >= (srates[k] + (k < 12 ? srates[k + 1] : 0)) / 2) {
            *sri = k;
            break;
        }
    return r;
}

static int parse_asc(aac_dec *d, const uint8_t *asc, int len, int *srate)
{
    int sri;
    memcpy(d->in, asc, (size_t)len);
    memset(d->in + len, 0, PAD);
    d->gb.buf = d->in;
    d->gb.pos = 0;
    d->gb.end = len * 8;

    d->object = read_object(d);
    *srate = read_srate(d, &sri);
    d->chan_config = get(d, 4);
    if (d->object == 5 || d->object == 29) {    /* SBR, PS: the core is in it */
        int ext;
        read_srate(d, &ext);
        d->object = read_object(d);
    }
    if ((d->object != 2 && d->object != 1) || sri < 0 || d->chan_config > 7)
        return -1;
    d->sri = sri;
    *srate = srates[sri];
    if (get1(d))                    /* 960-sample frames */
        return -1;
    if (get1(d))                    /* depends on core coder */
        get(d, 14);
    get1(d);                        /* extension flag */
    if (d->chan_config == 0) {
        get(d, 4);
        skip_pce(d);
    }
    return d->gb.pos <= d->gb.end ? 0 : -1;
}

aac_dec *aac_create(const uint8_t *asc, int len, int *srate, int *channels)
{
    static const uint8_t chans[8] = { 2, 1, 2, 3, 4, 5, 6, 8 };
    aac_dec *d;
    int k;

    if (!asc || len < 2 || len > 256 || !(d = calloc(1, sizeof(*d))))
        return NULL;
    d->in_cap = 4096;
    if (!(d->in = malloc((size_t)d->in_cap + PAD)) || parse_asc(d, asc, len, srate) < 0)
        goto fail;
    *channels = chans[d->chan_config];
    if (vlc_init(&d->sf_vlc, aac_sf_len, aac_sf_sym, 121) < 0)
        goto fail;
    for (k = 0; k < 11; k++)
        if (vlc_init(&d->cb_vlc[k], aac_cb_len[k], aac_cb_sym[k], aac_cb_n[k]) < 0)
            goto fail;
    if (mdct_init(&d->m_long, 11) < 0 || mdct_init(&d->m_short, 8) < 0)
        goto fail;
    kbd_window(d->kbd_long, 4.0, 1024);
    kbd_window(d->kbd_short, 6.0, 128);
    for (k = 0; k < 1024; k++)
        d->sine_long[k] = (float)sin((k + 0.5) * (M_PI / 2048));
    for (k = 0; k < 128; k++)
        d->sine_short[k] = (float)sin((k + 0.5) * (M_PI / 256));
    for (k = 0; k < 16; k++)
        d->iq[k] = (float)pow(k, 4.0 / 3.0);
    aac_reset(d);
    return d;
fail:
    aac_destroy(d);
    return NULL;
}

void aac_destroy(aac_dec *d)
{
    int k;
    if (!d)
        return;
    vlc_free(&d->sf_vlc);
    for (k = 0; k < 11; k++)
        vlc_free(&d->cb_vlc[k]);
    mdct_end(&d->m_long);
    mdct_end(&d->m_short);
    free(d->in);
    free(d);
}

void aac_reset(aac_dec *d)
{
    int c;
    for (c = 0; c < MAX_CH; c++) {
        memset(d->ch[c].saved, 0, sizeof(d->ch[c].saved));
        d->ch[c].ics.ws = d->ch[c].ics.ws_prev = ONLY_LONG;
        d->ch[c].ics.kb = d->ch[c].ics.kb_prev = 0;
    }
    d->rnd = 0x1f2e3d4c;
}

/* ------------------------------------------------------------ syntax */

static int ics_info(aac_dec *d, ics_t *ics)
{
    int i;
    if (get1(d))                    /* reserved */
        return -1;
    ics->ws_prev = ics->ws;
    ics->ws = get(d, 2);
    ics->kb_prev = ics->kb;
    ics->kb = get1(d);
    ics->num_groups = 1;
    ics->group_len[0] = 1;
    if (ics->ws == EIGHT_SHORT) {
        ics->max_sfb = get(d, 4);
        for (i = 0; i < 7; i++) {
            if (get1(d))
                ics->group_len[ics->num_groups - 1]++;
            else
                ics->group_len[ics->num_groups++] = 1;
        }
        ics->num_windows = 8;
        ics->swb = aac_swb_short[d->sri];
        ics->num_swb = aac_num_swb_128[d->sri];
        ics->tns_max = aac_tns_max_bands_128[d->sri];
    } else {
        ics->max_sfb = get(d, 6);
        ics->num_windows = 1;
        ics->swb = aac_swb_long[d->sri];
        ics->num_swb = aac_num_swb_1024[d->sri];
        ics->tns_max = aac_tns_max_bands_1024[d->sri];
        if (get1(d))                /* predictor data: AAC Main, LTP */
            return -1;
    }
    return ics->max_sfb > ics->num_swb ? -1 : 0;
}

static int section_data(aac_dec *d, chan_t *c)
{
    const ics_t *ics = &c->ics;
    int g, idx = 0, bits = ics->ws == EIGHT_SHORT ? 3 : 5, esc = (1 << bits) - 1;
    for (g = 0; g < ics->num_groups; g++) {
        int k = 0;
        while (k < ics->max_sfb) {
            int end = k, incr, type = get(d, 4);
            if (type == 12)
                return -1;
            while ((incr = get(d, bits)) == esc && d->gb.pos < d->gb.end)
                end += incr;
            end += incr;
            if (end > ics->max_sfb)
                return -1;
            for (; k < end; k++) {
                c->band[idx] = (uint8_t)type;
                c->run_end[idx++] = (uint8_t)end;
            }
        }
    }
    return 0;
}

static int scalefactors(aac_dec *d, chan_t *c, int global_gain)
{
    const ics_t *ics = &c->ics;
    int g, i, idx = 0, gain = global_gain, nrg = global_gain - 90, is = 0, first = 1;
    for (g = 0; g < ics->num_groups; g++)
        for (i = 0; i < ics->max_sfb; i++, idx++) {
            int t = c->band[idx];
            if (t == ZERO_BT) {
                c->sf[idx] = 0;
            } else if (t == INTENSITY_BT || t == INTENSITY_BT2) {
                is += vlc_get(&d->gb, &d->sf_vlc) - 60;
                if (is < -155 || is > 155)
                    return -1;
                c->sf[idx] = pow2q(-is);
            } else if (t == NOISE_BT) {
                if (first) {
                    nrg += get(d, 9) - 256;
                    first = 0;
                } else {
                    nrg += vlc_get(&d->gb, &d->sf_vlc) - 60;
                }
                if (nrg < -100 || nrg > 255)
                    return -1;
                c->sf[idx] = pow2q(nrg);
            } else {
                gain += vlc_get(&d->gb, &d->sf_vlc) - 60;
                if (gain < 0 || gain > 255)
                    return -1;
                c->sf[idx] = pow2q(gain - 100);
            }
        }
    return 0;
}

static int tns_data(aac_dec *d, chan_t *c)
{
    const ics_t *ics = &c->ics;
    int is8 = ics->ws == EIGHT_SHORT, w, f, i;
    for (w = 0; w < ics->num_windows; w++) {
        if ((c->n_filt[w] = get(d, 2 - is8))) {
            int res = get1(d);
            for (f = 0; f < c->n_filt[w]; f++) {
                c->tlen[w][f] = get(d, 6 - 2 * is8);
                if ((c->order[w][f] = get(d, 5 - 2 * is8)) > (is8 ? 7 : 12)) {
                    c->order[w][f] = 0;
                    return -1;
                }
                if (c->order[w][f]) {
                    int compress, len;
                    const float *map;
                    c->dir[w][f] = get1(d);
                    compress = get1(d);
                    len = res + 3 - compress;
                    map = aac_tns_map[2 * compress + res];
                    for (i = 0; i < c->order[w][f]; i++)
                        c->tcoef[w][f][i] = map[get(d, len)];
                }
            }
        }
    }
    return 0;
}

/* The quantized values of the bands, in window order (128 a window) */
static int spectral_data(aac_dec *d, chan_t *c)
{
    const ics_t *ics = &c->ics;
    const uint16_t *off = ics->swb;
    int *q = c->q, g, i, idx = 0;

    memset(c->q, 0, sizeof(c->q));
    for (g = 0; g < ics->num_groups; g++) {
        for (i = 0; i < ics->max_sfb; i++, idx++) {
            int t = c->band[idx], w;
            if (t == ZERO_BT || t >= NOISE_BT)
                continue;
            for (w = 0; w < ics->group_len[g]; w++) {
                int k, *o = q + w * 128;
                const vlc_t *v = &d->cb_vlc[t - 1];
                for (k = off[i]; k < off[i + 1];) {
                    int s = vlc_get(&d->gb, v), j, n, val[4];
                    if (s >= aac_cb_n[t - 1])
                        return -1;
                    switch (t) {
                    case 1: case 2:
                        val[0] = s / 27 - 1; val[1] = s / 9 % 3 - 1;
                        val[2] = s / 3 % 3 - 1; val[3] = s % 3 - 1; n = 4; break;
                    case 3: case 4:
                        val[0] = s / 27; val[1] = s / 9 % 3;
                        val[2] = s / 3 % 3; val[3] = s % 3; n = 4; break;
                    case 5: case 6:
                        val[0] = s / 9 - 4; val[1] = s % 9 - 4; n = 2; break;
                    case 7: case 8:
                        val[0] = s / 8; val[1] = s % 8; n = 2; break;
                    case 9: case 10:
                        val[0] = s / 13; val[1] = s % 13; n = 2; break;
                    default:
                        val[0] = s / 17; val[1] = s % 17; n = 2; break;
                    }
                    if (t >= 3 && t != 5 && t != 6) {    /* unsigned: signs follow */
                        for (j = 0; j < n; j++)
                            if (val[j] && get1(d))
                                val[j] = -val[j];
                        if (t == ESC_BT)
                            for (j = 0; j < 2; j++)
                                if (val[j] == 16 || val[j] == -16) {
                                    int e = 4, m;   /* N: 4 + ones, at most 12 */
                                    while (e <= 12 && get1(d))
                                        e++;
                                    if (e > 12)
                                        return -1;
                                    m = (1 << e) + get(d, e);
                                    val[j] = val[j] < 0 ? -m : m;
                                }
                    }
                    for (j = 0; j < n; j++)
                        o[k + j] = val[j];
                    k += n;
                }
                if (d->gb.pos > d->gb.end)
                    return -1;
            }
        }
        q += ics->group_len[g] * 128;
    }
    return 0;
}

/* Scale the quantized values: |q|^(4/3) * 2^((sf - 100)/4); noise for
 * PNS bands */
static void dequantize(aac_dec *d, chan_t *c)
{
    const ics_t *ics = &c->ics;
    const uint16_t *off = ics->swb;
    int g, i, idx = 0, base = 0, k, w;

    memset(c->coef, 0, sizeof(c->coef));
    for (g = 0; g < ics->num_groups; g++) {
        for (i = 0; i < ics->max_sfb; i++, idx++) {
            int t = c->band[idx];
            float sf = c->sf[idx];
            if (t == ZERO_BT || t == INTENSITY_BT || t == INTENSITY_BT2)
                continue;
            for (w = 0; w < ics->group_len[g]; w++) {
                float *o = c->coef + base + w * 128;
                const int *q = c->q + base + w * 128;
                if (t == NOISE_BT) {
                    float e = 0, s;
                    for (k = off[i]; k < off[i + 1]; k++) {
                        d->rnd = (int32_t)((uint32_t)d->rnd * 1664525u + 1013904223u);
                        o[k] = (float)d->rnd;
                        e += o[k] * o[k];
                    }
                    s = e > 0 ? sf / (float)sqrt(e) : 0;
                    for (k = off[i]; k < off[i + 1]; k++)
                        o[k] *= s;
                } else {
                    for (k = off[i]; k < off[i + 1]; k++) {
                        int v = q[k], a = v < 0 ? -v : v;
                        float m = a < 16 ? d->iq[a] : (float)pow(a, 4.0 / 3.0);
                        o[k] = (v < 0 ? -m : m) * sf;
                    }
                }
            }
        }
        base += ics->group_len[g] * 128;
    }
}

static int ics(aac_dec *d, chan_t *c, int common_window)
{
    int global_gain = get(d, 8), k;

    if (!common_window && ics_info(d, &c->ics) < 0)
        return -1;
    if (section_data(d, c) < 0 || scalefactors(d, c, global_gain) < 0)
        return -1;
    c->npulse = 0;
    if (get1(d)) {                  /* pulses: added to the quantized values */
        int swb, pos;
        if (c->ics.ws == EIGHT_SHORT)
            return -1;
        c->npulse = get(d, 2) + 1;
        swb = get(d, 6);
        if (swb >= c->ics.num_swb)
            return -1;
        pos = c->ics.swb[swb];
        for (k = 0; k < c->npulse; k++) {
            pos += get(d, 5);
            if (pos > 1023)
                return -1;
            c->ppos[k] = pos;
            c->pamp[k] = get(d, 4);
        }
    }
    if ((c->tns = get1(d)) && tns_data(d, c) < 0)
        return -1;
    if (get1(d))                    /* gain control (SSR) */
        return -1;
    if (spectral_data(d, c) < 0)
        return -1;
    for (k = 0; k < c->npulse; k++) {
        int *v = &c->q[c->ppos[k]];
        *v += *v > 0 ? c->pamp[k] : -c->pamp[k];
    }
    return 0;
}

/* ------------------------------------------------------------ stereo */

static void mid_side(chan_t *c0, chan_t *c1, const uint8_t *mask)
{
    const ics_t *ics = &c0->ics;
    const uint16_t *off = ics->swb;
    int g, i, w, k, idx = 0, base = 0;
    for (g = 0; g < ics->num_groups; g++) {
        for (i = 0; i < ics->max_sfb; i++, idx++)
            if (mask[idx] && c0->band[idx] < NOISE_BT && c1->band[idx] < NOISE_BT)
                for (w = 0; w < ics->group_len[g]; w++) {
                    float *a = c0->coef + base + w * 128, *b = c1->coef + base + w * 128;
                    for (k = off[i]; k < off[i + 1]; k++) {
                        float t = a[k] - b[k];
                        a[k] += b[k];
                        b[k] = t;
                    }
                }
        base += ics->group_len[g] * 128;
    }
}

static void intensity(chan_t *c0, chan_t *c1, const uint8_t *mask, int ms)
{
    const ics_t *ics = &c1->ics;
    const uint16_t *off = ics->swb;
    int g, i, w, k, idx = 0, base = 0;
    for (g = 0; g < ics->num_groups; g++) {
        for (i = 0; i < ics->max_sfb; i++, idx++) {
            int t = c1->band[idx];
            float s;
            if (t != INTENSITY_BT && t != INTENSITY_BT2)
                continue;
            s = t == INTENSITY_BT ? c1->sf[idx] : -c1->sf[idx];
            if (ms && mask[idx])
                s = -s;
            for (w = 0; w < ics->group_len[g]; w++) {
                const float *a = c0->coef + base + w * 128;
                float *b = c1->coef + base + w * 128;
                for (k = off[i]; k < off[i + 1]; k++)
                    b[k] = s * a[k];
            }
        }
        base += ics->group_len[g] * 128;
    }
}

static int cpe(aac_dec *d, chan_t *c0, chan_t *c1)
{
    int common = get1(d), ms = 0;
    if (common) {
        int kb = c1->ics.kb;
        if (ics_info(d, &c0->ics) < 0)
            return -1;
        c1->ics = c0->ics;          /* the same windows, */
        c1->ics.kb_prev = kb;       /* after its own last shape */
        ms = get(d, 2);
        if (ms == 3)
            return -1;
        if (ms == 1) {
            int n = c0->ics.num_groups * c0->ics.max_sfb, k;
            for (k = 0; k < n; k++)
                d->ms_mask[k] = (uint8_t)get1(d);
        } else if (ms == 2) {
            memset(d->ms_mask, 1, sizeof(d->ms_mask));
        }
    }
    if (ics(d, c0, common) < 0 || ics(d, c1, common) < 0)
        return -1;
    dequantize(d, c0);
    dequantize(d, c1);
    if (ms)
        mid_side(c0, c1, d->ms_mask);
    intensity(c0, c1, d->ms_mask, ms);
    return 0;
}

/* ------------------------------------------------------------ filters */

static void apply_tns(chan_t *c)
{
    const ics_t *ics = &c->ics;
    int mmm = ics->tns_max < ics->max_sfb ? ics->tns_max : ics->max_sfb;
    int w, f, m, i, j;

    for (w = 0; w < ics->num_windows; w++) {
        int bottom = ics->num_swb;
        for (f = 0; f < c->n_filt[w]; f++) {
            int top = bottom, order = c->order[w][f], start, end, size, inc;
            float lpc[20];
            bottom = top - c->tlen[w][f] > 0 ? top - c->tlen[w][f] : 0;
            if (!order)
                continue;
            for (i = 0; i < order; i++) {   /* reflection to LPC coefficients */
                float r = -c->tcoef[w][f][i];
                lpc[i] = r;
                for (j = 0; j < (i + 1) >> 1; j++) {
                    float fw = lpc[j], bw = lpc[i - 1 - j];
                    lpc[j] = fw + r * bw;
                    lpc[i - 1 - j] = bw + r * fw;
                }
            }
            start = ics->swb[bottom < mmm ? bottom : mmm];
            end = ics->swb[top < mmm ? top : mmm];
            if ((size = end - start) <= 0)
                continue;
            if (c->dir[w][f]) {
                inc = -1;
                start = end - 1;
            } else {
                inc = 1;
            }
            start += w * 128;
            for (m = 0; m < size; m++, start += inc)
                for (i = 1; i <= (m < order ? m : order); i++)
                    c->coef[start] -= c->coef[start - i * inc] * lpc[i - 1];
        }
    }
}

/* Inverse MDCT, the window of this unit's sequence and shape (and the
 * last unit's shape on its left), overlap-add: 1024 samples into out */
static void synthesis(aac_dec *d, chan_t *c)
{
    const ics_t *ics = &c->ics;
    const float *lp = ics->kb_prev ? d->kbd_long : d->sine_long;
    const float *lc = ics->kb ? d->kbd_long : d->sine_long;
    const float *sp = ics->kb_prev ? d->kbd_short : d->sine_short;
    const float *sc = ics->kb ? d->kbd_short : d->sine_short;
    float *z = d->buf;
    int n, w;

    if (ics->ws != EIGHT_SHORT) {
        imdct(&d->m_long, z, c->coef);
        if (ics->ws == LONG_STOP) {
            for (n = 0; n < 448; n++)
                z[n] = 0;
            for (n = 0; n < 128; n++)
                z[448 + n] *= sp[n];
        } else {
            for (n = 0; n < 1024; n++)
                z[n] *= lp[n];
        }
        if (ics->ws == LONG_START) {
            for (n = 0; n < 128; n++)
                z[1472 + n] *= sc[127 - n];
            for (n = 1600; n < 2048; n++)
                z[n] = 0;
        } else {
            for (n = 0; n < 1024; n++)
                z[1024 + n] *= lc[1023 - n];
        }
    } else {
        float s[256];
        memset(z, 0, 2048 * sizeof(float));
        for (w = 0; w < 8; w++) {
            const float *left = w ? sc : sp;
            float *o = z + 448 + 128 * w;
            imdct(&d->m_short, s, c->coef + 128 * w);
            for (n = 0; n < 128; n++) {
                o[n] += s[n] * left[n];
                o[128 + n] += s[128 + n] * sc[127 - n];
            }
        }
    }
    for (n = 0; n < 1024; n++) {
        c->out[n] = z[n] + c->saved[n];
        c->saved[n] = z[1024 + n];
    }
}

/* ------------------------------------------------------------ units */

static int16_t clip16f(float v)
{
    if (v >= 32767.0f) return 32767;
    if (v <= -32768.0f) return -32768;
    return (int16_t)(v < 0 ? v - 0.5f : v + 0.5f);
}

/* All channels to stereo: front left/right, centre and surrounds at
 * -3 dB, LFE left out, scaled so the sum can't clip (as ffmpeg's -ac 2) */
static void downmix(aac_dec *d, int16_t *out)
{
    float wl[MAX_CH], wr[MAX_CH], sum_l = 0, sum_r = 0, gl, gr;
    int c, n, nc = d->nch;
    static const float h = 0.70710678f;

    if (nc == 1) {                  /* mono */
        for (n = 0; n < AAC_FRAMES; n++)
            out[2 * n] = out[2 * n + 1] = clip16f(d->ch[0].out[n]);
        return;
    }
    for (c = 0; c < nc; c++) {
        switch (d->ch[c].role) {
        case ROLE_L:   wl[c] = 1; wr[c] = 0; break;
        case ROLE_R:   wl[c] = 0; wr[c] = 1; break;
        case ROLE_C:   wl[c] = h; wr[c] = h; break;
        case ROLE_SL:  wl[c] = h; wr[c] = 0; break;
        case ROLE_SR:  wl[c] = 0; wr[c] = h; break;
        case ROLE_BC:  wl[c] = h * h; wr[c] = h * h; break;
        default:       wl[c] = 0; wr[c] = 0; break;
        }
        sum_l += wl[c];
        sum_r += wr[c];
    }
    gl = sum_l > 1 ? 1 / sum_l : 1;
    gr = sum_r > 1 ? 1 / sum_r : 1;
    if (gr < gl) gl = gr;           /* the same for both sides */
    for (n = 0; n < AAC_FRAMES; n++) {
        float l = 0, r = 0;
        for (c = 0; c < nc; c++) {
            float v = d->ch[c].out[n];
            l += wl[c] * v;
            r += wr[c] * v;
        }
        out[2 * n] = clip16f(l * gl);
        out[2 * n + 1] = clip16f(r * gl);
    }
}

static int raw_data_block(aac_dec *d)
{
    int nch = 0, cpes = 0, count = 0;

    for (;;) {
        int type = get(d, 3), id, cnt;
        if (d->gb.pos > d->gb.end || ++count > 64)
            return -1;
        if (type == EL_END)
            break;
        id = get(d, 4);
        switch (type) {
        case EL_SCE:
        case EL_LFE:
            if (nch >= MAX_CH)
                return -1;
            /* a single channel before any pair is the centre (or mono);
             * after pairs a back centre */
            d->ch[nch].role = type == EL_LFE ? ROLE_LFE : cpes ? ROLE_BC : ROLE_C;
            if (ics(d, &d->ch[nch], 0) < 0)
                return -1;
            dequantize(d, &d->ch[nch]);
            nch++;
            break;
        case EL_CPE:
            if (nch + 2 > MAX_CH)
                return -1;
            d->ch[nch].role = cpes ? ROLE_SL : ROLE_L;
            d->ch[nch + 1].role = cpes ? ROLE_SR : ROLE_R;
            if (cpe(d, &d->ch[nch], &d->ch[nch + 1]) < 0)
                return -1;
            nch += 2;
            cpes++;
            break;
        case EL_DSE:
            {
                int align = get1(d);
                cnt = get(d, 8);
                if (cnt == 255)
                    cnt += get(d, 8);
                if (align)
                    d->gb.pos = (d->gb.pos + 7) & ~7;
                d->gb.pos += 8 * cnt;
            }
            break;
        case EL_PCE:
            skip_pce(d);
            break;
        case EL_FIL:
            cnt = id;
            if (cnt == 15)
                cnt += get(d, 8) - 1;
            d->gb.pos += 8 * cnt;   /* SBR, dynamic range: not used */
            break;
        default:                    /* coupling channel */
            return -1;
        }
    }
    if (!nch)
        return -1;
    d->nch = nch;
    return 0;
}

int aac_decode(aac_dec *d, const uint8_t *au, int len, int16_t *out)
{
    int c;

    if (len <= 0 || len > 65536)
        goto silence;
    if (len > d->in_cap) {
        uint8_t *p = realloc(d->in, (size_t)len + PAD);
        if (!p)
            goto silence;
        d->in = p;
        d->in_cap = len;
    }
    memcpy(d->in, au, (size_t)len);
    memset(d->in + len, 0, PAD);
    d->gb.buf = d->in;
    d->gb.pos = 0;
    d->gb.end = len * 8;
    if (raw_data_block(d) < 0)
        goto silence;
    for (c = 0; c < d->nch; c++) {
        if (d->ch[c].tns)
            apply_tns(&d->ch[c]);
        synthesis(d, &d->ch[c]);
    }
    downmix(d, out);
    return AAC_FRAMES;
silence:
    memset(out, 0, AAC_FRAMES * 2 * sizeof(int16_t));
    return 0;
}
