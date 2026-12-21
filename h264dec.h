/* h264dec.h: H.264 video for aviplay (h264dec.c), with FFmpeg 0.6's
 * decoder (third_party/ffmpeg-0.6.7-h264).
 * Copyright (C) 2026 M. Glargaard, aka graybox. LGPL-2.1-or-later, as
 * the decoder it uses. */
#ifndef H264DEC_H
#define H264DEC_H

#include <stdint.h>

typedef struct h264_dec h264_dec;

/* A decoded picture, 4:2:0 */
typedef struct {
    const uint8_t *y, *u, *v;
    int ystride, cstride;
    int width, height;              /* cropped */
    int interlaced, bt709;          /* how the stream marks it */
    long long tag;                  /* the tag of the sample it is from */
} h264_pic;

/* A decoder for MP4 samples (NAL units with length fields) of the stream
 * the 'avcC' record describes; delay: the pictures the file reorders
 * (its edit list's start, in frames), the decoder's least delay */
h264_dec *h264_create(const uint8_t *avcc, int len, int delay);
void h264_destroy(h264_dec *d);

/* Decode one sample (len 0: at the end, a delayed picture), tagged with
 * tag. Pictures come out in display order, h264_delay() samples later,
 * one a sample (none for a sample too damaged), each with the tag of its
 * own sample. Returns 1 with a picture in *pic, else 0. */
int h264_decode(h264_dec *d, const uint8_t *buf, int len, long long tag, h264_pic *pic);

/* Samples between a sample and its picture (may grow at the start) */
int h264_delay(const h264_dec *d);

/* Pixel aspect from the stream (1:1 if it says none) */
void h264_par(const h264_dec *d, int *num, int *den);

/* Forget the pictures before (after a jump: next comes a key frame) */
void h264_reset(h264_dec *d);

/* A picture into RGB: fmt is the player's PIX_BGRA32, PIX_RGB565 or
 * PIX_RGB555; any width and height */
void h264_to_rgb(const h264_pic *p, uint8_t *dst, int stride, int fmt);

#endif
