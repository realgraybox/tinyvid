/*
 * ffvdec.c: the video decoders aviplay takes from FFmpeg: MPEG-4 ASP,
 * H.264, WMV 7/8/9, VC-1 and MS-MPEG4 v1-3 (FFmpeg 0.6.7, WMV 9 and VC-1
 * 0.7.17).
 *
 * Copyright (C) 2026 M. Glargaard, aka graybox
 *
 * This file is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version, as the decoders it uses (FFmpeg's
 * libavcodec, in third_party/ffmpeg). It is distributed in the hope that
 * it will be useful, but WITHOUT ANY WARRANTY; without even the implied
 * warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See
 * the GNU Lesser General Public License (dist/licenses/LGPL-2.1.txt).
 *
 * MP4 keeps H.264 as samples of NAL units, each after its length, and
 * the parameter sets apart in 'avcC'; FFmpeg's decoder reads both as
 * they are. ASF and AVI keep a WMV frame per chunk, and the stream's
 * header after the BITMAPINFOHEADER. The decoders hand out pictures in
 * display order, as many samples later as the stream reorders, each with
 * the tag of its own sample, by which aviplay times it.
 */
#include <stdlib.h>
#include <string.h>

#include "libavcodec/avcodec.h"
#include "ffvdec.h"
#include "player.h"

struct ffv_dec {
    AVCodecContext *c;
    AVFrame *f;
    uint8_t *buf;                   /* a sample with zero bytes after it */
    int cap;
};

/* h264.c: the picture size with all of the cropping (weak: linked in
 * only with the H.264 decoder) */
void tinyvid_h264_size(AVCodecContext *avctx, int *w, int *h) __attribute__((weak));

/* h263dec.c: the picture held back (MPEG-4) */
int tinyvid_h263_held(AVCodecContext *avctx, AVFrame *pict);

ffv_dec *ffv_create(const void *codec, uint32_t fourcc, int width, int height,
                    const uint8_t *extra, int len, int delay)
{
    static int ready;
    ffv_dec *d;

    if (!ready) {
        avcodec_init();
        av_log_set_level(AV_LOG_QUIET);
        ready = 1;
    }
    if (!(d = calloc(1, sizeof(*d))))
        return NULL;
    if (!(d->c = avcodec_alloc_context()) || !(d->f = avcodec_alloc_frame()))
        goto fail;
    /* H.264 AVI files often have no parameter sets in their header: then
     * they are in the frames (Annex B), where the decoder finds them */
    if (extra && len > 0) {
        d->c->extradata = av_mallocz((size_t)len + FF_INPUT_BUFFER_PADDING_SIZE);
        if (!d->c->extradata)
            goto fail;
        memcpy(d->c->extradata, extra, (size_t)len);
        d->c->extradata_size = len;
    }
    d->c->codec_tag = fourcc;
    d->c->width = width;            /* (the WMV decoders need them) */
    d->c->height = height;
    d->c->has_b_frames = delay > 0 && delay < 16 ? delay : 0;
    if (avcodec_open(d->c, (AVCodec *)codec) < 0) {
        av_freep(&d->c->extradata);
        av_freep(&d->c);
        goto fail;
    }
    return d;
fail:
    ffv_destroy(d);
    return NULL;
}

void ffv_destroy(ffv_dec *d)
{
    if (!d)
        return;
    if (d->c) {
        if (d->c->codec)
            avcodec_close(d->c);
        av_freep(&d->c->extradata);
        av_free(d->c);
    }
    av_free(d->f);
    free(d->buf);
    free(d);
}

/* The decoder's picture d->f into pic: 1, or 0 if it is not 4:2:0 */
static int picture(ffv_dec *d, ffv_pic *pic)
{
    pic->tag = d->f->reordered_opaque;
    pic->y = d->f->data[0];
    pic->u = d->f->data[1];
    pic->v = d->f->data[2];
    pic->ystride = d->f->linesize[0];
    pic->cstride = d->f->linesize[1];
    pic->width = d->c->width;
    pic->height = d->c->height;
    if (d->c->codec_id == CODEC_ID_H264 && tinyvid_h264_size)
        tinyvid_h264_size(d->c, &pic->width, &pic->height);
    pic->interlaced = d->f->interlaced_frame;
    /* (not marked: HD is taken as BT.709, but DivX and Xvid films, whose
     * encoders used BT.601 for any size) */
    pic->bt709 = d->c->colorspace == AVCOL_SPC_BT709 ||
                 (d->c->colorspace != AVCOL_SPC_BT470BG &&
                  d->c->colorspace != AVCOL_SPC_SMPTE170M && d->c->height >= 600 &&
                  d->c->codec_id != CODEC_ID_MPEG4);
    return d->c->pix_fmt == PIX_FMT_YUV420P || d->c->pix_fmt == PIX_FMT_YUVJ420P;
}

int ffv_decode(ffv_dec *d, const uint8_t *buf, int len, long long tag, ffv_pic *pic)
{
    AVPacket pkt;
    int got = 0;

    av_init_packet(&pkt);          /* (which leaves data and size as they are) */
    pkt.data = NULL;
    pkt.size = 0;
    if (len > 0) {
        if (len + FF_INPUT_BUFFER_PADDING_SIZE > d->cap) {
            uint8_t *b = realloc(d->buf, (size_t)len + FF_INPUT_BUFFER_PADDING_SIZE);
            if (!b)
                return 0;
            d->buf = b;
            d->cap = len + FF_INPUT_BUFFER_PADDING_SIZE;
        }
        memcpy(d->buf, buf, (size_t)len);
        memset(d->buf + len, 0, FF_INPUT_BUFFER_PADDING_SIZE);
        pkt.data = d->buf;
        pkt.size = len;
    }
    d->c->reordered_opaque = tag;   /* (FFmpeg gives it to the picture this
                                     * sample starts, and keeps it with it) */
    if (avcodec_decode_video2(d->c, d->f, &got, &pkt) < 0 || !got || !d->f->data[0])
        return 0;
    return picture(d, pic);
}

int ffv_held(ffv_dec *d, ffv_pic *pic)
{
    return tinyvid_h263_held(d->c, d->f) && picture(d, pic);
}

int ffv_delay(const ffv_dec *d)
{
    return d->c->has_b_frames;
}

void ffv_skip_b(ffv_dec *d, int on)
{
    d->c->skip_frame = on ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
}

void ffv_size(const ffv_dec *d, int *w, int *h)
{
    *w = d->c->width;
    *h = d->c->height;
}

void ffv_par(const ffv_dec *d, int *num, int *den)
{
    *num = d->c->sample_aspect_ratio.num;
    *den = d->c->sample_aspect_ratio.den;
    if (*num <= 0 || *den <= 0)
        *num = *den = 1;
}

void ffv_reset(ffv_dec *d)
{
    avcodec_flush_buffers(d->c);
}

/* ------------------------------------------------------------ colour */

/* Y'CbCr (video range) to RGB, 16.16 fixed point, per matrix (0: BT.601,
 * 1: BT.709); clip[] takes a sum >> 16 to 0..255 */
static int Ty[256], Trv[2][256], Tguv[2][2][256], Tbu[2][256];
static uint8_t clip_tab[1024];
#define CLIP(v) clip_tab[((v) >> 16) + 384]

static void tables(void)
{
    static const double k[2][4] = {     /* R from V, G from U, G from V, B from U */
        { 1.596, 0.391, 0.813, 2.018 },
        { 1.793, 0.213, 0.533, 2.112 }
    };
    int i, m;
    for (i = 0; i < 256; i++) {
        Ty[i] = (int)((i - 16) * 1.164 * 65536 + 32768);
        for (m = 0; m < 2; m++) {
            Trv[m][i] = (int)((i - 128) * k[m][0] * 65536);
            Tguv[m][0][i] = (int)(-(i - 128) * k[m][1] * 65536);
            Tguv[m][1][i] = (int)(-(i - 128) * k[m][2] * 65536);
            Tbu[m][i] = (int)((i - 128) * k[m][3] * 65536);
        }
    }
    for (i = 0; i < 1024; i++)
        clip_tab[i] = (uint8_t)(i < 384 ? 0 : i > 384 + 255 ? 255 : i - 384);
}

/* Two rows (or the last one) of pixels sharing a row of chroma: each
 * pair of pixels on each row shares a chroma sample. PUT(dst, x, r, g, b)
 * stores one pixel. */
#define ROWS(NAME, TYPE, PUT)                                               \
static void NAME(const uint8_t *y0, const uint8_t *y1, const uint8_t *pu,   \
                 const uint8_t *pv, TYPE *d0, TYPE *d1, int w, int m)       \
{                                                                           \
    int x;                                                                  \
    for (x = 0; x < w; x += 2) {                                            \
        int c = x >> 1, rv = Trv[m][pv[c]];                                 \
        int guv = Tguv[m][0][pu[c]] + Tguv[m][1][pv[c]], bu = Tbu[m][pu[c]]; \
        int l = Ty[y0[x]];                                                  \
        PUT(d0, x, CLIP(l + rv), CLIP(l + guv), CLIP(l + bu));              \
        if (d1) {                                                           \
            l = Ty[y1[x]];                                                  \
            PUT(d1, x, CLIP(l + rv), CLIP(l + guv), CLIP(l + bu));          \
        }                                                                   \
        if (x + 1 < w) {                                                    \
            l = Ty[y0[x + 1]];                                              \
            PUT(d0, x + 1, CLIP(l + rv), CLIP(l + guv), CLIP(l + bu));      \
            if (d1) {                                                       \
                l = Ty[y1[x + 1]];                                          \
                PUT(d1, x + 1, CLIP(l + rv), CLIP(l + guv), CLIP(l + bu));  \
            }                                                               \
        }                                                                   \
    }                                                                       \
}

/* (little-endian, as the player's other picture paths: B, G, R, 0) */
#define PUT_BGRA(d, x, r, g, b) ((d)[x] = (uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (b))
#define PUT_565(d, x, r, g, b) ((d)[x] = (uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3))
#define PUT_555(d, x, r, g, b) ((d)[x] = (uint16_t)(((r) >> 3) << 10 | ((g) >> 3) << 5 | (b) >> 3))
ROWS(rows_bgra, uint32_t, PUT_BGRA)
ROWS(rows_565, uint16_t, PUT_565)
ROWS(rows_555, uint16_t, PUT_555)

void ffv_to_rgb(const ffv_pic *p, uint8_t *dst, int stride, int fmt)
{
    static int ready;
    int y, m = p->bt709 ? 1 : 0;

    if (!ready) {
        tables();
        ready = 1;
    }
    for (y = 0; y < p->height; y += 2) {
        const uint8_t *y0 = p->y + (size_t)y * p->ystride, *y1 = y0 + p->ystride;
        const uint8_t *pu = p->u + (size_t)(y >> 1) * p->cstride;
        const uint8_t *pv = p->v + (size_t)(y >> 1) * p->cstride;
        uint8_t *d0 = dst + (size_t)y * stride, *d1 = y + 1 < p->height ? d0 + stride : NULL;
        if (fmt == PIX_BGRA32)
            rows_bgra(y0, y1, pu, pv, (uint32_t *)d0, (uint32_t *)d1, p->width, m);
        else if (fmt == PIX_RGB565)
            rows_565(y0, y1, pu, pv, (uint16_t *)d0, (uint16_t *)d1, p->width, m);
        else
            rows_555(y0, y1, pu, pv, (uint16_t *)d0, (uint16_t *)d1, p->width, m);
    }
}
