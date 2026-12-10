/*
 * Copyright (C) 2026 M. Glargaard, aka graybox
 *
 * This software is provided "as-is", without any express or implied
 * warranty. In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would
 *    be appreciated but is not required.
 *
 * 2. Altered source versions must be plainly marked as such, and must not
 *    be misrepresented as being the original software.
 *
 * 3. This notice may not be removed or altered from any source distribution.
 */
/*
 * aviplay - a small AVI player.
 *
 *   video: MPEG-4 ASP (Xvid, DivX 4/5, FMP4) through xvidcore,
 *          Motion-JPEG through stb_image when built with WITH_MJPEG
 *   audio: MPEG-1/2 Layer III (minimp3), Layer I/II with WITH_MP2,
 *          uncompressed PCM (8/16 bit, mono/stereo)
 *
 * This file reads AVI files and decodes them; the window, keys, sound
 * output and clock are tinyvid's shared player (video/player.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include <xvid.h>
#include "player.h"

#ifndef TINYVID_MULTI               /* in tinyvid, mpegplay.c has minimp3 */
#ifndef WITH_MP2
#define MINIMP3_ONLY_MP3
#endif
#define MINIMP3_IMPLEMENTATION
#endif
#include "minimp3.h"

#ifdef WITH_MJPEG
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
/* stb_image is used as it is: keep its warnings out of ours */
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 6))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wshift-negative-value"
#endif
#include "stb_image.h"
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 6))
#pragma GCC diagnostic pop
#endif
#endif

/* ======================================================================
 * small helpers
 * ====================================================================== */

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

#define FCC(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | \
                         ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

/* ======================================================================
 * AVI
 * ====================================================================== */

#define AVIIF_KEYFRAME 0x10
enum { KEY_NO, KEY_YES, KEY_UNKNOWN };
enum { VC_NONE, VC_MPEG4, VC_MJPEG, VC_MSMPEG4 };
enum { AC_NONE, AC_PCM, AC_MPA };

typedef struct {
    uint32_t pos;       /* file offset of the payload */
    uint32_t size;
    uint8_t  key;
} chunk_t;

typedef struct {
    chunk_t *c;
    int n, cap;
    uint32_t max;       /* largest chunk */
} clist_t;

static struct {
    FILE *f;
    long  file_size;
    long  movi_pos, movi_end;       /* contents of LIST movi, after 'movi' */
    long  idx1_pos;
    uint32_t idx1_size;
    uint32_t avih_us;               /* microseconds per frame from avih */

    int vstream, vcodec, width, height;
    uint32_t fourcc, v_scale, v_rate;
    double fps;
    int ar_x, ar_y;                 /* display aspect from 'vprp', if any */

    int astream, acodec;
    int a_tag, a_channels, a_srate, a_bits, a_align;
    uint32_t a_avgbytes, a_scale, a_rate, a_samplesize;

    clist_t v, a;
    int64_t *a_start;               /* first sample of each audio chunk */
} avi;

static void clist_add(clist_t *l, uint32_t pos, uint32_t size, int key)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 4096;
        l->c = xrealloc(l->c, (size_t)l->cap * sizeof(*l->c));
    }
    l->c[l->n].pos = pos;
    l->c[l->n].size = size;
    l->c[l->n].key = (uint8_t)key;
    l->n++;
    if (size > l->max)
        l->max = size;
}

static int stream_of(uint32_t ckid)
{
    int a = (int)(ckid & 0xff) - '0', b = (int)((ckid >> 8) & 0xff) - '0';
    if (a < 0 || a > 9 || b < 0 || b > 9)
        return -1;
    return a * 10 + b;
}

/* 1 = video, 2 = audio, 0 = other */
static int chunk_kind(uint32_t ckid)
{
    int s = stream_of(ckid);
    uint32_t t = ckid >> 16;
    if (s < 0)
        return 0;
    if (s == avi.vstream && (t == ('d' | 'c' << 8) || t == ('d' | 'b' << 8)))
        return 1;
    if (s == avi.astream && t == ('w' | 'b' << 8))
        return 2;
    return 0;
}

static int fourcc_in(uint32_t fcc, const char *list)
{
    char f[5];
    int i;
    for (i = 0; i < 4; i++) {
        char c = (char)((fcc >> (8 * i)) & 0xff);
        f[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    f[4] = 0;
    for (; *list; list += 5)
        if (!memcmp(f, list, 4))
            return 1;
    return 0;
}

static int video_codec_of(uint32_t fcc)
{
    /* each entry is 4 chars + a separator */
    if (fourcc_in(fcc, "XVID DIVX DX50 FMP4 MP4V M4S2 DIV5 "))
        return VC_MPEG4;
    if (fourcc_in(fcc, "DIV3 DIV4 MP43 MP42 MP41 MPG4 AP41 DIV2 DIV1 "))
        return VC_MSMPEG4;
    if (fourcc_in(fcc, "MJPG JPEG AVDJ "))
        return VC_MJPEG;
    return VC_NONE;
}

static void avi_parse_strl(long end, int sidx)
{
    FILE *f = avi.f;
    uint8_t h[8], b[64];
    int type = 0;

    while (ftell(f) + 8 <= end && fread(h, 1, 8, f) == 8) {
        uint32_t id = rd32(h), sz = rd32(h + 4);
        long next = ftell(f) + (long)sz + (long)(sz & 1);
        size_t n = sz < sizeof(b) ? sz : sizeof(b);

        memset(b, 0, sizeof(b));
        if ((id == FCC('s','t','r','h') || id == FCC('s','t','r','f') ||
             id == FCC('v','p','r','p')) && fread(b, 1, n, f) != n)
            return;

        if (id == FCC('s','t','r','h')) {
            uint32_t t = rd32(b);
            if (t == FCC('v','i','d','s') && avi.vstream < 0) {
                type = 1;
                avi.vstream = sidx;
                avi.fourcc = rd32(b + 4);
                avi.v_scale = rd32(b + 20);
                avi.v_rate = rd32(b + 24);
            } else if (t == FCC('a','u','d','s') && avi.astream < 0) {
                type = 2;
                avi.astream = sidx;
                avi.a_scale = rd32(b + 20);
                avi.a_rate = rd32(b + 24);
                avi.a_samplesize = rd32(b + 44);
            }
        } else if (id == FCC('s','t','r','f') && type == 1) {
            int32_t hgt = (int32_t)rd32(b + 8);
            uint32_t comp = rd32(b + 16);
            avi.width = (int32_t)rd32(b + 4);
            avi.height = hgt < 0 ? -hgt : hgt;
            if (comp)
                avi.fourcc = comp;
        } else if (id == FCC('v','p','r','p') && type == 1 && n >= 24) {
            uint32_t ar = rd32(b + 20);     /* dwFrameAspectRatio, e.g. 16:9 */
            avi.ar_x = (int)(ar >> 16);
            avi.ar_y = (int)(ar & 0xffff);
        } else if (id == FCC('s','t','r','f') && type == 2) {
            avi.a_tag = rd16(b);
            avi.a_channels = rd16(b + 2);
            avi.a_srate = (int)rd32(b + 4);
            avi.a_avgbytes = rd32(b + 8);
            avi.a_align = rd16(b + 12);
            avi.a_bits = rd16(b + 14);
        }
        if (fseek(f, next, SEEK_SET) != 0)
            return;
    }
}

static void avi_parse_hdrl(long end)
{
    FILE *f = avi.f;
    uint8_t h[12];
    int sidx = 0;

    while (ftell(f) + 8 <= end && fread(h, 1, 8, f) == 8) {
        uint32_t id = rd32(h), sz = rd32(h + 4);
        long start = ftell(f);
        long next = start + (long)sz + (long)(sz & 1);

        if (id == FCC('a','v','i','h')) {
            if (fread(h, 1, 4, f) == 4)
                avi.avih_us = rd32(h);
        } else if (id == FCC('L','I','S','T') && fread(h, 1, 4, f) == 4 &&
                   rd32(h) == FCC('s','t','r','l')) {
            avi_parse_strl(start + (long)sz, sidx++);
        }
        if (fseek(f, next, SEEK_SET) != 0)
            return;
    }
}

/* Use the idx1 index. Returns the number of video entries found. */
static int avi_load_idx1(void)
{
    FILE *f = avi.f;
    uint32_t i, n = avi.idx1_size / 16;
    long base = -1;
    uint8_t e[16], id[4];

    if (!avi.idx1_pos || !n)
        return 0;

    /* Offsets are relative to the 'movi' fourcc, or (some muxers) absolute. */
    fseek(f, avi.idx1_pos, SEEK_SET);
    for (i = 0; i < n && i < 64 && base < 0; i++) {
        long cand[2];
        int k;
        if (fread(e, 1, 16, f) != 16)
            return 0;
        if (!chunk_kind(rd32(e)))
            continue;
        cand[0] = avi.movi_pos - 4 + (long)rd32(e + 8);
        cand[1] = (long)rd32(e + 8);
        for (k = 0; k < 2 && base < 0; k++) {
            long here = ftell(f);
            if (fseek(f, cand[k], SEEK_SET) == 0 && fread(id, 1, 4, f) == 4 &&
                rd32(id) == rd32(e))
                base = k == 0 ? avi.movi_pos - 4 : 0;
            fseek(f, here, SEEK_SET);
        }
    }
    if (base < 0)
        return 0;

    fseek(f, avi.idx1_pos, SEEK_SET);
    for (i = 0; i < n; i++) {
        uint32_t ck, flags, pos, size;
        int kind;
        if (fread(e, 1, 16, f) != 16)
            break;
        ck = rd32(e);
        flags = rd32(e + 4);
        pos = (uint32_t)(base + (long)rd32(e + 8) + 8);
        size = rd32(e + 12);
        kind = chunk_kind(ck);
        if (!kind || (long)pos + (long)size > avi.file_size)
            continue;
        if (kind == 1)
            clist_add(&avi.v, pos, size,
                      (flags & AVIIF_KEYFRAME) ? KEY_YES : KEY_NO);
        else
            clist_add(&avi.a, pos, size, KEY_YES);
    }

    /* An index without any key frame flag is useless for seeking. */
    if (avi.v.n) {
        int k, any = 0;
        for (k = 0; k < avi.v.n; k++)
            any |= avi.v.c[k].key == KEY_YES;
        if (!any)
            for (k = 0; k < avi.v.n; k++)
                avi.v.c[k].key = KEY_UNKNOWN;
    }
    return avi.v.n;
}

/* No (usable) idx1: walk the movi list. */
static void avi_scan_movi(void)
{
    FILE *f = avi.f;
    long pos = avi.movi_pos;
    uint8_t h[8];

    avi.v.n = avi.a.n = 0;
    while (pos + 8 <= avi.movi_end) {
        uint32_t id, sz;
        int kind;
        if (fseek(f, pos, SEEK_SET) != 0 || fread(h, 1, 8, f) != 8)
            break;
        id = rd32(h);
        sz = rd32(h + 4);
        if (id == FCC('L','I','S','T')) {   /* 'rec ' list: step inside */
            pos += 12;
            continue;
        }
        if (pos + 8 + (long)sz > avi.file_size)
            break;                          /* truncated file */
        kind = chunk_kind(id);
        if (kind == 1)
            clist_add(&avi.v, (uint32_t)(pos + 8), sz, KEY_UNKNOWN);
        else if (kind == 2)
            clist_add(&avi.a, (uint32_t)(pos + 8), sz, KEY_YES);
        pos += 8 + (long)sz + (long)(sz & 1);
    }
}

static void avi_close(void)
{
    if (avi.f)
        fclose(avi.f);
    free(avi.v.c);
    free(avi.a.c);
    free(avi.a_start);
    memset(&avi, 0, sizeof(avi));
}

static int avi_open(const char *path)
{
    FILE *f;
    uint8_t h[12];
    long riff_end;

    avi_close();
    avi.vstream = avi.astream = -1;

    f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return -1;
    }
    avi.f = f;
    fseek(f, 0, SEEK_END);
    avi.file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (fread(h, 1, 12, f) != 12 || rd32(h) != FCC('R','I','F','F') ||
        rd32(h + 8) != FCC('A','V','I',' ')) {
        fprintf(stderr, "%s: not an AVI file\n", path);
        return -1;
    }
    riff_end = 8 + (long)rd32(h + 4);
    if (riff_end > avi.file_size)
        riff_end = avi.file_size;

    while (ftell(f) + 8 <= riff_end && fread(h, 1, 8, f) == 8) {
        uint32_t id = rd32(h), sz = rd32(h + 4);
        long start = ftell(f);
        long next = start + (long)sz + (long)(sz & 1);

        if (id == FCC('L','I','S','T') && fread(h + 8, 1, 4, f) == 4) {
            uint32_t type = rd32(h + 8);
            if (type == FCC('h','d','r','l'))
                avi_parse_hdrl(start + (long)sz);
            else if (type == FCC('m','o','v','i')) {
                avi.movi_pos = start + 4;
                avi.movi_end = start + (long)sz;
                if (avi.movi_end > avi.file_size)
                    avi.movi_end = avi.file_size;
            }
        } else if (id == FCC('i','d','x','1')) {
            avi.idx1_pos = start;
            avi.idx1_size = sz;
        }
        if (next <= start - 8 || fseek(f, next, SEEK_SET) != 0)
            break;
    }

    if (avi.vstream < 0 || !avi.movi_pos || avi.width <= 0 || avi.height <= 0) {
        fprintf(stderr, "%s: no video stream found\n", path);
        return -1;
    }

    avi.vcodec = video_codec_of(avi.fourcc);
    if (avi.vcodec == VC_MSMPEG4) {
        fprintf(stderr, "%s: MS-MPEG4 / DivX 3 video (%.4s) is not supported\n",
                path, (const char *)&avi.fourcc);
        return -1;
    }
#ifndef WITH_MJPEG
    if (avi.vcodec == VC_MJPEG) {
        fprintf(stderr, "%s: Motion-JPEG support was not compiled in (make MJPEG=1)\n", path);
        return -1;
    }
#endif
    if (avi.vcodec == VC_NONE) {
        fprintf(stderr, "%s: unknown video codec '%.4s', trying MPEG-4\n",
                path, (const char *)&avi.fourcc);
        avi.vcodec = VC_MPEG4;
    }

    if (avi.v_rate && avi.v_scale)
        avi.fps = (double)avi.v_rate / (double)avi.v_scale;
    else if (avi.avih_us)
        avi.fps = 1e6 / (double)avi.avih_us;
    if (avi.fps <= 0.5 || avi.fps > 1000)
        avi.fps = 25;

    if (avi.astream >= 0) {
        if (avi.a_tag == 0x0001 && (avi.a_bits == 8 || avi.a_bits == 16) &&
            avi.a_channels > 0 && avi.a_align > 0)
            avi.acodec = AC_PCM;
        else if (avi.a_tag == 0x0055)
            avi.acodec = AC_MPA;
#ifdef WITH_MP2
        else if (avi.a_tag == 0x0050)
            avi.acodec = AC_MPA;
#endif
        if (avi.acodec == AC_NONE || avi.a_srate <= 0) {
            fprintf(stderr, "%s: audio format 0x%04x not supported, playing without sound\n",
                    path, avi.a_tag);
            avi.acodec = AC_NONE;
            avi.astream = -1;
        }
    }

    if (!avi_load_idx1())
        avi_scan_movi();
    if (!avi.v.n) {
        fprintf(stderr, "%s: no video frames\n", path);
        return -1;
    }

    /* Start time (in samples) of every audio chunk, for seeking. */
    if (avi.a.n) {
        int k;
        int64_t bytes = 0;
        int vbr = avi.acodec == AC_MPA && avi.a_samplesize == 0 &&
                  avi.a_scale && avi.a_rate;
        avi.a_start = xrealloc(NULL, (size_t)avi.a.n * sizeof(int64_t));
        for (k = 0; k < avi.a.n; k++) {
            if (avi.acodec == AC_PCM)
                avi.a_start[k] = bytes / avi.a_align;
            else if (vbr)
                avi.a_start[k] = (int64_t)((double)k * avi.a_scale *
                                 avi.a_srate / avi.a_rate + 0.5);
            else if (avi.a_avgbytes)
                avi.a_start[k] = (int64_t)((double)bytes * avi.a_srate /
                                 avi.a_avgbytes + 0.5);
            else
                avi.a_start[k] = 0;
            bytes += avi.a.c[k].size;
        }
    }
    return 0;
}

/* ======================================================================
 * video decoding
 * ====================================================================== */

static struct {
    void    *xvid;
    uint8_t *buf;                   /* compressed frame (+ padding) */
    int      next;                  /* next chunk to decode */
    int      discont;               /* first decode after a jump */
} V;


/* Display aspect from the AVI 'vprp' header, or 0. */
static double avi_aspect(void)
{
    if (avi.ar_x > 0 && avi.ar_y > 0) {
        double a = (double)avi.ar_x / avi.ar_y;
        if (a > 0.5 && a < 4)
            return a;
    }
    return 0;
}

/* The MPEG-4 stream's pixel aspect (VOL header): the display aspect. */
static void video_set_par(int par, int pw, int ph)
{
    static const int tab[6][2] = {
        { 1, 1 }, { 1, 1 }, { 12, 11 }, { 10, 11 }, { 16, 11 }, { 40, 33 }
    };
    if (par >= 1 && par <= 5) {
        pw = tab[par][0];
        ph = tab[par][1];
    } else if (par != XVID_PAR_EXT || pw <= 0 || ph <= 0) {
        pw = ph = 1;
    }
    if (pw != ph)
        vid_set_aspect((double)VI.width * pw / ((double)VI.height * ph));
    else
        vid_set_aspect(avi_aspect());
}

#ifdef WITH_MJPEG
static int mjpeg_decode(const uint8_t *bs, int len)
{
    int w, h, n, x, y;
    uint8_t *rgb = stbi_load_from_memory(bs, len, &w, &h, &n, 3);

    if (!rgb)
        return 0;
    if (w != VI.width || h != VI.height)
        vid_set_size(w, h);
    if (!VF.buf) {
        stbi_image_free(rgb);
        return 0;
    }
    for (y = 0; y < h; y++) {
        const uint8_t *s = rgb + (size_t)y * w * 3;
        uint8_t *d = VF.buf + (size_t)y * VF.stride;
        for (x = 0; x < w; x++, s += 3) {
            if (VF.format == PIX_BGRA32) {
                d[4 * x] = s[2];
                d[4 * x + 1] = s[1];
                d[4 * x + 2] = s[0];
                d[4 * x + 3] = 0;
            } else if (VF.format == PIX_RGB565) {
                ((uint16_t *)d)[x] = (uint16_t)(((s[0] >> 3) << 11) |
                                     ((s[1] >> 2) << 5) | (s[2] >> 3));
            } else {
                ((uint16_t *)d)[x] = (uint16_t)(((s[0] >> 3) << 10) |
                                     ((s[1] >> 3) << 5) | (s[2] >> 3));
            }
        }
    }
    stbi_image_free(rgb);
    return 1;
}
#endif

/* Decode video chunk i into VF. Returns 1 if it holds a new picture.
 * Before the picture buffers exist, only the stream headers are read. */
static int video_decode(int i)
{
    const chunk_t *c = &avi.v.c[i];
    uint8_t *bs = V.buf;
    int len = (int)c->size, got = 0;

    if (!len)
        return 0;                   /* dropped frame: repeat the last one */
    if (fseek(avi.f, (long)c->pos, SEEK_SET) != 0 ||
        fread(V.buf, 1, c->size, avi.f) != c->size)
        return 0;
    memset(V.buf + c->size, 0, 64); /* Xvid reads 32 bits at a time */

#ifdef WITH_MJPEG
    if (avi.vcodec == VC_MJPEG)
        return mjpeg_decode(V.buf, len);
#endif

    while (len > 1 && !got) {
        xvid_dec_frame_t fr;
        xvid_dec_stats_t st;
        int used;

        memset(&fr, 0, sizeof(fr));
        memset(&st, 0, sizeof(st));
        fr.version = XVID_VERSION;
        st.version = XVID_VERSION;
        /* An AVI holds one frame per chunk in decode order (VfW style):
         * low-delay mode handles packed B-frames and placeholders. */
        fr.general = XVID_LOWDELAY;
        if (V.discont) {
            fr.general |= XVID_DISCONTINUITY;
            V.discont = 0;
        }
        fr.bitstream = bs;
        fr.length = len;
        if (VF.buf) {
            fr.output.plane[0] = VF.buf;
            fr.output.stride[0] = VF.stride;
            fr.output.csp = VF.format == PIX_BGRA32 ? XVID_CSP_BGRA
                          : VF.format == PIX_RGB565 ? XVID_CSP_RGB565
                          : XVID_CSP_RGB555;
        } else {
            fr.output.csp = XVID_CSP_NULL;
        }

        used = xvid_decore(V.xvid, XVID_DEC_DECODE, &fr, &st);
        if (used < 0)
            break;
        if (st.type == XVID_TYPE_VOL) {
            vid_set_size(st.data.vol.width, st.data.vol.height);
            video_set_par(st.data.vol.par, st.data.vol.par_width,
                          st.data.vol.par_height);
        } else if (st.type > 0) {
            got = VF.buf != NULL;
        }
        if (used == 0)
            break;
        bs += used;
        len -= used;
    }
    return got;
}

static int video_open(void)
{
    static int xvid_ready;
    xvid_dec_create_t dc;

    V.buf = xrealloc(NULL, (size_t)avi.v.max + 64);
    if (avi.vcodec != VC_MPEG4)
        return 0;

    if (!xvid_ready) {
        xvid_gbl_init_t gi;
        memset(&gi, 0, sizeof(gi));
        gi.version = XVID_VERSION;
        xvid_global(NULL, XVID_GBL_INIT, &gi, NULL);
        xvid_ready = 1;
    }
    memset(&dc, 0, sizeof(dc));
    dc.version = XVID_VERSION;
    dc.width = VI.width;
    dc.height = VI.height;
    if (xvid_decore(NULL, XVID_DEC_CREATE, &dc, NULL) < 0) {
        msg("cannot create Xvid decoder\n");
        return -1;
    }
    V.xvid = dc.handle;
    /* Read the stream headers (VOL) of the first frame: the real picture
     * size and pixel aspect, and in case the file has them only there. */
    video_decode(0);
    return 0;
}

static void video_close(void)
{
    if (V.xvid)
        xvid_decore(V.xvid, XVID_DEC_DESTROY, NULL, NULL);
    free(V.buf);
    memset(&V, 0, sizeof(V));
}

/* Is video chunk i a key frame? Looks at the data if the index can't say. */
static int video_is_key(int i)
{
    chunk_t *c = &avi.v.c[i];

    if (c->key == KEY_UNKNOWN) {
        uint8_t b[512];         /* VOS/VOL headers may come before the VOP */
        size_t n = c->size < sizeof(b) ? c->size : sizeof(b), j;
        c->key = KEY_NO;
        if (avi.vcodec == VC_MJPEG)
            c->key = c->size ? KEY_YES : KEY_NO;
        else if (c->size > 32 &&   /* not a placeholder / not-coded VOP */
                 fseek(avi.f, (long)c->pos, SEEK_SET) == 0 &&
                 fread(b, 1, n, avi.f) == n) {
            for (j = 0; j + 4 < n; j++)
                if (b[j] == 0 && b[j + 1] == 0 && b[j + 2] == 1 && b[j + 3] == 0xb6) {
                    if ((b[j + 4] >> 6) == 0)   /* I-VOP */
                        c->key = KEY_YES;
                    break;
                }
        }
    }
    return c->key == KEY_YES;
}

/* Position video for time t: start decoding at the key frame before it.
 * Returns the time of the frame to show first (the player decodes the
 * frames before it without showing them). */
static double avi_seek(double t, double from)
{
    int f = (int)(t * avi.fps + 1e-6), cur = (int)(from * avi.fps), k;

    if (f >= avi.v.n) f = avi.v.n - 1;
    if (f < 0) f = 0;
    k = f;
    while (k > 0 && !video_is_key(k))
        k--;
    V.next = k;
    V.discont = 1;
    /* Jumping forward must not land before where we are. */
    if (t > from && f <= cur) {
        int j;
        for (j = cur + 1; j < avi.v.n; j++)
            if (video_is_key(j)) {
                V.next = j;
                return j / avi.fps;
            }
    }
    return f / avi.fps;
}

static int avi_video(double *pts)
{
    if (V.next >= avi.v.n)
        return -1;
    *pts = V.next / avi.fps;
    return video_decode(V.next++);
}

/* ======================================================================
 * audio
 * ====================================================================== */

static struct {
    int      next;                  /* next audio chunk */
    int64_t  skip;                  /* decoded samples still to discard */
    mp3dec_t mp3;
    uint8_t *in;                    /* compressed input */
    int      in_len, in_cap;
    int16_t *pcm;                   /* decoded, stereo */
    int      pcm_len, pcm_pos, pcm_cap;
} A;


static int audio_read_chunk(uint8_t *dst)
{
    const chunk_t *c = &avi.a.c[A.next++];
    if (fseek(avi.f, (long)c->pos, SEEK_SET) != 0 ||
        fread(dst, 1, c->size, avi.f) != c->size)
        return 0;
    return (int)c->size;
}

static int mpa_frame_samples(const mp3dec_frame_info_t *fi)
{
    if (fi->layer == 1) return 384;
    if (fi->layer == 3 && fi->hz < 32000) return 576;
    return 1152;
}

/* Decode the next piece of sound into A.pcm. Returns frames, 0 at the end. */
static int audio_decode_more(void)
{
    A.pcm_pos = A.pcm_len = 0;

    if (avi.acodec == AC_PCM) {
        while (A.next < avi.a.n) {
            int bytes = audio_read_chunk(A.in), n = bytes / avi.a_align, k, ch;
            const uint8_t *p = A.in;
            if (n > A.pcm_cap) {
                A.pcm_cap = n;
                A.pcm = xrealloc(A.pcm, (size_t)n * 2 * sizeof(int16_t));
            }
            for (k = 0; k < n; k++, p += avi.a_align)
                for (ch = 0; ch < 2; ch++) {
                    int c = ch < avi.a_channels ? ch : 0;
                    A.pcm[2 * k + ch] = avi.a_bits == 8
                        ? (int16_t)((p[c] - 128) << 8)
                        : (int16_t)rd16(p + 2 * c);
                }
            if (n > 0)
                return A.pcm_len = n;
        }
        return 0;
    }

    for (;;) {
        mp3dec_frame_info_t fi;
        int16_t out[MINIMP3_MAX_SAMPLES_PER_FRAME];
        int n, k;

        /* keep enough input for minimp3 to find and check a frame */
        while (A.in_len < 16384 && A.next < avi.a.n) {
            int len = audio_read_chunk(A.in + A.in_len);
            A.in_len += len;
        }
        if (A.in_len == 0)
            return 0;

        memset(&fi, 0, sizeof(fi));
        n = mp3dec_decode_frame(&A.mp3, A.in, A.in_len, out, &fi);
        if (fi.frame_bytes == 0) {          /* nothing decodable left */
            A.in_len = 0;
            continue;
        }
        A.in_len -= fi.frame_bytes;
        memmove(A.in, A.in + fi.frame_bytes, (size_t)A.in_len);

        if (n == 0) {
            if (fi.hz <= 0)
                continue;                   /* skipped junk */
            /* A frame that could not be decoded (e.g. its bit reservoir
             * lies before a jump): keep the time line with silence. */
            n = mpa_frame_samples(&fi);
            memset(A.pcm, 0, (size_t)n * 2 * sizeof(int16_t));
        } else if (fi.channels == 1) {
            for (k = 0; k < n; k++)
                A.pcm[2 * k] = A.pcm[2 * k + 1] = out[k];
        } else {
            memcpy(A.pcm, out, (size_t)n * 2 * sizeof(int16_t));
        }
        return A.pcm_len = n;
    }
}

/* Stereo frames for the player, from time set by avi_audio_seek(). */
static int avi_audio_read(int16_t *out, int max)
{
    for (;;) {
        int n;
        if (A.pcm_pos >= A.pcm_len && !audio_decode_more())
            return 0;
        n = A.pcm_len - A.pcm_pos;
        if (A.skip > 0) {
            if (n > A.skip)
                n = (int)A.skip;
            A.pcm_pos += n;
            A.skip -= n;
            continue;
        }
        if (n > max)
            n = max;
        memcpy(out, A.pcm + 2 * A.pcm_pos, (size_t)n * 2 * sizeof(int16_t));
        A.pcm_pos += n;
        return n;
    }
}

/* Position the sound at time t (sample exact). */
static void avi_audio_seek(double t)
{
    int64_t s = (int64_t)(t * avi.a_srate + 0.5);
    int lo = 0, hi = avi.a.n - 1;

    while (lo < hi) {               /* last chunk starting at or before s */
        int mid = (lo + hi + 1) / 2;
        if (avi.a_start[mid] <= s) lo = mid;
        else hi = mid - 1;
    }
    A.next = lo;
    A.skip = avi.a.n ? s - avi.a_start[lo] : 0;
    if (A.skip < 0)
        A.skip = 0;
    A.in_len = A.pcm_len = A.pcm_pos = 0;
    mp3dec_init(&A.mp3);
}

/* ======================================================================
 * the source for the player
 * ====================================================================== */

static void avi_close_all(void)
{
    video_close();
    free(A.in);
    free(A.pcm);
    memset(&A, 0, sizeof(A));
    avi_close();
}

static int avi_open_all(const char *path)
{
    double dur;

    if (avi_open(path) < 0)
        return -1;
    VI.width = avi.width;
    VI.height = avi.height;
    VI.fps = avi.fps;
    VI.aspect = avi_aspect();
    if (video_open() < 0)               /* reads the VOL: size, aspect */
        return -1;
    dur = avi.v.n / avi.fps;
    VI.duration = dur;

    fprintf(stderr, "%s: %dx%d %.3f fps %.4s, %d frames (%d:%02d)",
            path, VI.width, VI.height, avi.fps, (const char *)&avi.fourcc,
            avi.v.n, (int)dur / 60, (int)dur % 60);
    if (avi.acodec != AC_NONE)
        fprintf(stderr, ", %s %d Hz %d ch", avi.acodec == AC_PCM ? "PCM" : "MPEG audio",
                avi.a_srate, avi.a_channels);
    fprintf(stderr, "\n");

    if (avi.acodec != AC_NONE && avi.a.n) {
        VI.audio_rate = avi.a_srate;
        A.in_cap = 16384 + (int)avi.a.max;
        A.in = xrealloc(NULL, (size_t)A.in_cap);
        A.pcm_cap = 4608;
        A.pcm = xrealloc(NULL, (size_t)A.pcm_cap * 2 * sizeof(int16_t));
    }
    return 0;
}

static int avi_probe(const uint8_t *b, int n, const char *path)
{
    if (n >= 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "AVI ", 4))
        return 2;
    return has_extension(path, ".avi .divx") ? 1 : 0;
}

#ifndef TINYVID_MULTI
static
#endif
const struct source aviplay_source = {
    "aviplay", "file.avi",
    avi_open_all, avi_close_all, avi_video, avi_seek,
    avi_audio_seek, avi_audio_read, avi_probe,
};

#ifndef TINYVID_MULTI               /* in tinyvid, tinyvid.c has main() */
int main(int argc, char **argv)
{
    return player_main(argc, argv, &aviplay_source);
}
#endif
