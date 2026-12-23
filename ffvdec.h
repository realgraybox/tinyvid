/* ffvdec.h: the video decoders aviplay takes from FFmpeg (ffvdec.c):
 * MPEG-4 ASP, H.264, WMV 7/8 and MS-MPEG4 v1-3 (FFmpeg 0.6.7), WMV 9 and
 * VC-1 (FFmpeg 0.7.17), in third_party/ffmpeg.
 * Copyright (C) 2026 M. Glargaard, aka graybox. LGPL-2.1-or-later, as
 * the decoders it uses. */
#ifndef FFVDEC_H
#define FFVDEC_H

#include <stdint.h>

typedef struct ffv_dec ffv_dec;

/* A decoded picture, 4:2:0 */
typedef struct {
    const uint8_t *y, *u, *v;
    int ystride, cstride;
    int width, height;              /* cropped */
    int interlaced, bt709;          /* how the stream marks it */
    long long tag;                  /* the tag of the sample it is from */
} ffv_pic;

/* A decoder: codec is FFmpeg's (an AVCodec, such as h264_decoder or
 * ff_wmv3_decoder, which the caller names so that only the decoders it
 * plays are linked in); fourcc, width and height as the file says; extra:
 * the stream's own header ('avcC' for MP4 H.264, the VOL for MP4 MPEG-4,
 * the bytes after the BITMAPINFOHEADER for WMV); delay: the pictures the file reorders (MP4:
 * its edit list's start, in frames), the decoder's least delay */
ffv_dec *ffv_create(const void *codec, uint32_t fourcc, int width, int height,
                    const uint8_t *extra, int len, int delay);
void ffv_destroy(ffv_dec *d);

/* Decode one sample (len 0: at the end, a delayed picture), tagged with
 * tag. Pictures come out in display order, ffv_delay() samples later,
 * one a sample (none for a sample too damaged), each with the tag of its
 * own sample. Returns 1 with a picture in *pic, else 0. */
int ffv_decode(ffv_dec *d, const uint8_t *buf, int len, long long tag, ffv_pic *pic);

/* MPEG-4 with B-frames: the picture decoded but not given out yet, without
 * waiting for the next sample (which gives it out again). 1, or 0: none */
int ffv_held(ffv_dec *d, ffv_pic *pic);

/* Samples between a sample and its picture (may grow at the start) */
int ffv_delay(const ffv_dec *d);

/* Leave B-frames undecoded (they then give no picture), or no more */
void ffv_skip_b(ffv_dec *d, int on);

/* The picture size as far as the decoder knows it (0: not yet) */
void ffv_size(const ffv_dec *d, int *w, int *h);

/* Pixel aspect from the stream (1:1 if it says none) */
void ffv_par(const ffv_dec *d, int *num, int *den);

/* Forget the pictures before (after a jump: next comes a key frame) */
void ffv_reset(ffv_dec *d);

/* A picture into RGB: fmt is the player's PIX_BGRA32, PIX_RGB565 or
 * PIX_RGB555; any width and height */
void ffv_to_rgb(const ffv_pic *p, uint8_t *dst, int stride, int fmt);

#endif
