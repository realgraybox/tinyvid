/*
 * wmadec.c: WMA (Windows Media Audio v1 and v2) decoder for aviplay.
 *
 * Copyright (c) 2002 The FFmpeg Project
 * Copyright (C) 2026 M. Glargaard, aka graybox (this version for tinyvid)
 *
 * This file is a port of FFmpeg's WMA decoder (libavcodec/wmadec.c and
 * wma.c, with its MDCT), and like it is free software; you can
 * redistribute it and/or modify it under the terms of the GNU Lesser
 * General Public License as published by the Free Software Foundation;
 * either version 2.1 of the License, or (at your option) any later
 * version. It is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Lesser
 * General Public License (dist/licenses/LGPL-2.1.txt).
 *
 * WMA is an MDCT codec: frames of 512, 1024 or 2048 samples a channel,
 * made of blocks of that size or smaller ones; a spectral envelope
 * ("exponents", by Huffman codes or line spectral pairs), run-level coded
 * coefficients, noise for the bands not coded, mid/side stereo. Packets
 * ("superframes") of block_align bytes hold whole frames, and with the
 * bit reservoir a frame can run on into the next packet.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "wmadec.h"
#include "wmatab.h"
#include "vlc.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define BLOCK_MIN_BITS     7
#define BLOCK_MAX_BITS     11
#define BLOCK_MAX_SIZE     (1 << BLOCK_MAX_BITS)
#define BLOCK_NB_SIZES     (BLOCK_MAX_BITS - BLOCK_MIN_BITS + 1)
#define HIGH_BAND_MAX_SIZE 16
#define NB_LSP_COEFS       10
#define MAX_SUPERFRAME     16384
#define NOISE_TAB_SIZE     8192
#define LSP_POW_BITS       7
#define PAD                128     /* bytes to read past the end */

/* inverse MDCT of 2^nbits samples (FFT of a quarter of that) */
typedef struct {
    int nbits;
    float *tcos, *tsin;
    float (*w)[2];              /* FFT twiddles: e^(2 pi i k / n4) */
    uint16_t *rev;              /* bit reversal */
} mdct_t;

struct wma_dec {
    int version, channels, srate, block_align;
    int use_bit_reservoir, use_variable_block_len, use_exp_vlc, use_noise_coding;
    int byte_offset_bits;
    vlc_t exp_vlc, hgain_vlc, coef_vlc[2];
    uint16_t *run_table[2];
    float *level_table[2];

    int exponent_sizes[BLOCK_NB_SIZES];
    uint16_t exponent_bands[BLOCK_NB_SIZES][25];
    int high_band_start[BLOCK_NB_SIZES];
    int coefs_start;
    int coefs_end[BLOCK_NB_SIZES];
    int exponent_high_sizes[BLOCK_NB_SIZES];
    int exponent_high_bands[BLOCK_NB_SIZES][HIGH_BAND_MAX_SIZE];
    int high_band_coded[2][HIGH_BAND_MAX_SIZE];
    int high_band_values[2][HIGH_BAND_MAX_SIZE];

    int frame_len, frame_len_bits, nb_block_sizes;
    int reset_block_lengths, block_len_bits, next_block_len_bits, prev_block_len_bits;
    int block_len, block_pos;
    int ms_stereo;
    int channel_coded[2], exponents_bsize[2], exponents_initialized[2];
    float max_exponent[2];
    float exponents[2][BLOCK_MAX_SIZE];
    float coefs1[2][BLOCK_MAX_SIZE];
    float coefs[2][BLOCK_MAX_SIZE];
    float output[BLOCK_MAX_SIZE * 2];
    float frame_out[2][BLOCK_MAX_SIZE * 2];
    mdct_t mdct[BLOCK_NB_SIZES];
    float *windows[BLOCK_NB_SIZES];

    bits_t gb;
    uint8_t *packet;            /* the packet, with room to read past its end */
    uint8_t last_superframe[MAX_SUPERFRAME + PAD];
    int last_bitoffset, last_superframe_len;
    int flushed;

    float noise_table[NOISE_TAB_SIZE];
    int noise_index;
    float noise_mult;
    float pow_tab[156];         /* 10^((i - 60) / 16) */
    float lsp_cos_table[BLOCK_MAX_SIZE];
    float lsp_pow_e_table[256];
    float lsp_pow_m_table1[1 << LSP_POW_BITS];
    float lsp_pow_m_table2[1 << LSP_POW_BITS];
};

static inline int get(wma_dec *s, int n) { return (int)bits_get(&s->gb, n); }
static inline int left(const wma_dec *s) { return s->gb.end - s->gb.pos; }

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

/* in-place inverse FFT of n complex numbers in bit-reversed order */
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

/* the inverse MDCT: n/2 coefficients in, n samples out */
static void imdct(const mdct_t *m, float *output, const float *input)
{
    int n = 1 << m->nbits, n2 = n >> 1, n4 = n >> 2, n8 = n >> 3, k;
    float (*z)[2] = (float (*)[2])(output + n4);
    const float *in1 = input, *in2 = input + n2 - 1;

    for (k = 0; k < n4; k++, in1 += 2, in2 -= 2) {   /* pre-rotation */
        float *d = z[m->rev[k]];
        d[0] = *in2 * m->tcos[k] - *in1 * m->tsin[k];
        d[1] = *in2 * m->tsin[k] + *in1 * m->tcos[k];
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

/* ------------------------------------------------------------ set-up */

static int coef_table_init(wma_dec *s, int t, int k)
{
    static const uint16_t *const code[6] = { wma_coef0, wma_coef1, wma_coef2,
                                             wma_coef3, wma_coef4, wma_coef5 };
    static const uint16_t *const levels[6] = { wma_levels0, wma_levels1, wma_levels2,
                                               wma_levels3, wma_levels4, wma_levels5 };
    static const int n_code[6] = { sizeof(wma_coef0) / 2, sizeof(wma_coef1) / 2,
                                   sizeof(wma_coef2) / 2, sizeof(wma_coef3) / 2,
                                   sizeof(wma_coef4) / 2, sizeof(wma_coef5) / 2 };
    static const int n_levels[6] = { sizeof(wma_levels0) / 2, sizeof(wma_levels1) / 2,
                                     sizeof(wma_levels2) / 2, sizeof(wma_levels3) / 2,
                                     sizeof(wma_levels4) / 2, sizeof(wma_levels5) / 2 };
    int n = n_code[k], i, j, l, level, r;
    uint8_t *len = calloc(n, 1);
    uint16_t *sym = calloc(n, sizeof(uint16_t));

    s->run_table[t] = calloc(n, sizeof(uint16_t));
    s->level_table[t] = calloc(n, sizeof(float));
    if (!len || !sym || !s->run_table[t] || !s->level_table[t]) {
        free(len);
        free(sym);
        return -1;
    }
    for (i = 0; i < n; i++) {
        len[i] = (uint8_t)(code[k][i] >> 11);
        sym[i] = code[k][i] & 2047;
    }
    r = vlc_init(&s->coef_vlc[t], len, sym, n);
    free(len);
    free(sym);
    /* symbols 0 and 1 are escape and end; then the runs of each level */
    for (i = 2, level = 1, l = 0; i < n && l < n_levels[k]; level++, l++)
        for (j = 0; j < levels[k][l] && i < n; j++, i++) {
            s->run_table[t][i] = (uint16_t)j;
            s->level_table[t][i] = (float)level;
        }
    return r;
}

wma_dec *wma_create(int version, int channels, int srate, int avgbytes,
                    int block_align, const uint8_t *extra, int extra_len)
{
    wma_dec *s;
    int flags2 = 0, bit_rate = avgbytes * 8, sample_rate1, i, k, coef_table;
    float bps, bps1, high_freq;

    if (srate <= 0 || srate > 50000 || channels < 1 || channels > 2 || bit_rate <= 0 ||
        block_align <= 0 || block_align > MAX_SUPERFRAME || (version != 1 && version != 2))
        return NULL;
    if (!(s = calloc(1, sizeof(*s))))
        return NULL;
    s->version = version;
    s->channels = channels;
    s->srate = srate;
    s->block_align = block_align;

    if (version == 1 && extra_len >= 4)
        flags2 = extra[2] | extra[3] << 8;
    else if (version == 2 && extra_len >= 6)
        flags2 = extra[4] | extra[5] << 8;
    s->use_exp_vlc = flags2 & 1;
    s->use_bit_reservoir = flags2 & 2;
    s->use_variable_block_len = flags2 & 4;
    if (version == 2 && extra_len >= 8 && flags2 == 0xd)
        s->use_variable_block_len = 0;      /* as FFmpeg does (its issue 1503) */
    s->max_exponent[0] = s->max_exponent[1] = 1.0f;

    if (srate <= 16000)
        s->frame_len_bits = 9;
    else if (srate <= 22050 || (srate <= 32000 && version == 1))
        s->frame_len_bits = 10;
    else
        s->frame_len_bits = 11;
    s->frame_len = 1 << s->frame_len_bits;
    s->block_len_bits = s->next_block_len_bits = s->prev_block_len_bits = s->frame_len_bits;
    if (s->use_variable_block_len) {
        int nb = ((flags2 >> 3) & 3) + 1, nb_max = s->frame_len_bits - BLOCK_MIN_BITS;
        if (bit_rate / channels >= 32000)
            nb += 2;
        s->nb_block_sizes = (nb > nb_max ? nb_max : nb) + 1;
    } else {
        s->nb_block_sizes = 1;
    }

    /* rate dependent parameters */
    s->use_noise_coding = 1;
    high_freq = srate * 0.5f;
    sample_rate1 = srate;
    if (version == 2)
        sample_rate1 = srate >= 44100 ? 44100 : srate >= 22050 ? 22050 :
                       srate >= 16000 ? 16000 : srate >= 11025 ? 11025 :
                       srate >= 8000 ? 8000 : srate;
    bps = (float)bit_rate / (float)(channels * srate);
    {
        int v = (int)(bps * s->frame_len / 8.0 + 0.5), lg = 0;
        while (v > 1) {
            v >>= 1;
            lg++;
        }
        s->byte_offset_bits = lg + 2;
    }
    if (s->byte_offset_bits + 3 > 25) {
        free(s);
        return NULL;
    }
    bps1 = channels == 2 ? bps * 1.6f : bps;
    if (sample_rate1 == 44100) {
        if (bps1 >= 0.61f) s->use_noise_coding = 0;
        else high_freq *= 0.4f;
    } else if (sample_rate1 == 22050) {
        if (bps1 >= 1.16f) s->use_noise_coding = 0;
        else if (bps1 >= 0.72f) high_freq *= 0.7f;
        else high_freq *= 0.6f;
    } else if (sample_rate1 == 16000) {
        high_freq *= bps > 0.5f ? 0.5f : 0.3f;
    } else if (sample_rate1 == 11025) {
        high_freq *= 0.7f;
    } else if (sample_rate1 == 8000) {
        if (bps <= 0.625f) high_freq *= 0.5f;
        else if (bps > 0.75f) s->use_noise_coding = 0;
        else high_freq *= 0.65f;
    } else {
        high_freq *= bps >= 0.8f ? 0.75f : bps >= 0.6f ? 0.6f : 0.5f;
    }

    /* the scale factor bands for each block size */
    s->coefs_start = version == 1 ? 3 : 0;
    for (k = 0; k < s->nb_block_sizes; k++) {
        int block_len = s->frame_len >> k, pos, lpos, j, n;
        const uint8_t *table = NULL;

        if (version == 1) {
            lpos = 0;
            for (i = 0; i < 25; i++) {
                pos = (block_len * 2 * wma_critical_freqs[i] + (srate >> 1)) / srate;
                if (pos > block_len)
                    pos = block_len;
                s->exponent_bands[0][i] = (uint16_t)(pos - lpos);
                if (pos >= block_len) {
                    i++;
                    break;
                }
                lpos = pos;
            }
            s->exponent_sizes[0] = i;
        } else {
            int a = s->frame_len_bits - BLOCK_MIN_BITS - k;
            if (a < 3)
                table = srate >= 44100 ? wma_band_44100[a] : srate >= 32000 ? wma_band_32000[a] :
                        srate >= 22050 ? wma_band_22050[a] : NULL;
            if (table) {
                n = *table++;
                for (i = 0; i < n; i++)
                    s->exponent_bands[k][i] = table[i];
                s->exponent_sizes[k] = n;
            } else {
                j = 0;
                lpos = 0;
                for (i = 0; i < 25; i++) {
                    pos = (block_len * 2 * wma_critical_freqs[i] + (srate << 1)) / (4 * srate);
                    pos <<= 2;
                    if (pos > block_len)
                        pos = block_len;
                    if (pos > lpos)
                        s->exponent_bands[k][j++] = (uint16_t)(pos - lpos);
                    if (pos >= block_len)
                        break;
                    lpos = pos;
                }
                s->exponent_sizes[k] = j;
            }
        }
        s->coefs_end[k] = (s->frame_len - (s->frame_len * 9) / 100) >> k;
        s->high_band_start[k] = (int)((block_len * 2 * high_freq) / srate + 0.5);
        n = s->exponent_sizes[k];
        for (i = j = pos = 0; i < n && j < HIGH_BAND_MAX_SIZE; i++) {
            int start = pos, end;
            pos += s->exponent_bands[k][i];
            end = pos;
            if (start < s->high_band_start[k])
                start = s->high_band_start[k];
            if (end > s->coefs_end[k])
                end = s->coefs_end[k];
            if (end > start)
                s->exponent_high_bands[k][j++] = end - start;
        }
        s->exponent_high_sizes[k] = j;
    }

    /* sine windows, MDCTs */
    for (k = 0; k < s->nb_block_sizes; k++) {
        int n = 1 << (s->frame_len_bits - k);
        if (!(s->windows[k] = malloc(n * sizeof(float))) ||
            mdct_init(&s->mdct[k], s->frame_len_bits - k + 1)) {
            wma_destroy(s);
            return NULL;
        }
        for (i = 0; i < n; i++)
            s->windows[k][i] = (float)sin((i + 0.5) * (M_PI / (2.0 * n)));
    }
    s->reset_block_lengths = 1;

    if (s->use_noise_coding) {
        unsigned int seed = 1;
        float norm;
        s->noise_mult = s->use_exp_vlc ? 0.02f : 0.04f;
        norm = (float)((1.0 / 2147483648.0) * sqrt(3) * s->noise_mult);
        for (i = 0; i < NOISE_TAB_SIZE; i++) {
            seed = seed * 314159 + 1;
            s->noise_table[i] = (float)((int)seed) * norm;
        }
    }
    for (i = 0; i < 156; i++)
        s->pow_tab[i] = (float)pow(10, (i - 60) / 16.0);

    coef_table = 2;
    if (srate >= 32000)
        coef_table = bps1 < 0.72f ? 0 : bps1 < 1.16f ? 1 : 2;

    if (!(s->packet = calloc(1, (size_t)block_align + PAD)) ||
        coef_table_init(s, 0, coef_table * 2) || coef_table_init(s, 1, coef_table * 2 + 1) ||
        (s->use_noise_coding && vlc_init8(&s->hgain_vlc, wma_hgain_len, wma_hgain_sym,
                                          (int)sizeof(wma_hgain_len))) ||
        (s->use_exp_vlc && vlc_init8(&s->exp_vlc, wma_scale_len, wma_scale_sym,
                                     (int)sizeof(wma_scale_len)))) {
        wma_destroy(s);
        return NULL;
    }
    if (!s->use_exp_vlc) {          /* line spectral pairs: x^-0.25 tables */
        float wdel = (float)(M_PI / s->frame_len), b = 1.0f;
        for (i = 0; i < s->frame_len; i++)
            s->lsp_cos_table[i] = 2.0f * (float)cos(wdel * i);
        for (i = 0; i < 256; i++)
            s->lsp_pow_e_table[i] = (float)pow(2.0, (i - 126) * -0.25);
        for (i = (1 << LSP_POW_BITS) - 1; i >= 0; i--) {
            int m = (1 << LSP_POW_BITS) + i;
            float a = (float)pow(m * (0.5 / (1 << LSP_POW_BITS)), -0.25);
            s->lsp_pow_m_table1[i] = 2 * a - b;
            s->lsp_pow_m_table2[i] = b - a;
            b = a;
        }
    }
    return s;
}

void wma_destroy(wma_dec *s)
{
    int k;
    if (!s)
        return;
    for (k = 0; k < BLOCK_NB_SIZES; k++) {
        free(s->windows[k]);
        mdct_end(&s->mdct[k]);
    }
    for (k = 0; k < 2; k++) {
        vlc_free(&s->coef_vlc[k]);
        free(s->run_table[k]);
        free(s->level_table[k]);
    }
    vlc_free(&s->hgain_vlc);
    vlc_free(&s->exp_vlc);
    free(s->packet);
    free(s);
}

int wma_delay(const wma_dec *s)
{
    return 2 * s->frame_len;        /* as FFmpeg skips */
}

void wma_reset(wma_dec *s)
{
    s->flushed = 0;
    s->last_superframe_len = 0;
    s->last_bitoffset = 0;
    memset(s->frame_out, 0, sizeof(s->frame_out));
}

/* ------------------------------------------------------------ exponents */

static float pow_m1_4(const wma_dec *s, float x)    /* x^-0.25 */
{
    union { float f; uint32_t v; } u, t;
    uint32_t e, m;

    u.f = x;
    e = u.v >> 23;
    m = (u.v >> (23 - LSP_POW_BITS)) & ((1 << LSP_POW_BITS) - 1);
    t.v = ((u.v << LSP_POW_BITS) & ((1 << 23) - 1)) | (127 << 23);
    return s->lsp_pow_e_table[e] * (s->lsp_pow_m_table1[m] + s->lsp_pow_m_table2[m] * t.f);
}

static void decode_exp_lsp(wma_dec *s, int ch)
{
    float lsp[NB_LSP_COEFS], val_max = 0;
    int i, j, n = s->block_len;

    for (i = 0; i < NB_LSP_COEFS; i++)
        lsp[i] = wma_lsp_codebook[i][get(s, i == 0 || i >= 8 ? 3 : 4)];
    for (i = 0; i < n; i++) {
        float p = 0.5f, q = 0.5f, w = s->lsp_cos_table[i], v;
        for (j = 1; j < NB_LSP_COEFS; j += 2) {
            q *= w - lsp[j - 1];
            p *= w - lsp[j];
        }
        p *= p * (2.0f - w);
        q *= q * (2.0f + w);
        v = pow_m1_4(s, p + q);
        if (v > val_max)
            val_max = v;
        s->exponents[ch][i] = v;
    }
    s->max_exponent[ch] = val_max;
}

static int decode_exp_vlc(wma_dec *s, int ch)
{
    const uint16_t *ptr = s->exponent_bands[s->frame_len_bits - s->block_len_bits];
    const uint16_t *ptr_end = &s->exponent_bands[BLOCK_NB_SIZES - 1][25];
    float *q = s->exponents[ch], *q_end = q + s->block_len, max_scale = 0, v;
    int last_exp, n;

    if (s->version == 1) {
        last_exp = get(s, 5) + 10;
        v = max_scale = s->pow_tab[last_exp + 60];
        for (n = *ptr++ ? ptr[-1] : 4; n-- && q < q_end;)
            *q++ = v;
    } else {
        last_exp = 36;
    }
    while (q < q_end) {
        int code = vlc_get(&s->gb, &s->exp_vlc);
        if (code == VLC_NONE || ptr >= ptr_end || left(s) < 0)
            return -1;
        last_exp += code - 60;
        if ((unsigned)(last_exp + 60) >= 156)
            return -1;
        v = s->pow_tab[last_exp + 60];
        if (v > max_scale)
            max_scale = v;
        for (n = *ptr++ ? ptr[-1] : 4; n-- && q < q_end;)   /* a band of 0: 4, as FFmpeg */
            *q++ = v;
    }
    s->max_exponent[ch] = max_scale;
    return 0;
}

/* ------------------------------------------------------------ blocks */

/* the block's output, windowed, into the frame */
static void wma_window(wma_dec *s, float *out)
{
    const float *in = s->output, *w;
    int block_len, n, i;

    if (s->block_len_bits <= s->prev_block_len_bits) {           /* left */
        block_len = s->block_len;
        w = s->windows[s->frame_len_bits - s->block_len_bits];
        for (i = 0; i < block_len; i++)
            out[i] += in[i] * w[i];
    } else {
        block_len = 1 << s->prev_block_len_bits;
        n = (s->block_len - block_len) / 2;
        w = s->windows[s->frame_len_bits - s->prev_block_len_bits];
        for (i = 0; i < block_len; i++)
            out[n + i] += in[n + i] * w[i];
        memcpy(out + n + block_len, in + n + block_len, n * sizeof(float));
    }
    out += s->block_len;
    in += s->block_len;
    if (s->block_len_bits <= s->next_block_len_bits) {           /* right */
        block_len = s->block_len;
        w = s->windows[s->frame_len_bits - s->block_len_bits];
        for (i = 0; i < block_len; i++)
            out[i] = in[i] * w[block_len - 1 - i];
    } else {
        block_len = 1 << s->next_block_len_bits;
        n = (s->block_len - block_len) / 2;
        w = s->windows[s->frame_len_bits - s->next_block_len_bits];
        memcpy(out, in, n * sizeof(float));
        for (i = 0; i < block_len; i++)
            out[n + i] = in[n + i] * w[block_len - 1 - i];
        memset(out + n + block_len, 0, n * sizeof(float));
    }
}

static int block_size_code(wma_dec *s, int nbits, int *len_bits)
{
    int v = get(s, nbits);
    if (v >= s->nb_block_sizes)
        return -1;
    *len_bits = s->frame_len_bits - v;
    return 0;
}

/* 0, 1 after the last block of the frame, -1 if damaged */
static int decode_block(wma_dec *s)
{
    int n, v, a, ch, bsize, coef_nb_bits, total_gain, nb_coefs[2];
    float mdct_norm;

    if (left(s) < 0)                /* damaged: past the end */
        return -1;
    if (s->use_variable_block_len) {
        int nbits = 1;
        while ((1 << nbits) < s->nb_block_sizes)
            nbits++;
        if (s->reset_block_lengths) {
            s->reset_block_lengths = 0;
            if (block_size_code(s, nbits, &s->prev_block_len_bits) ||
                block_size_code(s, nbits, &s->block_len_bits))
                return -1;
        } else {
            s->prev_block_len_bits = s->block_len_bits;
            s->block_len_bits = s->next_block_len_bits;
        }
        if (block_size_code(s, nbits, &s->next_block_len_bits))
            return -1;
    } else {
        s->next_block_len_bits = s->prev_block_len_bits = s->block_len_bits = s->frame_len_bits;
    }
    if (s->frame_len_bits - s->block_len_bits >= s->nb_block_sizes)
        return -1;
    s->block_len = 1 << s->block_len_bits;
    if (s->block_pos + s->block_len > s->frame_len)
        return -1;

    if (s->channels == 2)
        s->ms_stereo = get(s, 1);
    for (v = ch = 0; ch < s->channels; ch++)
        v |= s->channel_coded[ch] = get(s, 1);
    bsize = s->frame_len_bits - s->block_len_bits;

    if (!v)
        goto next;

    /* the total gain, and from it the bits of escaped coefficients */
    total_gain = 1;
    do {
        if (left(s) < 7)
            return -1;
        total_gain += a = get(s, 7);
    } while (a == 127);
    coef_nb_bits = total_gain < 15 ? 13 : total_gain < 32 ? 12 : total_gain < 40 ? 11 :
                   total_gain < 45 ? 10 : 9;

    n = s->coefs_end[bsize] - s->coefs_start;
    nb_coefs[0] = nb_coefs[1] = n;

    if (s->use_noise_coding) {      /* which high bands are noise, how loud */
        int i, nh = s->exponent_high_sizes[bsize];
        for (ch = 0; ch < s->channels; ch++)
            if (s->channel_coded[ch])
                for (i = 0; i < nh; i++)
                    if ((s->high_band_coded[ch][i] = get(s, 1)))
                        nb_coefs[ch] -= s->exponent_high_bands[bsize][i];
        for (ch = 0; ch < s->channels; ch++)
            if (s->channel_coded[ch]) {
                int val = (int)0x80000000;
                for (i = 0; i < nh; i++)
                    if (s->high_band_coded[ch][i]) {
                        if (val == (int)0x80000000) {
                            val = get(s, 7) - 19;
                        } else {
                            int code = vlc_get(&s->gb, &s->hgain_vlc);
                            if (code == VLC_NONE)
                                return -1;
                            val += code - 18;
                        }
                        s->high_band_values[ch][i] = val;
                    }
            }
    }

    /* exponents: short blocks can keep the last ones */
    if (s->block_len_bits == s->frame_len_bits || get(s, 1)) {
        for (ch = 0; ch < s->channels; ch++)
            if (s->channel_coded[ch]) {
                if (s->use_exp_vlc) {
                    if (decode_exp_vlc(s, ch) < 0)
                        return -1;
                } else {
                    decode_exp_lsp(s, ch);
                }
                s->exponents_bsize[ch] = bsize;
                s->exponents_initialized[ch] = 1;
            }
    }
    for (ch = 0; ch < s->channels; ch++)
        if (s->channel_coded[ch] && !s->exponents_initialized[ch])
            return -1;

    /* the coefficients, run-level coded */
    for (ch = 0; ch < s->channels; ch++) {
        if (s->channel_coded[ch]) {
            int t = ch == 1 && s->ms_stereo, offset, mask = s->block_len - 1;
            float *ptr = s->coefs1[ch];
            memset(ptr, 0, s->block_len * sizeof(float));
            for (offset = 0; offset < nb_coefs[ch]; offset++) {
                int code = vlc_get(&s->gb, &s->coef_vlc[t]), level;
                if (code == VLC_NONE || left(s) < 0)
                    return -1;
                if (code > 1) {
                    offset += s->run_table[t][code];
                    level = (int)s->level_table[t][code];
                } else if (code == 1) {
                    break;                          /* end of block */
                } else {                            /* escape */
                    level = get(s, coef_nb_bits);
                    offset += get(s, s->frame_len_bits);
                }
                ptr[offset & mask] = (float)(get(s, 1) ? level : -level);
            }
            if (offset > nb_coefs[ch])
                return -1;
        }
        if (s->version == 1 && s->channels >= 2)
            s->gb.pos = (s->gb.pos + 7) & ~7;
    }

    mdct_norm = 1.0f / (float)(s->block_len / 2);
    if (s->version == 1)
        mdct_norm *= (float)sqrt(s->block_len / 2.0);

    /* the MDCT coefficients */
    for (ch = 0; ch < s->channels; ch++) {
        float *coefs1, *coefs, *exponents, mult, mult1, noise, exp_power[HIGH_BAND_MAX_SIZE];
        int i, j, n1, last_high_band, esize;

        if (!s->channel_coded[ch])
            continue;
        coefs1 = s->coefs1[ch];
        exponents = s->exponents[ch];
        esize = s->exponents_bsize[ch];
        mult = (float)pow(10, total_gain * 0.05) / s->max_exponent[ch];
        mult *= mdct_norm;
        coefs = s->coefs[ch];
        if (s->use_noise_coding) {
            mult1 = mult;
            for (i = 0; i < s->coefs_start; i++) {          /* very low: noise */
                *coefs++ = s->noise_table[s->noise_index] * exponents[i << bsize >> esize] * mult1;
                s->noise_index = (s->noise_index + 1) & (NOISE_TAB_SIZE - 1);
            }
            n1 = s->exponent_high_sizes[bsize];

            /* the power of the high bands */
            exponents = s->exponents[ch] + (s->high_band_start[bsize] << bsize >> esize);
            last_high_band = 0;
            for (j = 0; j < n1; j++) {
                n = s->exponent_high_bands[bsize][j];
                if (s->high_band_coded[ch][j]) {
                    float e2 = 0;
                    for (i = 0; i < n; i++) {
                        float x = exponents[i << bsize >> esize];
                        e2 += x * x;
                    }
                    exp_power[j] = e2 / n;
                    last_high_band = j;
                }
                exponents += n << bsize >> esize;
            }

            /* the main and the high bands */
            exponents = s->exponents[ch] + (s->coefs_start << bsize >> esize);
            for (j = -1; j < n1; j++) {
                n = j < 0 ? s->high_band_start[bsize] - s->coefs_start
                          : s->exponent_high_bands[bsize][j];
                if (j >= 0 && s->high_band_coded[ch][j]) {  /* noise of that power */
                    mult1 = (float)sqrt(exp_power[j] / exp_power[last_high_band]);
                    mult1 = mult1 * (float)pow(10, s->high_band_values[ch][j] * 0.05);
                    mult1 = mult1 / (s->max_exponent[ch] * s->noise_mult);
                    mult1 *= mdct_norm;
                    for (i = 0; i < n; i++) {
                        noise = s->noise_table[s->noise_index];
                        s->noise_index = (s->noise_index + 1) & (NOISE_TAB_SIZE - 1);
                        *coefs++ = noise * exponents[i << bsize >> esize] * mult1;
                    }
                } else {                                    /* coded, with a little noise */
                    for (i = 0; i < n; i++) {
                        noise = s->noise_table[s->noise_index];
                        s->noise_index = (s->noise_index + 1) & (NOISE_TAB_SIZE - 1);
                        *coefs++ = ((*coefs1++) + noise) * exponents[i << bsize >> esize] * mult;
                    }
                }
                exponents += n << bsize >> esize;
            }

            n = s->block_len - s->coefs_end[bsize];        /* very high: noise */
            mult1 = mult * exponents[(-(1 << bsize)) >> esize];
            for (i = 0; i < n; i++) {
                *coefs++ = s->noise_table[s->noise_index] * mult1;
                s->noise_index = (s->noise_index + 1) & (NOISE_TAB_SIZE - 1);
            }
        } else {
            for (i = 0; i < s->coefs_start; i++)
                *coefs++ = 0.0f;
            n = nb_coefs[ch];
            for (i = 0; i < n; i++)
                *coefs++ = coefs1[i] * exponents[i << bsize >> esize] * mult;
            n = s->block_len - s->coefs_end[bsize];
            for (i = 0; i < n; i++)
                *coefs++ = 0.0f;
        }
    }

    if (s->ms_stereo && s->channel_coded[1]) {
        int i;
        if (!s->channel_coded[0]) {
            memset(s->coefs[0], 0, sizeof(float) * s->block_len);
            s->channel_coded[0] = 1;
        }
        for (i = 0; i < s->block_len; i++) {
            float a0 = s->coefs[0][i], b0 = s->coefs[1][i];
            s->coefs[0][i] = a0 + b0;
            s->coefs[1][i] = a0 - b0;
        }
    }

next:
    for (ch = 0; ch < s->channels; ch++) {
        if (s->channel_coded[ch])
            imdct(&s->mdct[bsize], s->output, s->coefs[ch]);
        else if (!(s->ms_stereo && ch == 1))
            memset(s->output, 0, sizeof(s->output));
        wma_window(s, &s->frame_out[ch][s->frame_len / 2 + s->block_pos - s->block_len / 2]);
    }
    s->block_pos += s->block_len;
    return s->block_pos >= s->frame_len;
}

/* frame_out into out (stereo), and on to the next frame */
static void frame_output(wma_dec *s, int16_t *out)
{
    int ch, i;
    for (ch = 0; ch < 2; ch++) {
        const float *f = s->frame_out[ch < s->channels ? ch : 0];
        for (i = 0; i < s->frame_len; i++) {
            float x = f[i];
            out[2 * i + ch] = (int16_t)(x >= 32767.0f ? 32767 : x <= -32768.0f ? -32768
                                        : (int)floor(x + 0.5));
        }
    }
    for (ch = 0; ch < s->channels; ch++) {
        memmove(s->frame_out[ch], s->frame_out[ch] + s->frame_len, s->frame_len * sizeof(float));
        memset(s->frame_out[ch] + s->frame_len, 0, s->frame_len * sizeof(float));
    }
}

/* one frame of frame_len samples into out (stereo) */
static int decode_frame(wma_dec *s, int16_t *out)
{
    int r;

    s->block_pos = 0;
    while ((r = decode_block(s)) == 0)
        ;
    if (r < 0)
        return -1;
    frame_output(s, out);
    return 0;
}

int wma_flush(wma_dec *s, int16_t *out)
{
    if (s->flushed)
        return 0;
    s->flushed = 1;
    frame_output(s, out);
    return s->frame_len;
}

int wma_decode(wma_dec *s, const uint8_t *packet, int16_t *out)
{
    int nb_frames, bit_offset, pos, len, frames = 0, n = s->block_align;
    uint8_t *q;

    memcpy(s->packet, packet, n);
    s->gb.buf = s->packet;
    s->gb.pos = 0;
    s->gb.end = 8 * n;

    if (!s->use_bit_reservoir)
        return decode_frame(s, out) < 0 ? 0 : s->frame_len;

    get(s, 4);                              /* superframe index */
    nb_frames = get(s, 4) - (s->last_superframe_len <= 0);
    if (nb_frames <= 0) {                   /* a frame longer than the packet */
        if (nb_frames < 0 || left(s) <= 8 || s->last_superframe_len + n - 1 > MAX_SUPERFRAME)
            goto fail;
        q = s->last_superframe + s->last_superframe_len;
        for (len = n - 1; len > 0; len--)
            *q++ = (uint8_t)get(s, 8);
        s->last_superframe_len += n - 1;
        return 0;
    }
    bit_offset = get(s, s->byte_offset_bits + 3);
    if (bit_offset > left(s))
        goto fail;

    if (s->last_superframe_len > 0) {       /* the frame begun in the last packet */
        if (s->last_superframe_len + ((bit_offset + 7) >> 3) > MAX_SUPERFRAME)
            goto fail;
        q = s->last_superframe + s->last_superframe_len;
        for (len = bit_offset; len > 7; len -= 8)
            *q++ = (uint8_t)get(s, 8);
        if (len > 0)
            *q++ = (uint8_t)(get(s, len) << (8 - len));
        memset(q, 0, PAD);
        s->gb.buf = s->last_superframe;
        s->gb.pos = s->last_bitoffset;
        s->gb.end = s->last_superframe_len * 8 + bit_offset;
        if (decode_frame(s, out) < 0)
            goto fail;
        out += 2 * s->frame_len;
        frames += s->frame_len;
        nb_frames--;
    }

    /* the frames from bit_offset on */
    pos = bit_offset + 4 + 4 + s->byte_offset_bits + 3;
    if (pos >= MAX_SUPERFRAME * 8 || pos > n * 8)
        goto fail;
    s->gb.buf = s->packet;
    s->gb.pos = pos;
    s->gb.end = 8 * n;
    s->reset_block_lengths = 1;
    for (; nb_frames > 0; nb_frames--) {
        if (decode_frame(s, out) < 0)
            goto fail;
        out += 2 * s->frame_len;
        frames += s->frame_len;
    }

    /* keep the start of the frame that goes on in the next packet */
    pos = s->gb.pos;
    s->last_bitoffset = pos & 7;
    pos >>= 3;
    len = n - pos;
    if (len > MAX_SUPERFRAME || len < 0)
        goto fail;
    s->last_superframe_len = len;
    memcpy(s->last_superframe, s->packet + pos, len);
    return frames;

fail:
    s->last_superframe_len = 0;
    return frames;
}
