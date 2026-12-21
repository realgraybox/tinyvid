/*
 * wmapro.c: WMA 9 Professional decoder for wmvplay.
 *
 * Copyright (c) 2007 Baptiste Coudurier, Benjamin Larsson, Ulion
 * Copyright (c) 2008 - 2011 Sascha Sommer, Benjamin Larsson
 * Copyright (C) 2026 M. Glargaard, aka graybox (this version for tinyvid)
 *
 * This file is a port of FFmpeg 2.8's WMA Pro decoder (libavcodec/
 * wmaprodec.c, with the parts of wma.c and wma_common.c it uses), with
 * the start and end trimming of today's FFmpeg, and like it is free
 * software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software
 * Foundation; either version 2.1 of the License, or (at your option) any
 * later version. It is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Lesser
 * General Public License (dist/licenses/LGPL-2.1.txt).
 *
 * WMA Pro is an MDCT codec like WMA v1/v2, with up to 8 channels and 24
 * bits: frames of 2^n samples a channel (512 to 8192), split in each
 * channel into subframes of their own sizes; scale factors per band,
 * vector and run-level coded coefficients, channel transforms (mid/side,
 * rotations). Packets of block_align bytes hold frames, which may begin
 * in one packet and end in the next. FFmpeg's code is kept as it is, as
 * far as it goes; what it takes from the rest of FFmpeg (bit reading and
 * writing, code tables, the MDCT, the float routines) is given below with
 * tinyvid's own (vlc.h, mdct.c). Output: stereo, 16-bit (more channels
 * mixed down).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "wmapro.h"
#include "wmaprotab.h"
#include "vlc.h"
#include "mdct.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------ what FFmpeg would give */

#define FFMIN(a, b) ((a) < (b) ? (a) : (b))
#define FFMAX(a, b) ((a) > (b) ? (a) : (b))
#define AV_RL16(p) ((unsigned)(p)[0] | (unsigned)(p)[1] << 8)
#define AV_RL32(p) (AV_RL16(p) | (uint32_t)AV_RL16((p) + 2) << 16)
#define AVERROR_INVALIDDATA (-1)
#define PAD 64                          /* bytes readable past the end */

static int av_log2(unsigned v)
{
    int n = 0;
    while (v >>= 1)
        n++;
    return n;
}

static int av_clip(int a, int lo, int hi)
{
    return a < lo ? lo : a > hi ? hi : a;
}

/* reading bits: vlc.h's reader (up to 25 bits at once) */
typedef bits_t GetBitContext;

static void init_get_bits(GetBitContext *g, const uint8_t *buf, int bits)
{
    g->buf = buf;
    g->pos = 0;
    g->end = bits;
}
static inline unsigned get_bits(GetBitContext *g, int n)
{
    return n ? bits_get(g, n) : 0;
}
static inline unsigned get_bits1(GetBitContext *g) { return bits_get(g, 1); }
static inline unsigned show_bits(GetBitContext *g, int n) { return bits_show(g, n); }
static inline void skip_bits(GetBitContext *g, int n) { g->pos += n; }
static inline void skip_bits_long(GetBitContext *g, int n) { g->pos += n; }
static inline int get_bits_count(const GetBitContext *g) { return g->pos; }
static inline int get_bits_left(const GetBitContext *g) { return g->end - g->pos; }
static inline unsigned get_bits_long(GetBitContext *g, int n)
{
    if (n <= 25)
        return get_bits(g, n);
    else {
        unsigned hi = get_bits(g, 16);
        return hi << (n - 16) | get_bits(g, n - 16);
    }
}
static inline int get_sbits(GetBitContext *g, int n)
{
    int v = (int)get_bits(g, n);
    return v >= 1 << (n - 1) ? v - (1 << n) : v;
}

/* code tables as FFmpeg gives them (codes and lengths, by symbol) into
 * vlc.h's: the codes sorted, then filled in */
typedef vlc_t VLC;
static const uint32_t *vlc_sort_codes;
static const uint8_t *vlc_sort_bits;

static int vlc_cmp(const void *a, const void *b)
{
    int i = *(const uint16_t *)a, j = *(const uint16_t *)b;
    uint32_t x = vlc_sort_codes[i] << (32 - vlc_sort_bits[i]);
    uint32_t y = vlc_sort_codes[j] << (32 - vlc_sort_bits[j]);
    return x < y ? -1 : x > y;
}

static int vlc_codes(VLC *v, int n, const uint8_t *bits, const void *codes, int csize)
{
    uint32_t *c = malloc((size_t)n * sizeof(*c)), *cs = malloc((size_t)n * sizeof(*cs));
    uint8_t *l = malloc((size_t)n);
    uint16_t *s = malloc((size_t)n * sizeof(*s));
    int k, m = 0, r = -1;

    if (!c || !cs || !l || !s)
        goto end;
    for (k = 0; k < n; k++)
        c[k] = csize == 2 ? ((const uint16_t *)codes)[k] : ((const uint32_t *)codes)[k];
    for (k = 0; k < n; k++)
        if (bits[k])
            s[m++] = (uint16_t)k;
    vlc_sort_codes = c;
    vlc_sort_bits = bits;
    qsort(s, (size_t)m, sizeof(*s), vlc_cmp);
    for (k = 0; k < m; k++) {
        cs[k] = c[s[k]];
        l[k] = bits[s[k]];
    }
    memset(v, 0, sizeof(*v));
    v->bits = 9;
    if (vlc_alloc(v, 9) >= 0 && vlc_fill(v, 0, 9, 0, cs, l, s, 0, m) >= 0)
        r = 0;
end:
    free(c);
    free(cs);
    free(l);
    free(s);
    return r;
}

static inline int get_vlc2(GetBitContext *g, const VLC *v)
{
    int sym = vlc_get(g, v);
    return sym == VLC_NONE ? 0 : sym;
}

/* writing bits, into the frame buffer */
typedef struct {
    uint8_t *buf;
    int bits, size;                     /* written; room (in bits) */
} PutBitContext;

static void init_put_bits(PutBitContext *p, uint8_t *buf, int bytes)
{
    p->buf = buf;
    p->bits = 0;
    p->size = bytes * 8;
}
static inline int put_bits_count(const PutBitContext *p) { return p->bits; }
static inline int put_bits_left(const PutBitContext *p) { return p->size - p->bits; }
static void put_bits(PutBitContext *p, int n, unsigned v)
{
    while (n-- > 0) {
        uint8_t m = (uint8_t)(0x80 >> (p->bits & 7));
        if (v >> n & 1)
            p->buf[p->bits >> 3] |= m;
        else
            p->buf[p->bits >> 3] &= (uint8_t)~m;
        p->bits++;
    }
}
/* bits bits from src (byte aligned) */
static void copy_bits(PutBitContext *p, const uint8_t *src, int bits)
{
    int bytes = bits >> 3, k;
    if (!(p->bits & 7)) {
        memcpy(p->buf + (p->bits >> 3), src, (size_t)bytes);
        p->bits += bytes * 8;
    } else
        for (k = 0; k < bytes; k++)
            put_bits(p, 8, src[k]);
    if (bits & 7)
        put_bits(p, bits & 7, (unsigned)src[bytes] >> (8 - (bits & 7)));
}

/* the float routines (FFmpeg's C versions) */
static void vector_fmul_scalar(float *dst, const float *src, float mul, int len)
{
    int i;
    for (i = 0; i < len; i++)
        dst[i] = src[i] * mul;
}

static void vector_fmul_window(float *dst, const float *src0, const float *src1,
                               const float *win, int len)
{
    int i, j;
    dst += len;
    win += len;
    src0 += len;
    for (i = -len, j = len - 1; i < 0; i++, j--) {
        float s0 = src0[i], s1 = src1[j], wi = win[i], wj = win[j];
        dst[i] = s0 * wj - s1 * wi;
        dst[j] = s0 * wi + s1 * wj;
    }
}

/* wma.c: an uncompressed coefficient (up to 31 bits) */
static unsigned int wma_get_large_val(GetBitContext *gb)
{
    int n_bits = 8;
    if (get_bits1(gb)) {
        n_bits += 8;
        if (get_bits1(gb)) {
            n_bits += 8;
            if (get_bits1(gb))
                n_bits += 7;
        }
    }
    return get_bits_long(gb, n_bits);
}

/* wma.c: run-level coded coefficients (WMA Pro's escapes) */
static int wma_run_level_decode(GetBitContext *gb, const VLC *vlc, const float *level_table,
                                const uint16_t *run_table, float *ptr, int offset,
                                int num_coefs, int block_len, int frame_len_bits)
{
    int code, level, sign;
    const unsigned int coef_mask = block_len - 1;
    for (; offset < num_coefs; offset++) {
        code = get_vlc2(gb, vlc);
        if (code > 1) {
            /** normal code */
            offset += run_table[code];
            sign = (int)get_bits1(gb) - 1;
            ptr[offset & coef_mask] = sign ? -level_table[code] : level_table[code];
        } else if (code == 1) {
            /** EOB */
            break;
        } else {
            /** escape */
            level = (int)wma_get_large_val(gb);
            if (get_bits1(gb)) {
                if (get_bits1(gb)) {
                    if (get_bits1(gb))
                        return -1;      /* broken escape sequence */
                    else
                        offset += get_bits(gb, frame_len_bits) + 4;
                } else
                    offset += get_bits(gb, 2) + 1;
            }
            sign = (int)get_bits1(gb) - 1;
            ptr[offset & coef_mask] = (float)((level ^ sign) - sign);
        }
        if (get_bits_left(gb) < 0)
            return -1;
    }
    /** NOTE: EOB can be omitted */
    if (offset > num_coefs)
        return -1;
    return 0;
}

/* wma_common.c: log2 of the samples a frame */
static int wma_get_frame_len_bits(int sample_rate, int version, unsigned int decode_flags)
{
    int frame_len_bits;

    if (sample_rate <= 16000)
        frame_len_bits = 9;
    else if (sample_rate <= 22050 || (sample_rate <= 32000 && version == 1))
        frame_len_bits = 10;
    else if (sample_rate <= 48000 || version < 3)
        frame_len_bits = 11;
    else if (sample_rate <= 96000)
        frame_len_bits = 12;
    else
        frame_len_bits = 13;

    if (version == 3) {
        int tmp = decode_flags & 0x6;
        if (tmp == 0x2)
            ++frame_len_bits;
        else if (tmp == 0x4)
            --frame_len_bits;
        else if (tmp == 0x6)
            frame_len_bits -= 2;
    }
    return frame_len_bits;
}

/* ------------------------------------------------ FFmpeg's decoder */

/** current decoder limitations */
#define WMAPRO_MAX_CHANNELS    8                             ///< max number of handled channels
#define MAX_SUBFRAMES  32                                    ///< max number of subframes per channel
#define MAX_BANDS      29                                    ///< max number of scale factor bands
#define MAX_FRAMESIZE  32768                                 ///< maximum compressed frame size

#define WMAPRO_BLOCK_MIN_BITS  6                                           ///< log2 of min block size
#define WMAPRO_BLOCK_MAX_BITS 13                                           ///< log2 of max block size
#define WMAPRO_BLOCK_MIN_SIZE (1 << WMAPRO_BLOCK_MIN_BITS)                 ///< minimum block size
#define WMAPRO_BLOCK_MAX_SIZE (1 << WMAPRO_BLOCK_MAX_BITS)                 ///< maximum block size
#define WMAPRO_BLOCK_SIZES    (WMAPRO_BLOCK_MAX_BITS - WMAPRO_BLOCK_MIN_BITS + 1) ///< possible block sizes

/* the code tables, shared by all decoders (made by the first) */
static int  tables_done;
static VLC  sf_vlc;                     ///< scale factor DPCM vlc
static VLC  sf_rl_vlc;                  ///< scale factor run length vlc
static VLC  vec4_vlc;                   ///< 4 coefficients per symbol
static VLC  vec2_vlc;                   ///< 2 coefficients per symbol
static VLC  vec1_vlc;                   ///< 1 coefficient per symbol
static VLC  coef_vlc[2];                ///< coefficient run length vlc codes
static float sin64[33];                 ///< sine table for decorrelation
static float *sine_windows[WMAPRO_BLOCK_MAX_BITS + 1];

/**
 * @brief frame specific decoder context for a single channel
 */
typedef struct WMAProChannelCtx {
    int16_t  prev_block_len;                          ///< length of the previous block
    uint8_t  transmit_coefs;
    uint8_t  num_subframes;
    uint16_t subframe_len[MAX_SUBFRAMES];             ///< subframe length in samples
    uint16_t subframe_offset[MAX_SUBFRAMES];          ///< subframe positions in the current frame
    uint8_t  cur_subframe;                            ///< current subframe number
    uint16_t decoded_samples;                         ///< number of already processed samples
    uint8_t  grouped;                                 ///< channel is part of a group
    int      quant_step;                              ///< quantization step for the current subframe
    int8_t   reuse_sf;                                ///< share scale factors between subframes
    int8_t   scale_factor_step;                       ///< scaling step for the current subframe
    int      max_scale_factor;                        ///< maximum scale factor for the current subframe
    int      saved_scale_factors[2][MAX_BANDS];       ///< resampled and (previously) transmitted scale factor values
    int8_t   scale_factor_idx;                        ///< index for the transmitted scale factor values (used for resampling)
    int*     scale_factors;                           ///< pointer to the scale factor values used for decoding
    uint8_t  table_idx;                               ///< index in sf_offsets for the scale factor reference block
    float*   coeffs;                                  ///< pointer to the subframe decode buffer
    uint16_t num_vec_coeffs;                          ///< number of vector coded coefficients
    float    out[WMAPRO_BLOCK_MAX_SIZE + WMAPRO_BLOCK_MAX_SIZE / 2]; ///< output buffer
} WMAProChannelCtx;

/**
 * @brief channel group for channel transformations
 */
typedef struct WMAProChannelGrp {
    uint8_t num_channels;                                     ///< number of channels in the group
    int8_t  transform;                                        ///< transform on / off
    int8_t  transform_band[MAX_BANDS];                        ///< controls if the transform is enabled for a certain band
    float   decorrelation_matrix[WMAPRO_MAX_CHANNELS*WMAPRO_MAX_CHANNELS];
    float*  channel_data[WMAPRO_MAX_CHANNELS];                ///< transformation coefficients
} WMAProChannelGrp;

/**
 * @brief main decoder context
 */
struct wmapro_dec {
    /* generic decoder variables (FFmpeg's AVCodecContext's) */
    int              channels, sample_rate, block_align;
    unsigned int     channel_mask;
    uint8_t          frame_data[MAX_FRAMESIZE + PAD]; ///< compressed frame data
    uint8_t*         pkt;                           ///< the packet, with room to read past it
    PutBitContext    pb;                            ///< context for filling the frame_data buffer
    mdct_t           mdct_ctx[WMAPRO_BLOCK_SIZES];  ///< MDCT context per block size
    float            tmp[WMAPRO_BLOCK_MAX_SIZE];    ///< IMDCT output buffer
    const float*     windows[WMAPRO_BLOCK_SIZES];   ///< windows for the different block sizes

    /* frame size dependent frame information (set during initialization) */
    uint32_t         decode_flags;                  ///< used compression features
    uint8_t          len_prefix;                    ///< frame is prefixed with its length
    uint8_t          dynamic_range_compression;     ///< frame contains DRC data
    uint8_t          bits_per_sample;               ///< integer audio sample size for the unscaled IMDCT output (used to scale to [-1.0, 1.0])
    uint16_t         samples_per_frame;             ///< number of samples to output
    uint16_t         log2_frame_size;
    int8_t           lfe_channel;                   ///< lfe channel index
    uint8_t          max_num_subframes;
    uint8_t          subframe_len_bits;             ///< number of bits used for the subframe length
    uint8_t          max_subframe_len_bit;          ///< flag indicating that the subframe is of maximum size when the first subframe length bit is 1
    uint16_t         min_samples_per_subframe;
    int8_t           num_sfb[WMAPRO_BLOCK_SIZES];   ///< scale factor bands per block size
    int16_t          sfb_offsets[WMAPRO_BLOCK_SIZES][MAX_BANDS];                    ///< scale factor band offsets (multiples of 4)
    int8_t           sf_offsets[WMAPRO_BLOCK_SIZES][WMAPRO_BLOCK_SIZES][MAX_BANDS]; ///< scale factor resample matrix
    int16_t          subwoofer_cutoffs[WMAPRO_BLOCK_SIZES]; ///< subwoofer cutoff values

    /* packet decode state */
    GetBitContext    pgb;                           ///< bitstream reader context for the packet
    uint8_t          packet_offset;                 ///< frame offset in the packet
    uint8_t          packet_sequence_number;        ///< current packet number
    int              num_saved_bits;                ///< saved number of bits
    int              frame_offset;                  ///< frame offset in the bit reservoir
    int              subframe_offset;               ///< subframe offset in the bit reservoir
    uint8_t          packet_loss;                   ///< set in case of bitstream error
    uint8_t          packet_done;                   ///< set when a packet is fully decoded

    /* frame decode state */
    uint32_t         frame_num;                     ///< current frame number (not used for decoding)
    GetBitContext    gb;                            ///< bitstream reader context
    int              buf_bit_size;                  ///< buffer size in bits
    uint8_t          drc_gain;                      ///< gain for the DRC tool
    int8_t           skip_frame;                    ///< skip output step
    int8_t           parsed_all_subframes;          ///< all subframes decoded?
    int              trim_start, trim_end;          ///< samples to leave out (today's FFmpeg)

    /* subframe/block decode state */
    int16_t          subframe_len;                  ///< current subframe length
    int8_t           channels_for_cur_subframe;     ///< number of channels that contain the subframe
    int8_t           channel_indexes_for_cur_subframe[WMAPRO_MAX_CHANNELS];
    int8_t           num_bands;                     ///< number of scale factor bands
    int8_t           transmit_num_vec_coeffs;       ///< number of vector coded coefficients is part of the bitstream
    int16_t*         cur_sfb_offsets;               ///< sfb offsets for the current block
    uint8_t          table_idx;                     ///< index for the num_sfb, sfb_offsets, sf_offsets and subwoofer_cutoffs tables
    int8_t           esc_len;                       ///< length of escaped coefficients

    uint8_t          num_chgroups;                  ///< number of channel groups
    WMAProChannelGrp chgroup[WMAPRO_MAX_CHANNELS];  ///< channel group information

    WMAProChannelCtx channel[WMAPRO_MAX_CHANNELS];  ///< per channel data

    /* tinyvid: the output of the packet being decoded */
    int16_t*         out;                           ///< stereo
    int              out_frames;
    float            mix[WMAPRO_MAX_CHANNELS][2];   ///< each channel's part of left and right
};
typedef struct wmapro_dec WMAProDecodeCtx;

/* the tables, once */
static int init_tables(void)
{
    int i, k;
    if (tables_done)
        return 0;
    if (vlc_codes(&sf_vlc, HUFF_SCALE_SIZE, scale_huffbits, scale_huffcodes, 2) ||
        vlc_codes(&sf_rl_vlc, HUFF_SCALE_RL_SIZE, scale_rl_huffbits, scale_rl_huffcodes, 4) ||
        vlc_codes(&coef_vlc[0], HUFF_COEF0_SIZE, coef0_huffbits, coef0_huffcodes, 4) ||
        vlc_codes(&coef_vlc[1], HUFF_COEF1_SIZE, coef1_huffbits, coef1_huffcodes, 4) ||
        vlc_codes(&vec4_vlc, HUFF_VEC4_SIZE, vec4_huffbits, vec4_huffcodes, 2) ||
        vlc_codes(&vec2_vlc, HUFF_VEC2_SIZE, vec2_huffbits, vec2_huffcodes, 2) ||
        vlc_codes(&vec1_vlc, HUFF_VEC1_SIZE, vec1_huffbits, vec1_huffcodes, 2))
        return -1;
    /** calculate sine values for the decorrelation matrix */
    for (i = 0; i < 33; i++)
        sin64[i] = (float)sin(i * M_PI / 64.0);
    /** MDCT windows: simple sine windows (sinewin.h) of 2^k samples */
    for (k = WMAPRO_BLOCK_MIN_BITS; k <= WMAPRO_BLOCK_MAX_BITS; k++) {
        int n = 1 << k;
        if (!(sine_windows[k] = malloc((size_t)n * sizeof(float))))
            return -1;
        for (i = 0; i < n; i++)
            sine_windows[k][i] = (float)sin((i + 0.5) * (M_PI / (2.0 * n)));
    }
    tables_done = 1;
    return 0;
}

void wmapro_destroy(wmapro_dec *s)
{
    int i;
    if (!s)
        return;
    for (i = 0; i < WMAPRO_BLOCK_SIZES; i++)
        mdct_end(&s->mdct_ctx[i]);
    free(s->pkt);
    free(s);
}

/* tinyvid: each channel's part of the stereo output. The channels are in
 * the order of their bits in the mask (WAVEFORMATEXTENSIBLE): front left
 * and right, centre, LFE, back left and right, ..., side left and right */
static void mix_init(WMAProDecodeCtx *s)
{
    static const signed char pos[18] = {   /* per mask bit: -1 left, 1 right, 0 both, 9 none */
        -1, 1, 0, 9, -1, 1, -1, 1, 0, -1, 1, 0, -1, 0, 1, -1, 0, 1 };
    static const float lvl[18] = {
        1, 1, 0.7071f, 0, 0.7071f, 0.7071f, 0.7071f, 0.7071f, 0.5f, 0.7071f, 0.7071f,
        0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
    unsigned mask = s->channel_mask;
    float sum = 0;
    int c, b = 0;

    memset(s->mix, 0, sizeof(s->mix));
    if (s->channels == 1) {
        s->mix[0][0] = s->mix[0][1] = 1;
        return;
    }
    if (s->channels == 2 || !mask)
        mask = s->channels == 2 ? 3 : 0x3f | 0x600;
    for (c = 0; c < s->channels; c++) {
        while (b < 18 && !(mask & 1u << b))
            b++;
        if (b >= 18)
            break;
        if (pos[b] != 9) {
            s->mix[c][0] = pos[b] <= 0 ? lvl[b] : 0;
            s->mix[c][1] = pos[b] >= 0 ? lvl[b] : 0;
            sum += s->mix[c][0];
        }
        b++;
    }
    if (sum > 1)                        /* no louder than a channel */
        for (c = 0; c < s->channels; c++)
            s->mix[c][0] /= sum, s->mix[c][1] /= sum;
}

/**
 *@brief Initialize the decoder.
 */
wmapro_dec *wmapro_create(int channels, int srate, int block_align,
                          const uint8_t *extra, int extra_len)
{
    WMAProDecodeCtx *s;
    const uint8_t *edata_ptr = extra;
    unsigned int channel_mask;
    int i, bits;
    int log2_max_num_subframes;
    int num_possible_block_sizes;

    if (!block_align || extra_len < 18 || srate <= 0 || channels <= 0 ||
        channels > WMAPRO_MAX_CHANNELS || init_tables() < 0 ||
        !(s = calloc(1, sizeof(*s))))
        return NULL;
    s->channels = channels;
    s->sample_rate = srate;
    s->block_align = block_align;
    if (!(s->pkt = calloc(1, (size_t)block_align + PAD)))
        goto fail;

    init_put_bits(&s->pb, s->frame_data, MAX_FRAMESIZE);

    s->decode_flags    = AV_RL16(edata_ptr+14);
    channel_mask       = AV_RL32(edata_ptr+2);
    s->bits_per_sample = (uint8_t)AV_RL16(edata_ptr);
    s->channel_mask    = channel_mask;
    if (s->bits_per_sample < 8 || s->bits_per_sample > 32)
        goto fail;

    /** generic init */
    s->log2_frame_size = av_log2(block_align) + 4;
    if (s->log2_frame_size > 25)
        goto fail;

    /** frame info */
    s->skip_frame  = 1; /* skip first frame */
    s->packet_loss = 1;
    s->len_prefix  = (s->decode_flags & 0x40);

    /** get frame len */
    bits = wma_get_frame_len_bits(srate, 3, s->decode_flags);
    if (bits > WMAPRO_BLOCK_MAX_BITS)
        goto fail;
    s->samples_per_frame = 1 << bits;

    /** subframe info */
    log2_max_num_subframes       = ((s->decode_flags & 0x38) >> 3);
    s->max_num_subframes         = 1 << log2_max_num_subframes;
    if (s->max_num_subframes == 16 || s->max_num_subframes == 4)
        s->max_subframe_len_bit = 1;
    s->subframe_len_bits = av_log2(log2_max_num_subframes) + 1;

    num_possible_block_sizes     = log2_max_num_subframes + 1;
    s->min_samples_per_subframe  = s->samples_per_frame / s->max_num_subframes;
    s->dynamic_range_compression = (s->decode_flags & 0x80);

    if (s->max_num_subframes > MAX_SUBFRAMES ||
        s->min_samples_per_subframe < WMAPRO_BLOCK_MIN_SIZE)
        goto fail;

    /** init previous block len */
    for (i = 0; i < channels; i++)
        s->channel[i].prev_block_len = s->samples_per_frame;

    /** extract lfe channel position */
    s->lfe_channel = -1;

    if (channel_mask & 8) {
        unsigned int mask;
        for (mask = 1; mask < 16; mask <<= 1) {
            if (channel_mask & mask)
                ++s->lfe_channel;
        }
    }

    /** calculate number of scale factor bands and their offsets
        for every possible block size */
    for (i = 0; i < num_possible_block_sizes; i++) {
        int subframe_len = s->samples_per_frame >> i;
        int x;
        int band = 1;

        s->sfb_offsets[i][0] = 0;

        for (x = 0; x < MAX_BANDS-1 && s->sfb_offsets[i][band - 1] < subframe_len; x++) {
            int offset = (subframe_len * 2 * critical_freq[x])
                          / s->sample_rate + 2;
            offset &= ~3;
            if (offset > s->sfb_offsets[i][band - 1])
                s->sfb_offsets[i][band++] = (int16_t)offset;

            if (offset >= subframe_len)
                break;
        }
        s->sfb_offsets[i][band - 1] = (int16_t)subframe_len;
        s->num_sfb[i]               = (int8_t)(band - 1);
        if (s->num_sfb[i] <= 0)
            goto fail;
    }

    /** Scale factors can be shared between blocks of different size
        as every block has a different scale factor band layout.
        The matrix sf_offsets is needed to find the correct scale factor.
     */
    for (i = 0; i < num_possible_block_sizes; i++) {
        int b;
        for (b = 0; b < s->num_sfb[i]; b++) {
            int x;
            int offset = ((s->sfb_offsets[i][b]
                           + s->sfb_offsets[i][b + 1] - 1) << i) >> 1;
            for (x = 0; x < num_possible_block_sizes; x++) {
                int v = 0;
                while (s->sfb_offsets[x][v + 1] << x < offset) {
                    v++;
                    if (v >= MAX_BANDS - 1)
                        goto fail;
                }
                s->sf_offsets[i][x][b] = (int8_t)v;
            }
        }
    }

    /** init MDCT (tinyvid: only the sizes this stream has) */
    for (i = 0; i < WMAPRO_BLOCK_SIZES; i++) {
        int len_bits = WMAPRO_BLOCK_MIN_BITS + i;
        if (len_bits > bits || len_bits < bits - log2_max_num_subframes)
            continue;
        if (mdct_init(&s->mdct_ctx[i], WMAPRO_BLOCK_MIN_BITS+1+i,
                      1.0 / (1 << (WMAPRO_BLOCK_MIN_BITS + i - 1))
                      / (double)(1u << (s->bits_per_sample - 1))) < 0)
            goto fail;
    }

    /** init MDCT windows: simple sine window */
    for (i = 0; i < WMAPRO_BLOCK_SIZES; i++)
        s->windows[i] = sine_windows[WMAPRO_BLOCK_MIN_BITS + i];

    /** calculate subwoofer cutoff values */
    for (i = 0; i < num_possible_block_sizes; i++) {
        int block_size = s->samples_per_frame >> i;
        int cutoff = (440*block_size + 3 * (s->sample_rate >> 1) - 1)
                     / s->sample_rate;
        s->subwoofer_cutoffs[i] = (int16_t)av_clip(cutoff, 4, block_size);
    }

    mix_init(s);
    return s;
fail:
    wmapro_destroy(s);
    return NULL;
}

/**
 *@brief Decode the subframe length.
 *@param s context
 *@param offset sample offset in the frame
 *@return decoded subframe length on success, < 0 in case of an error
 */
static int decode_subframe_length(WMAProDecodeCtx *s, int offset)
{
    int frame_len_shift = 0;
    int subframe_len;

    /** no need to read from the bitstream when only one length is possible */
    if (offset == s->samples_per_frame - s->min_samples_per_subframe)
        return s->min_samples_per_subframe;

    if (get_bits_left(&s->gb) < 1)
        return AVERROR_INVALIDDATA;

    /** 1 bit indicates if the subframe is of maximum length */
    if (s->max_subframe_len_bit) {
        if (get_bits1(&s->gb))
            frame_len_shift = 1 + get_bits(&s->gb, s->subframe_len_bits-1);
    } else
        frame_len_shift = get_bits(&s->gb, s->subframe_len_bits);

    subframe_len = s->samples_per_frame >> frame_len_shift;

    /** sanity check the length */
    if (subframe_len < s->min_samples_per_subframe ||
        subframe_len > s->samples_per_frame)
        return AVERROR_INVALIDDATA;
    return subframe_len;
}

/**
 *@brief Decode how the data in the frame is split into subframes.
 *       Every WMA frame contains the encoded data for a fixed number of
 *       samples per channel. The data for every channel might be split
 *       into several subframes. This function will reconstruct the list of
 *       subframes for every channel.
 *
 *       If the subframes are not evenly split, the algorithm estimates the
 *       channels with the lowest number of total samples.
 *       Afterwards, for each of these channels a bit is read from the
 *       bitstream that indicates if the channel contains a subframe with the
 *       next subframe size that is going to be read from the bitstream or not.
 *       If a channel contains such a subframe, the subframe size gets added to
 *       the channel's subframe list.
 *       The algorithm repeats these steps until the frame is properly divided
 *       between the individual channels.
 *
 *@param s context
 *@return 0 on success, < 0 in case of an error
 */
static int decode_tilehdr(WMAProDecodeCtx *s)
{
    uint16_t num_samples[WMAPRO_MAX_CHANNELS] = { 0 };/**< sum of samples for all currently known subframes of a channel */
    uint8_t  contains_subframe[WMAPRO_MAX_CHANNELS];  /**< flag indicating if a channel contains the current subframe */
    int channels_for_cur_subframe = s->channels;      /**< number of channels that contain the current subframe */
    int fixed_channel_layout = 0;                     /**< flag indicating that all channels use the same subframe offsets and sizes */
    int min_channel_len = 0;                          /**< smallest sum of samples (channels with this length will be processed first) */
    int c;

    /** reset tiling information */
    for (c = 0; c < s->channels; c++)
        s->channel[c].num_subframes = 0;

    if (s->max_num_subframes == 1 || get_bits1(&s->gb))
        fixed_channel_layout = 1;

    /** loop until the frame data is split between the subframes */
    do {
        int subframe_len;

        /** check which channels contain the subframe */
        for (c = 0; c < s->channels; c++) {
            if (num_samples[c] == min_channel_len) {
                if (fixed_channel_layout || channels_for_cur_subframe == 1 ||
                   (min_channel_len == s->samples_per_frame - s->min_samples_per_subframe))
                    contains_subframe[c] = 1;
                else
                    contains_subframe[c] = (uint8_t)get_bits1(&s->gb);
            } else
                contains_subframe[c] = 0;
        }

        /** get subframe length, subframe_len == 0 is not allowed */
        if ((subframe_len = decode_subframe_length(s, min_channel_len)) <= 0)
            return AVERROR_INVALIDDATA;

        /** add subframes to the individual channels and find new min_channel_len */
        min_channel_len += subframe_len;
        for (c = 0; c < s->channels; c++) {
            WMAProChannelCtx* chan = &s->channel[c];

            if (contains_subframe[c]) {
                if (chan->num_subframes >= MAX_SUBFRAMES)
                    return AVERROR_INVALIDDATA;
                chan->subframe_len[chan->num_subframes] = (uint16_t)subframe_len;
                num_samples[c] += subframe_len;
                ++chan->num_subframes;
                if (num_samples[c] > s->samples_per_frame)
                    return AVERROR_INVALIDDATA;
            } else if (num_samples[c] <= min_channel_len) {
                if (num_samples[c] < min_channel_len) {
                    channels_for_cur_subframe = 0;
                    min_channel_len = num_samples[c];
                }
                ++channels_for_cur_subframe;
            }
        }
    } while (min_channel_len < s->samples_per_frame);

    for (c = 0; c < s->channels; c++) {
        int i;
        int offset = 0;
        for (i = 0; i < s->channel[c].num_subframes; i++) {
            s->channel[c].subframe_offset[i] = (uint16_t)offset;
            offset += s->channel[c].subframe_len[i];
        }
    }

    return 0;
}

/**
 *@brief Calculate a decorrelation matrix from the bitstream parameters.
 *@param s codec context
 *@param chgroup channel group for which the matrix needs to be calculated
 */
static void decode_decorrelation_matrix(WMAProDecodeCtx *s,
                                        WMAProChannelGrp *chgroup)
{
    int i;
    int offset = 0;
    int8_t rotation_offset[WMAPRO_MAX_CHANNELS * WMAPRO_MAX_CHANNELS];
    memset(chgroup->decorrelation_matrix, 0, s->channels *
           s->channels * sizeof(*chgroup->decorrelation_matrix));

    for (i = 0; i < chgroup->num_channels * (chgroup->num_channels - 1) >> 1; i++)
        rotation_offset[i] = (int8_t)get_bits(&s->gb, 6);

    for (i = 0; i < chgroup->num_channels; i++)
        chgroup->decorrelation_matrix[chgroup->num_channels * i + i] =
            get_bits1(&s->gb) ? 1.0f : -1.0f;

    for (i = 1; i < chgroup->num_channels; i++) {
        int x;
        for (x = 0; x < i; x++) {
            int y;
            for (y = 0; y < i + 1; y++) {
                float v1 = chgroup->decorrelation_matrix[x * chgroup->num_channels + y];
                float v2 = chgroup->decorrelation_matrix[i * chgroup->num_channels + y];
                int n = rotation_offset[offset + x];
                float sinv;
                float cosv;

                if (n < 32) {
                    sinv = sin64[n];
                    cosv = sin64[32 - n];
                } else {
                    sinv =  sin64[64 -  n];
                    cosv = -sin64[n  - 32];
                }

                chgroup->decorrelation_matrix[y + x * chgroup->num_channels] =
                                               (v1 * sinv) - (v2 * cosv);
                chgroup->decorrelation_matrix[y + i * chgroup->num_channels] =
                                               (v1 * cosv) + (v2 * sinv);
            }
        }
        offset += i;
    }
}

/**
 *@brief Decode channel transformation parameters
 *@param s codec context
 *@return >= 0 in case of success, < 0 in case of bitstream errors
 */
static int decode_channel_transform(WMAProDecodeCtx* s)
{
    int i;
    /* should never consume more than 1921 bits for the 8 channel case
     * 1 + MAX_CHANNELS * (MAX_CHANNELS + 2 + 3 * MAX_CHANNELS * MAX_CHANNELS
     * + MAX_CHANNELS + MAX_BANDS + 1)
     */

    /** in the one channel case channel transforms are pointless */
    s->num_chgroups = 0;
    if (s->channels > 1) {
        int remaining_channels = s->channels_for_cur_subframe;

        if (get_bits1(&s->gb))
            return AVERROR_INVALIDDATA;     /* "Channel transform bit" */

        for (s->num_chgroups = 0; remaining_channels &&
             s->num_chgroups < s->channels_for_cur_subframe; s->num_chgroups++) {
            WMAProChannelGrp* chgroup = &s->chgroup[s->num_chgroups];
            float** channel_data = chgroup->channel_data;
            chgroup->num_channels = 0;
            chgroup->transform = 0;

            /** decode channel mask */
            if (remaining_channels > 2) {
                for (i = 0; i < s->channels_for_cur_subframe; i++) {
                    int channel_idx = s->channel_indexes_for_cur_subframe[i];
                    if (!s->channel[channel_idx].grouped
                        && get_bits1(&s->gb)) {
                        ++chgroup->num_channels;
                        s->channel[channel_idx].grouped = 1;
                        *channel_data++ = s->channel[channel_idx].coeffs;
                    }
                }
            } else {
                chgroup->num_channels = (uint8_t)remaining_channels;
                for (i = 0; i < s->channels_for_cur_subframe; i++) {
                    int channel_idx = s->channel_indexes_for_cur_subframe[i];
                    if (!s->channel[channel_idx].grouped)
                        *channel_data++ = s->channel[channel_idx].coeffs;
                    s->channel[channel_idx].grouped = 1;
                }
            }

            /** decode transform type */
            if (chgroup->num_channels == 2) {
                if (get_bits1(&s->gb)) {
                    if (get_bits1(&s->gb))
                        return AVERROR_INVALIDDATA;     /* "Unknown channel transform type" */
                } else {
                    chgroup->transform = 1;
                    if (s->channels == 2) {
                        chgroup->decorrelation_matrix[0] =  1.0;
                        chgroup->decorrelation_matrix[1] = -1.0;
                        chgroup->decorrelation_matrix[2] =  1.0;
                        chgroup->decorrelation_matrix[3] =  1.0;
                    } else {
                        /** cos(pi/4) */
                        chgroup->decorrelation_matrix[0] =  0.70703125;
                        chgroup->decorrelation_matrix[1] = -0.70703125;
                        chgroup->decorrelation_matrix[2] =  0.70703125;
                        chgroup->decorrelation_matrix[3] =  0.70703125;
                    }
                }
            } else if (chgroup->num_channels > 2) {
                if (get_bits1(&s->gb)) {
                    chgroup->transform = 1;
                    if (get_bits1(&s->gb)) {
                        decode_decorrelation_matrix(s, chgroup);
                    } else {
                        /** FIXME: more than 6 coupled channels not supported */
                        if (chgroup->num_channels <= 6)
                            memcpy(chgroup->decorrelation_matrix,
                                   default_decorrelation[chgroup->num_channels],
                                   chgroup->num_channels * chgroup->num_channels *
                                   sizeof(*chgroup->decorrelation_matrix));
                    }
                }
            }

            /** decode transform on / off */
            if (chgroup->transform) {
                if (!get_bits1(&s->gb)) {
                    int i;
                    /** transform can be enabled for individual bands */
                    for (i = 0; i < s->num_bands; i++) {
                        chgroup->transform_band[i] = (int8_t)get_bits1(&s->gb);
                    }
                } else {
                    memset(chgroup->transform_band, 1, s->num_bands);
                }
            }
            remaining_channels -= chgroup->num_channels;
        }
    }
    return 0;
}

/**
 *@brief Extract the coefficients from the bitstream.
 *@param s codec context
 *@param c current channel number
 *@return 0 on success, < 0 in case of bitstream errors
 */
static int decode_coeffs(WMAProDecodeCtx *s, int c)
{
    /* Integers 0..15 as single-precision floats. */
    static const float fval_tab[16] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    };
    int vlctable;
    const VLC* vlc;
    WMAProChannelCtx* ci = &s->channel[c];
    int rl_mode = 0;
    int cur_coeff = 0;
    int num_zeros = 0;
    const uint16_t* run;
    const float* level;

    vlctable = get_bits1(&s->gb);
    vlc = &coef_vlc[vlctable];

    if (vlctable) {
        run = coef1_run;
        level = coef1_level;
    } else {
        run = coef0_run;
        level = coef0_level;
    }

    /** decode vector coefficients (consumes up to 167 bits per iteration for
      4 vector coded large values) */
    while ((s->transmit_num_vec_coeffs || !rl_mode) &&
           (cur_coeff + 3 < ci->num_vec_coeffs)) {
        float vals[4];
        int i;
        unsigned int idx;

        if (get_bits_left(&s->gb) < 0)
            return AVERROR_INVALIDDATA;
        idx = get_vlc2(&s->gb, &vec4_vlc);

        if (idx == HUFF_VEC4_SIZE - 1) {
            for (i = 0; i < 4; i += 2) {
                idx = get_vlc2(&s->gb, &vec2_vlc);
                if (idx == HUFF_VEC2_SIZE - 1) {
                    uint32_t v0, v1;
                    v0 = get_vlc2(&s->gb, &vec1_vlc);
                    if (v0 == HUFF_VEC1_SIZE - 1)
                        v0 += wma_get_large_val(&s->gb);
                    v1 = get_vlc2(&s->gb, &vec1_vlc);
                    if (v1 == HUFF_VEC1_SIZE - 1)
                        v1 += wma_get_large_val(&s->gb);
                    vals[i  ] = (float)v0;
                    vals[i+1] = (float)v1;
                } else {
                    vals[i]   = fval_tab[symbol_to_vec2[idx] >> 4 ];
                    vals[i+1] = fval_tab[symbol_to_vec2[idx] & 0xF];
                }
            }
        } else {
            vals[0] = fval_tab[ symbol_to_vec4[idx] >> 12      ];
            vals[1] = fval_tab[(symbol_to_vec4[idx] >> 8) & 0xF];
            vals[2] = fval_tab[(symbol_to_vec4[idx] >> 4) & 0xF];
            vals[3] = fval_tab[ symbol_to_vec4[idx]       & 0xF];
        }

        /** decode sign */
        for (i = 0; i < 4; i++) {
            if (vals[i] != 0) {
                ci->coeffs[cur_coeff] = get_bits1(&s->gb) ? vals[i] : -vals[i];
                num_zeros = 0;
            } else {
                ci->coeffs[cur_coeff] = 0;
                /** switch to run level mode when subframe_len / 128 zeros
                    were found in a row */
                rl_mode |= (++num_zeros > s->subframe_len >> 8);
            }
            ++cur_coeff;
        }
    }

    /** decode run level coded coefficients */
    if (cur_coeff < s->subframe_len) {
        memset(&ci->coeffs[cur_coeff], 0,
               sizeof(*ci->coeffs) * (s->subframe_len - cur_coeff));
        if (wma_run_level_decode(&s->gb, vlc, level, run, ci->coeffs,
                                 cur_coeff, s->subframe_len,
                                 s->subframe_len, s->esc_len))
            return AVERROR_INVALIDDATA;
    }

    return 0;
}

/**
 *@brief Extract scale factors from the bitstream.
 *@param s codec context
 *@return 0 on success, < 0 in case of bitstream errors
 */
static int decode_scale_factors(WMAProDecodeCtx* s)
{
    int i;

    /** should never consume more than 5344 bits
     *  MAX_CHANNELS * (1 +  MAX_BANDS * 23)
     */

    for (i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        int* sf;
        int* sf_end;
        s->channel[c].scale_factors = s->channel[c].saved_scale_factors[!s->channel[c].scale_factor_idx];
        sf_end = s->channel[c].scale_factors + s->num_bands;

        /** resample scale factors for the new block size
         *  as the scale factors might need to be resampled several times
         *  before some  new values are transmitted, a backup of the last
         *  transmitted scale factors is kept in saved_scale_factors
         */
        if (s->channel[c].reuse_sf) {
            const int8_t* sf_offsets = s->sf_offsets[s->table_idx][s->channel[c].table_idx];
            int b;
            for (b = 0; b < s->num_bands; b++)
                s->channel[c].scale_factors[b] =
                    s->channel[c].saved_scale_factors[s->channel[c].scale_factor_idx][*sf_offsets++];
        }

        if (!s->channel[c].cur_subframe || get_bits1(&s->gb)) {

            if (!s->channel[c].reuse_sf) {
                int val;
                /** decode DPCM coded scale factors */
                s->channel[c].scale_factor_step = (int8_t)(get_bits(&s->gb, 2) + 1);
                val = 45 / s->channel[c].scale_factor_step;
                for (sf = s->channel[c].scale_factors; sf < sf_end; sf++) {
                    val += get_vlc2(&s->gb, &sf_vlc) - 60;
                    *sf = val;
                }
            } else {
                int i;
                /** run level decode differences to the resampled factors */
                for (i = 0; i < s->num_bands; i++) {
                    int idx;
                    int skip;
                    int val;
                    int sign;

                    idx = get_vlc2(&s->gb, &sf_rl_vlc);

                    if (!idx) {
                        uint32_t code = get_bits(&s->gb, 14);
                        val  =  code >> 6;
                        sign = (code & 1) - 1;
                        skip = (code & 0x3f) >> 1;
                    } else if (idx == 1) {
                        break;
                    } else {
                        skip = scale_rl_run[idx];
                        val  = scale_rl_level[idx];
                        sign = (int)get_bits1(&s->gb)-1;
                    }

                    i += skip;
                    if (i >= s->num_bands)
                        return AVERROR_INVALIDDATA;     /* invalid scale factor coding */
                    s->channel[c].scale_factors[i] += (val ^ sign) - sign;
                }
            }
            /** swap buffers */
            s->channel[c].scale_factor_idx = !s->channel[c].scale_factor_idx;
            s->channel[c].table_idx = s->table_idx;
            s->channel[c].reuse_sf  = 1;
        }

        /** calculate new scale factor maximum */
        s->channel[c].max_scale_factor = s->channel[c].scale_factors[0];
        for (sf = s->channel[c].scale_factors + 1; sf < sf_end; sf++) {
            s->channel[c].max_scale_factor =
                FFMAX(s->channel[c].max_scale_factor, *sf);
        }

    }
    return 0;
}

/**
 *@brief Reconstruct the individual channel data.
 *@param s codec context
 */
static void inverse_channel_transform(WMAProDecodeCtx *s)
{
    int i;

    for (i = 0; i < s->num_chgroups; i++) {
        if (s->chgroup[i].transform) {
            float data[WMAPRO_MAX_CHANNELS];
            const int num_channels = s->chgroup[i].num_channels;
            float** ch_data = s->chgroup[i].channel_data;
            float** ch_end = ch_data + num_channels;
            const int8_t* tb = s->chgroup[i].transform_band;
            int16_t* sfb;

            /** multichannel decorrelation */
            for (sfb = s->cur_sfb_offsets;
                 sfb < s->cur_sfb_offsets + s->num_bands; sfb++) {
                int y;
                if (*tb++ == 1) {
                    /** multiply values with the decorrelation_matrix */
                    for (y = sfb[0]; y < FFMIN(sfb[1], s->subframe_len); y++) {
                        const float* mat = s->chgroup[i].decorrelation_matrix;
                        const float* data_end = data + num_channels;
                        float* data_ptr = data;
                        float** ch;

                        for (ch = ch_data; ch < ch_end; ch++)
                            *data_ptr++ = (*ch)[y];

                        for (ch = ch_data; ch < ch_end; ch++) {
                            float sum = 0;
                            data_ptr = data;
                            while (data_ptr < data_end)
                                sum += *data_ptr++ * *mat++;

                            (*ch)[y] = sum;
                        }
                    }
                } else if (s->channels == 2) {
                    int len = FFMIN(sfb[1], s->subframe_len) - sfb[0];
                    vector_fmul_scalar(ch_data[0] + sfb[0],
                                       ch_data[0] + sfb[0],
                                       181.0f / 128, len);
                    vector_fmul_scalar(ch_data[1] + sfb[0],
                                       ch_data[1] + sfb[0],
                                       181.0f / 128, len);
                }
            }
        }
    }
}

/**
 *@brief Apply sine window and reconstruct the output buffer.
 *@param s codec context
 */
static void wmapro_window(WMAProDecodeCtx *s)
{
    int i;
    for (i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        const float* window;
        int winlen = s->channel[c].prev_block_len;
        float* start = s->channel[c].coeffs - (winlen >> 1);

        if (s->subframe_len < winlen) {
            start += (winlen - s->subframe_len) >> 1;
            winlen = s->subframe_len;
        }

        window = s->windows[av_log2(winlen) - WMAPRO_BLOCK_MIN_BITS];

        winlen >>= 1;

        vector_fmul_window(start, start, start + winlen,
                           window, winlen);

        s->channel[c].prev_block_len = s->subframe_len;
    }
}

/**
 *@brief Decode a single subframe (block).
 *@param s codec context
 *@return 0 on success, < 0 when decoding failed
 */
static int decode_subframe(WMAProDecodeCtx *s)
{
    int offset = s->samples_per_frame;
    int subframe_len = s->samples_per_frame;
    int i;
    int total_samples   = s->samples_per_frame * s->channels;
    int transmit_coeffs = 0;
    int cur_subwoofer_cutoff;

    s->subframe_offset = get_bits_count(&s->gb);

    /** reset channel context and find the next block offset and size
        == the next block of the channel with the smallest number of
        decoded samples
    */
    for (i = 0; i < s->channels; i++) {
        s->channel[i].grouped = 0;
        if (offset > s->channel[i].decoded_samples) {
            offset = s->channel[i].decoded_samples;
            subframe_len =
                s->channel[i].subframe_len[s->channel[i].cur_subframe];
        }
    }

    /** get a list of all channels that contain the estimated block */
    s->channels_for_cur_subframe = 0;
    for (i = 0; i < s->channels; i++) {
        const int cur_subframe = s->channel[i].cur_subframe;
        /** subtract already processed samples */
        total_samples -= s->channel[i].decoded_samples;

        /** and count if there are multiple subframes that match our profile */
        if (offset == s->channel[i].decoded_samples &&
            subframe_len == s->channel[i].subframe_len[cur_subframe]) {
            total_samples -= s->channel[i].subframe_len[cur_subframe];
            s->channel[i].decoded_samples +=
                s->channel[i].subframe_len[cur_subframe];
            s->channel_indexes_for_cur_subframe[s->channels_for_cur_subframe] = (int8_t)i;
            ++s->channels_for_cur_subframe;
        }
    }

    /** check if the frame will be complete after processing the
        estimated block */
    if (!total_samples)
        s->parsed_all_subframes = 1;

    /** calculate number of scale factor bands and their offsets */
    s->table_idx         = (uint8_t)av_log2(s->samples_per_frame/subframe_len);
    s->num_bands         = s->num_sfb[s->table_idx];
    s->cur_sfb_offsets   = s->sfb_offsets[s->table_idx];
    cur_subwoofer_cutoff = s->subwoofer_cutoffs[s->table_idx];

    /** configure the decoder for the current subframe */
    offset += s->samples_per_frame >> 1;

    for (i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];

        s->channel[c].coeffs = &s->channel[c].out[offset];
    }

    s->subframe_len = (int16_t)subframe_len;
    s->esc_len = (int8_t)(av_log2(s->subframe_len - 1) + 1);

    /** skip extended header if any */
    if (get_bits1(&s->gb)) {
        int num_fill_bits;
        if (!(num_fill_bits = get_bits(&s->gb, 2))) {
            int len = get_bits(&s->gb, 4);
            num_fill_bits = (len ? get_bits(&s->gb, len) : 0) + 1;
        }

        if (num_fill_bits >= 0) {
            if (get_bits_count(&s->gb) + num_fill_bits > s->num_saved_bits)
                return AVERROR_INVALIDDATA;     /* invalid number of fill bits */

            skip_bits_long(&s->gb, num_fill_bits);
        }
    }

    /** no idea for what the following bit is used */
    if (get_bits1(&s->gb))
        return AVERROR_INVALIDDATA;     /* "Reserved bit" */

    if (decode_channel_transform(s) < 0)
        return AVERROR_INVALIDDATA;

    for (i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        if ((s->channel[c].transmit_coefs = (uint8_t)get_bits1(&s->gb)))
            transmit_coeffs = 1;
    }

    if (s->subframe_len > WMAPRO_BLOCK_MAX_SIZE)
        return AVERROR_INVALIDDATA;
    if (transmit_coeffs) {
        int step;
        int quant_step = 90 * s->bits_per_sample >> 4;

        /** decode number of vector coded coefficients */
        if ((s->transmit_num_vec_coeffs = (int8_t)get_bits1(&s->gb))) {
            int num_bits = av_log2((s->subframe_len + 3)/4) + 1;
            for (i = 0; i < s->channels_for_cur_subframe; i++) {
                int c = s->channel_indexes_for_cur_subframe[i];
                int num_vec_coeffs = get_bits(&s->gb, num_bits) << 2;
                if (num_vec_coeffs > s->subframe_len)
                    return AVERROR_INVALIDDATA;     /* num_vec_coeffs too large */
                s->channel[c].num_vec_coeffs = (uint16_t)num_vec_coeffs;
            }
        } else {
            for (i = 0; i < s->channels_for_cur_subframe; i++) {
                int c = s->channel_indexes_for_cur_subframe[i];
                s->channel[c].num_vec_coeffs = (uint16_t)s->subframe_len;
            }
        }
        /** decode quantization step */
        step = get_sbits(&s->gb, 6);
        quant_step += step;
        if (step == -32 || step == 31) {
            const int sign = (step == 31) - 1;
            int quant = 0;
            while (get_bits_count(&s->gb) + 5 < s->num_saved_bits &&
                   (step = get_bits(&s->gb, 5)) == 31) {
                quant += 31;
            }
            quant_step += ((quant + step) ^ sign) - sign;
        }

        /** decode quantization step modifiers for every channel */

        if (s->channels_for_cur_subframe == 1) {
            s->channel[s->channel_indexes_for_cur_subframe[0]].quant_step = quant_step;
        } else {
            int modifier_len = get_bits(&s->gb, 3);
            for (i = 0; i < s->channels_for_cur_subframe; i++) {
                int c = s->channel_indexes_for_cur_subframe[i];
                s->channel[c].quant_step = quant_step;
                if (get_bits1(&s->gb)) {
                    if (modifier_len) {
                        s->channel[c].quant_step += get_bits(&s->gb, modifier_len) + 1;
                    } else
                        ++s->channel[c].quant_step;
                }
            }
        }

        /** decode scale factors */
        if (decode_scale_factors(s) < 0)
            return AVERROR_INVALIDDATA;
    }

    /** parse coefficients */
    for (i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        if (s->channel[c].transmit_coefs &&
            get_bits_count(&s->gb) < s->num_saved_bits) {
            decode_coeffs(s, c);
        } else
            memset(s->channel[c].coeffs, 0,
                   sizeof(*s->channel[c].coeffs) * subframe_len);
    }

    if (transmit_coeffs) {
        const mdct_t *mdct = &s->mdct_ctx[av_log2(subframe_len) - WMAPRO_BLOCK_MIN_BITS];
        if (!mdct->tcos)
            return AVERROR_INVALIDDATA;
        /** reconstruct the per channel data */
        inverse_channel_transform(s);
        for (i = 0; i < s->channels_for_cur_subframe; i++) {
            int c = s->channel_indexes_for_cur_subframe[i];
            const int* sf = s->channel[c].scale_factors;
            int b;

            if (c == s->lfe_channel)
                memset(&s->tmp[cur_subwoofer_cutoff], 0, sizeof(*s->tmp) *
                       (subframe_len - cur_subwoofer_cutoff));

            /** inverse quantization and rescaling */
            for (b = 0; b < s->num_bands; b++) {
                const int end = FFMIN(s->cur_sfb_offsets[b+1], s->subframe_len);
                const int exp = s->channel[c].quant_step -
                            (s->channel[c].max_scale_factor - *sf++) *
                            s->channel[c].scale_factor_step;
                const float quant = (float)pow(10.0, exp / 20.0);
                int start = s->cur_sfb_offsets[b];
                vector_fmul_scalar(s->tmp + start,
                                   s->channel[c].coeffs + start,
                                   quant, end - start);
            }

            /** apply imdct (imdct_half == DCTIV with reverse) */
            imdct_half(mdct, s->channel[c].coeffs, s->tmp);
        }
    }

    /** window and overlapp-add */
    wmapro_window(s);

    /** handled one subframe */
    for (i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        if (s->channel[c].cur_subframe >= s->channel[c].num_subframes)
            return AVERROR_INVALIDDATA;     /* broken subframe */
        ++s->channel[c].cur_subframe;
    }

    return 0;
}

/* tinyvid: the frame's samples (but the trimmed ones) to the output, as
 * stereo 16-bit (as ffmpeg -f s16le rounds and clips) */
static void frame_output(WMAProDecodeCtx *s)
{
    int n = s->samples_per_frame, from = 0, k, c;

    if (s->trim_start) {
        from = FFMIN(s->trim_start, n);
        s->trim_start = 0;
    }
    if (s->trim_end) {
        n -= FFMIN(s->trim_end, n - from);
        s->trim_end = 0;
    }
    if (s->out_frames + (n - from) > WMAPRO_MAX_FRAMES)
        n = from + WMAPRO_MAX_FRAMES - s->out_frames;
    for (k = from; k < n; k++) {
        int16_t *o = s->out + 2 * s->out_frames++;
        float l = 0, r = 0;
        for (c = 0; c < s->channels; c++) {
            l += s->channel[c].out[k] * s->mix[c][0];
            r += s->channel[c].out[k] * s->mix[c][1];
        }
        l = (float)floor(l * 32768.0f + 0.5f);
        r = (float)floor(r * 32768.0f + 0.5f);
        o[0] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        o[1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
    }
}

/**
 *@brief Decode one WMA frame.
 *@param s codec context
 *@return 0 if the trailer bit indicates that this is the last frame,
 *        1 if there are additional frames
 */
static int decode_frame(WMAProDecodeCtx *s)
{
    GetBitContext* gb = &s->gb;
    int more_frames = 0;
    int len = 0;
    int i;

    /** get frame length */
    if (s->len_prefix)
        len = get_bits(gb, s->log2_frame_size);

    /** decode tile information */
    if (decode_tilehdr(s)) {
        s->packet_loss = 1;
        return 0;
    }

    /** read postproc transform */
    if (s->channels > 1 && get_bits1(gb)) {
        if (get_bits1(gb)) {
            for (i = 0; i < s->channels * s->channels; i++)
                skip_bits(gb, 4);
        }
    }

    /** read drc info */
    if (s->dynamic_range_compression) {
        s->drc_gain = (uint8_t)get_bits(gb, 8);
    }

    /** the samples to leave out at the beginning or end of the stream
        (today's FFmpeg trims them) */
    if (get_bits1(gb)) {
        if (get_bits1(gb))
            s->trim_start = get_bits(gb, av_log2(s->samples_per_frame * 2));

        if (get_bits1(gb))
            s->trim_end = get_bits(gb, av_log2(s->samples_per_frame * 2));
    } else {
        s->trim_start = s->trim_end = 0;
    }

    /** reset subframe states */
    s->parsed_all_subframes = 0;
    for (i = 0; i < s->channels; i++) {
        s->channel[i].decoded_samples = 0;
        s->channel[i].cur_subframe    = 0;
        s->channel[i].reuse_sf        = 0;
    }

    /** decode all subframes */
    while (!s->parsed_all_subframes) {
        if (decode_subframe(s) < 0 || get_bits_left(gb) < 0) {
            s->packet_loss = 1;
            return 0;
        }
    }

    /** copy samples to the output buffer */
    if (s->skip_frame)
        s->skip_frame = 0;
    else
        frame_output(s);

    for (i = 0; i < s->channels; i++) {
        /** reuse second half of the IMDCT output for the next frame */
        memcpy(&s->channel[i].out[0],
               &s->channel[i].out[s->samples_per_frame],
               s->samples_per_frame * sizeof(*s->channel[i].out) >> 1);
    }

    if (s->len_prefix) {
        if (len != (get_bits_count(gb) - s->frame_offset) + 2) {
            /** FIXME: not sure if this is always an error */
            s->packet_loss = 1;
            return 0;
        }

        /** skip the rest of the frame data */
        skip_bits_long(gb, len - (get_bits_count(gb) - s->frame_offset) - 1);
    } else {
        while (get_bits_count(gb) < s->num_saved_bits && get_bits1(gb) == 0) {
        }
    }

    /** decode trailer bit */
    more_frames = get_bits1(gb);

    ++s->frame_num;
    return more_frames;
}

/**
 *@brief Calculate remaining input buffer length.
 *@param s codec context
 *@param gb bitstream reader context
 *@return remaining size in bits
 */
static int remaining_bits(WMAProDecodeCtx *s, GetBitContext *gb)
{
    return s->buf_bit_size - get_bits_count(gb);
}

/**
 *@brief Fill the bit reservoir with a (partial) frame.
 *@param s codec context
 *@param gb bitstream reader context
 *@param len length of the partial frame
 *@param append decides whether to reset the buffer or not
 */
static void save_bits(WMAProDecodeCtx *s, GetBitContext* gb, int len,
                      int append)
{
    int buflen;

    /** when the frame data does not need to be concatenated, the input buffer
        is reset and additional bits from the previous frame are copied
        and skipped later so that a fast byte copy is possible */

    if (!append) {
        s->frame_offset = get_bits_count(gb) & 7;
        s->num_saved_bits = s->frame_offset;
        init_put_bits(&s->pb, s->frame_data, MAX_FRAMESIZE);
    }

    buflen = (put_bits_count(&s->pb) + len + 8) >> 3;

    if (len <= 0 || buflen > MAX_FRAMESIZE || len > put_bits_left(&s->pb)) {
        s->packet_loss = 1;     /* "Too small input buffer" */
        return;
    }

    s->num_saved_bits += len;
    if (!append) {
        copy_bits(&s->pb, gb->buf + (get_bits_count(gb) >> 3),
                  s->num_saved_bits);
    } else {
        int align = 8 - (get_bits_count(gb) & 7);
        align = FFMIN(align, len);
        put_bits(&s->pb, align, get_bits(gb, align));
        len -= align;
        copy_bits(&s->pb, gb->buf + (get_bits_count(gb) >> 3), len);
    }
    skip_bits_long(gb, len);

    /* (zero bytes after the frame, to read past it) */
    memset(s->frame_data + ((put_bits_count(&s->pb) + 7) >> 3), 0, PAD);

    init_get_bits(&s->gb, s->frame_data, s->num_saved_bits);
    skip_bits(&s->gb, s->frame_offset);
}

/**
 *@brief Decode a single WMA packet (tinyvid: all of its frames: FFmpeg's
 *       decode_packet() one at a time).
 */
int wmapro_decode(wmapro_dec *s, const uint8_t *packet, int16_t *out)
{
    GetBitContext* gb  = &s->pgb;
    int num_bits_prev_frame;
    int packet_sequence_number;

    s->out = out;
    s->out_frames = 0;
    memcpy(s->pkt, packet, (size_t)s->block_align);

    /** the start of the packet */
    s->packet_done = 0;
    s->buf_bit_size = s->block_align << 3;

    /** parse packet header */
    init_get_bits(gb, s->pkt, s->buf_bit_size);
    packet_sequence_number = get_bits(gb, 4);
    skip_bits(gb, 2);

    /** get number of bits that need to be added to the previous frame */
    num_bits_prev_frame = get_bits(gb, s->log2_frame_size);

    /** check for packet loss */
    if (!s->packet_loss &&
        ((s->packet_sequence_number + 1) & 0xF) != packet_sequence_number)
        s->packet_loss = 1;
    s->packet_sequence_number = (uint8_t)packet_sequence_number;

    if (num_bits_prev_frame > 0) {
        int remaining_packet_bits = s->buf_bit_size - get_bits_count(gb);
        if (num_bits_prev_frame >= remaining_packet_bits) {
            num_bits_prev_frame = remaining_packet_bits;
            s->packet_done = 1;
        }

        /** append the previous frame data to the remaining data from the
            previous packet to create a full frame */
        save_bits(s, gb, num_bits_prev_frame, 1);

        /** decode the cross packet frame if it is valid */
        if (!s->packet_loss)
            decode_frame(s);
    }

    if (s->packet_loss) {
        /** reset number of saved bits so that the decoder
            does not start to decode incomplete frames in the
            s->len_prefix == 0 case */
        s->num_saved_bits = 0;
        s->packet_loss = 0;
    }

    /** the frames that begin in this packet */
    while (!s->packet_done) {
        int frame_size;
        if (s->len_prefix && remaining_bits(s, gb) > s->log2_frame_size &&
            (frame_size = show_bits(gb, s->log2_frame_size)) &&
            frame_size <= remaining_bits(s, gb)) {
            save_bits(s, gb, frame_size, 0);
            if (!s->packet_loss)
                s->packet_done = !decode_frame(s);
        } else if (!s->len_prefix
                   && s->num_saved_bits > get_bits_count(&s->gb)) {
            /** when the frames do not have a length prefix, we don't know
                the compressed length of the individual frames
                however, we know what part of a new packet belongs to the
                previous frame
                therefore we save the incoming packet first, then we append
                the "previous frame" data from the next packet so that
                we get a buffer that only contains full frames */
            s->packet_done = !decode_frame(s);
        } else
            s->packet_done = 1;
        if (s->packet_loss)
            break;
    }

    if (s->packet_done && !s->packet_loss &&
        remaining_bits(s, gb) > 0) {
        /** save the rest of the data so that it can be decoded
            with the next packet */
        save_bits(s, gb, remaining_bits(s, gb), 0);
    }

    s->packet_offset = (uint8_t)(get_bits_count(gb) & 7);
    return s->out_frames;
}

/**
 *@brief Clear decoder buffers (for seeking).
 */
void wmapro_reset(wmapro_dec *s)
{
    int i;
    /** reset output buffer as a part of it is used during the windowing of a
        new frame */
    for (i = 0; i < s->channels; i++)
        memset(s->channel[i].out, 0, s->samples_per_frame *
               sizeof(*s->channel[i].out));
    s->packet_loss = 1;
}
