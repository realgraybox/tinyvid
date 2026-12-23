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
 * aviplay and mp4play - small AVI and MP4 / QuickTime players.
 *
 * One file for both: aviplay is this file built with NO_MOV (AVI files
 * only), mp4play built with NO_AVI (MP4 and QuickTime files only, through
 * quicktime.c); tinyvid has both. The codecs are build options:
 *
 *   video: MPEG-4 ASP (Xvid, DivX 4/5, FMP4) through ffvdec.c (FFmpeg),
 *          and through it too, when built with them:
 *          DivX 3 (MS-MPEG4 v3): WITH_DIVX3; H.264: WITH_H264;
 *          WMV 7/8/9, VC-1 and MS-MPEG4 v1-3: WITH_VC1,
 *          Motion-JPEG through stb_image when built with WITH_MJPEG,
 *          MPEG-1/2 in AVI (mpeg12dec.c) with WITH_MPEG12
 *   audio: MPEG-1/2 Layer III (minimp3), Layer I/II with WITH_MP2,
 *          AC3 (ac3stereo.c) unless built with NO_AC3, uncompressed PCM
 *          (8/16 bit), u-law and A-law, IMA and Microsoft ADPCM, WMA
 *          with WITH_WMA, AAC with WITH_AAC (MP4)
 *
 * OpenDML (AVI 2.0) files of any size are read: all their RIFF parts,
 * through their own index ('indx' / 'ix##') or by walking the parts.
 *
 * This file reads the files and decodes them; the window, keys, sound
 * output and clock are tinyvid's shared player (video/player.c).
 */
#define _XOPEN_SOURCE 500
#define _POSIX_C_SOURCE 200809L
#ifndef NO_LFS
#define _FILE_OFFSET_BITS 64        /* files over 2 GB on 32-bit systems */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#ifndef NO_AC3
#include "ac3stereo.h"
#endif
#ifdef WITH_MPEG12
#include "mpeg12dec.h"
#endif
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

static long long rd64(const uint8_t *p)
{
    return (long long)rd32(p) | ((long long)rd32(p + 4) << 32);
}

/* big-endian: QuickTime */
static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

#ifndef NO_MOV

static long long be64(const uint8_t *p)
{
    return (long long)be32(p) << 32 | be32(p + 4);
}
#endif

/* File positions are 64-bit (OpenDML files go past 4 GB). */
typedef long long foff_t;

static int seek_to(FILE *f, foff_t off)
{
    return off < 0 ? -1 : fseeko(f, (off_t)off, SEEK_SET);
}

static foff_t fpos_of(FILE *f)
{
    return (foff_t)ftello(f);
}

#define FCC(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | \
                         ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

/* ======================================================================
 * AVI
 * ====================================================================== */

#define AVIIF_KEYFRAME 0x10
enum { KEY_NO, KEY_YES, KEY_UNKNOWN };
enum { VC_NONE, VC_MPEG4, VC_MJPEG, VC_DIVX3, VC_MSMPEG4, VC_H264, VC_WMV, VC_MPEG12, VC_OTHER };
enum { AC_NONE, AC_PCM, AC_LAW, AC_MPA, AC_AC3, AC_IMA, AC_MSADPCM, AC_IMA4, AC_WMA, AC_AAC };
#define TAG_IMA4 0x10000            /* Apple IMA4 (QuickTime; no WAVE tag) */
#define TAG_AAC  0x00FF             /* AAC: one access unit a chunk (MP4) */
#define PCM_BE16 1                  /* PCM variants (QuickTime): big-endian */
#define PCM_S8   2                  /* signed 8-bit */

typedef struct {
    foff_t   pos;       /* file offset of the payload */
    uint32_t size;
    uint8_t  key;
} chunk_t;

typedef struct {
    chunk_t *c;
    int n, cap;
    uint32_t max;       /* largest chunk */
    /* ASF: a chunk is pieces in the file, from fpos/flen[c->pos] on */
    foff_t *fpos;
    uint32_t *flen;
    int nf, fcap;
} clist_t;

#define MAX_PARTS 64                /* RIFF parts: 1 GB each, so 64 GB */

static struct {
    FILE *f;
    foff_t file_size;
    foff_t movi_pos, movi_end;      /* contents of LIST movi, after 'movi' */
    foff_t idx1_pos;
    uint32_t idx1_size;
    /* OpenDML: the movi lists of all RIFF parts (the first is movi_pos),
     * and the streams' super indexes ('indx' in their headers) */
    foff_t part_pos[MAX_PARTS], part_end[MAX_PARTS];
    int    parts;
    foff_t v_indx, a_indx;
    uint32_t v_indx_size, a_indx_size;
    uint32_t avih_us;               /* microseconds per frame from avih */

    int vstream, vcodec, width, height;
    uint32_t fourcc, v_scale, v_rate;
    double fps;
    int ar_x, ar_y;                 /* display aspect from 'vprp', if any */

    int astream, acodec;
    int a_tag, a_channels, a_srate, a_bits, a_align;
    int a_spb;                      /* ADPCM: samples per block */
    uint32_t a_avgbytes, a_scale, a_rate, a_samplesize;

    clist_t v, a;
    int64_t *a_start;               /* first sample of each audio chunk */

    int mov;                        /* a QuickTime file */
    int bottom_first;               /* interlaced MJPEG: the first field is the bottom one */
    int v_delay;                    /* frames before the first shown (edit list) */
    int32_t *v_disp;                /* MP4 with B-frames, ASF: each sample's frame shown */
    int v_ordered;                  /* ASF: the frames are in display order */
    int asf;                        /* an ASF file */
    uint8_t *v_extra;               /* MPEG-4 stream headers kept apart */
    int v_extra_len;
    int a_pcm;                      /* PCM_BE16, PCM_S8 */
    uint8_t a_extra[32];            /* the bytes after the WAVEFORMATEX (WMA's flags; 18 for WMA Pro) */
    int a_extra_len;
    uint8_t a_cfg[64];              /* AAC: the AudioSpecificConfig */
    int a_cfg_len;
} avi;

static void clist_add(clist_t *l, foff_t pos, uint32_t size, int key)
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
    if (fourcc_in(fcc, "XVID DIVX DX50 FMP4 MP4V M4S2 SEDG MP4S XVIX RMP4 DM4V "
                       "UMP4 SMP4 3IV2 BLZ0 GEOX "))
        return VC_MPEG4;
    /* MS-MPEG4 v3; DIV4..DIV6 are DivX 3 too ("fast motion"), not DivX 5 */
    if (fourcc_in(fcc, "DIV3 MP43 DIV4 DIV5 DIV6 AP41 MPG3 DVX3 COL1 COL0 "))
        return VC_DIVX3;
    if (fourcc_in(fcc, "MP42 MP41 MPG4 DIV2 DIV1 "))
        return VC_MSMPEG4;          /* versions 1 and 2 */
    if (fourcc_in(fcc, "MJPG JPEG AVDJ MJPA DMB1 IJPG AVRN "))
        return VC_MJPEG;
    if (fourcc_in(fcc, "H264 X264 AVC1 DAVC VSSH "))
        return VC_H264;
    if (fourcc_in(fcc, "WMV1 WMV2 WMV3 WVC1 WMVA "))
        return VC_WMV;              /* WMV 7, 8, 9; VC-1 */
    /* MPEG-1/2; 0x10000001 and 2 are what some programs write */
    if (fourcc_in(fcc, "MPG1 MPG2 MPEG PIM1 PIM2 ") || fcc == 0x10000001 || fcc == 0x10000002)
        return VC_MPEG12;
    /* other codecs whose names are known: not tried as MPEG-4 */
    if (fourcc_in(fcc, "CVID DVSD DV25 DV50 DVHD DVSL CDVC IV31 IV32 IV41 IV50 "
                       "MSVC CRAM WHAM MRLE RLE  HFYU FFV1 "
                       "H263 I263 M263 U263 VP30 VP31 VP50 "
                       "VP60 VP61 VP62 VP70 TSCC ZMBV CSCD MSZH ZLIB SVQ1 SVQ3 "
                       "THEO LAGS TM20 ULTI QPEG VCR1 VCR2 AASC FPS1 3IV1 "))
        return VC_OTHER;
    return VC_NONE;
}

static void avi_parse_strl(foff_t end, int sidx)
{
    FILE *f = avi.f;
    uint8_t h[8], b[128];
    int type = 0;

    while (fpos_of(f) + 8 <= end && fread(h, 1, 8, f) == 8) {
        uint32_t id = rd32(h), sz = rd32(h + 4);
        foff_t next = fpos_of(f) + (foff_t)sz + (foff_t)(sz & 1);

        if (id == FCC('i','n','d','x') && type) {   /* OpenDML super index */
            if (type == 1) {
                avi.v_indx = fpos_of(f);
                avi.v_indx_size = sz;
            } else {
                avi.a_indx = fpos_of(f);
                avi.a_indx_size = sz;
            }
        }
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
            /* WMV: the stream's header follows the BITMAPINFOHEADER */
            if (n > 40 && !avi.v_extra && video_codec_of(avi.fourcc) == VC_WMV) {
                avi.v_extra = xrealloc(NULL, n - 40 + 64);
                memcpy(avi.v_extra, b + 40, n - 40);
                memset(avi.v_extra + n - 40, 0, 64);
                avi.v_extra_len = (int)(n - 40);
            }
        } else if (id == FCC('v','p','r','p') && type == 1 && n >= 24) {
            uint32_t ar = rd32(b + 20);     /* dwFrameAspectRatio, e.g. 16:9 */
            avi.ar_x = (int)(ar >> 16);
            avi.ar_y = (int)(ar & 0xffff);
        } else if (id == FCC('s','t','r','f') && type == 2) {
            avi.a_tag = rd16(b);
            /* WAVE_FORMAT_EXTENSIBLE: the format is in its SubFormat GUID */
            if (avi.a_tag == 0xFFFE && n >= 40)
                avi.a_tag = rd16(b + 24);
            avi.a_channels = rd16(b + 2);
            avi.a_srate = (int)rd32(b + 4);
            avi.a_avgbytes = rd32(b + 8);
            avi.a_align = rd16(b + 12);
            avi.a_bits = rd16(b + 14);
            if (n >= 18) {
                int x = rd16(b + 16);
                if (x > (int)n - 18) x = (int)n - 18;
                if (x > (int)sizeof(avi.a_extra)) x = (int)sizeof(avi.a_extra);
                memcpy(avi.a_extra, b + 18, (size_t)x);
                avi.a_extra_len = x;
            }
        }
        if (seek_to(f, next) != 0)
            return;
    }
}

static void avi_parse_hdrl(foff_t end)
{
    FILE *f = avi.f;
    uint8_t h[12];
    int sidx = 0;

    while (fpos_of(f) + 8 <= end && fread(h, 1, 8, f) == 8) {
        uint32_t id = rd32(h), sz = rd32(h + 4);
        foff_t start = fpos_of(f);
        foff_t next = start + (foff_t)sz + (foff_t)(sz & 1);

        if (id == FCC('a','v','i','h')) {
            if (fread(h, 1, 4, f) == 4)
                avi.avih_us = rd32(h);
        } else if (id == FCC('L','I','S','T') && fread(h, 1, 4, f) == 4 &&
                   rd32(h) == FCC('s','t','r','l')) {
            avi_parse_strl(start + (foff_t)sz, sidx++);
        }
        if (seek_to(f, next) != 0)
            return;
    }
}

/* Use the idx1 index. Returns the number of video entries found. */
static int avi_load_idx1(void)
{
    FILE *f = avi.f;
    uint32_t i, n = avi.idx1_size / 16;
    foff_t base = -1;
    uint8_t e[16], id[4];

    if (!avi.idx1_pos || !n)
        return 0;

    /* Offsets are relative to the 'movi' fourcc, or (some muxers) absolute. */
    seek_to(f, avi.idx1_pos);
    for (i = 0; i < n && i < 64 && base < 0; i++) {
        foff_t cand[2];
        int k;
        if (fread(e, 1, 16, f) != 16)
            return 0;
        if (!chunk_kind(rd32(e)))
            continue;
        cand[0] = avi.movi_pos - 4 + (foff_t)rd32(e + 8);
        cand[1] = (foff_t)rd32(e + 8);
        for (k = 0; k < 2 && base < 0; k++) {
            foff_t here = fpos_of(f);
            if (seek_to(f, cand[k]) == 0 && fread(id, 1, 4, f) == 4 &&
                rd32(id) == rd32(e))
                base = k == 0 ? avi.movi_pos - 4 : 0;
            seek_to(f, here);
        }
    }
    if (base < 0)
        return 0;

    seek_to(f, avi.idx1_pos);
    for (i = 0; i < n; i++) {
        uint32_t ck, flags, size;
        foff_t pos;
        int kind;
        if (fread(e, 1, 16, f) != 16)
            break;
        ck = rd32(e);
        flags = rd32(e + 4);
        pos = base + (foff_t)rd32(e + 8) + 8;
        size = rd32(e + 12);
        kind = chunk_kind(ck);
        if (!kind || pos + (foff_t)size > avi.file_size)
            continue;
        if (kind == 1)
            clist_add(&avi.v, pos, size,
                      (flags & AVIIF_KEYFRAME) ? KEY_YES : KEY_NO);
        else
            clist_add(&avi.a, pos, size, KEY_YES);
    }

    return avi.v.n;
}

/* An index without any key frame flag is useless for seeking. */
static void check_keys(void)
{
    int k, any = 0;
    for (k = 0; k < avi.v.n; k++)
        any |= avi.v.c[k].key == KEY_YES;
    if (!any)
        for (k = 0; k < avi.v.n; k++)
            avi.v.c[k].key = KEY_UNKNOWN;
}

/* No (usable) index: walk movi list p (0: the first RIFF part's). */
static int avi_scan_movi(int p)
{
    FILE *f = avi.f;
    foff_t pos = avi.part_pos[p], end = avi.part_end[p];
    uint8_t h[8];

    while (pos + 8 <= end) {
        uint32_t id, sz;
        int kind;
        if (seek_to(f, pos) != 0 || fread(h, 1, 8, f) != 8)
            break;
        id = rd32(h);
        sz = rd32(h + 4);
        if (id == FCC('L','I','S','T')) {   /* 'rec ' list: step inside */
            pos += 12;
            continue;
        }
        if (pos + 8 + (foff_t)sz > avi.file_size)
            return -1;                      /* truncated file */
        kind = chunk_kind(id);
        if (kind == 1)
            clist_add(&avi.v, pos + 8, sz, KEY_UNKNOWN);
        else if (kind == 2)
            clist_add(&avi.a, pos + 8, sz, KEY_YES);
        pos += 8 + (foff_t)sz + (foff_t)(sz & 1);
    }
    return 0;
}

/* OpenDML: the chunks of one stream from its super index ('indx', at pos,
 * size bytes), which lists its standard indexes ('ix##' chunks). 0 if
 * there is no usable index. */
static int avi_load_indx(foff_t pos, uint32_t size, clist_t *l, int video)
{
    FILE *f = avi.f;
    uint8_t h[24], e[16];
    uint32_t i, n;

    if (!pos || size < 24 || seek_to(f, pos) != 0 || fread(h, 1, 24, f) != 24)
        return 0;
    /* wLongsPerEntry 4, bIndexSubType 0, bIndexType 0: an index of indexes */
    if (rd16(h) != 4 || h[2] != 0 || h[3] != 0)
        return 0;
    n = rd32(h + 4);
    if (n > (size - 24) / 16)
        n = (size - 24) / 16;
    for (i = 0; i < n; i++) {
        foff_t ix, base;
        uint32_t k, m;
        uint8_t s[32];
        if (seek_to(f, pos + 24 + (foff_t)i * 16) != 0 || fread(e, 1, 16, f) != 16)
            return 0;
        ix = rd64(e);
        /* the 'ix##' chunk: wLongsPerEntry 2, bIndexType 1 (of chunks) */
        if (seek_to(f, ix) != 0 || fread(s, 1, 32, f) != 32 ||
            rd16(s + 8) != 2 || s[10] != 0 || s[11] != 1)
            return 0;
        m = rd32(s + 12);
        if (rd32(s + 4) < 24)
            return 0;
        if (m > (rd32(s + 4) - 24) / 8)
            m = (rd32(s + 4) - 24) / 8;
        base = rd64(s + 20);
        for (k = 0; k < m; k++) {
            uint32_t off, sz;
            foff_t at;
            if (fread(e, 1, 8, f) != 8)
                return 0;
            off = rd32(e);
            sz = rd32(e + 4);
            at = base + off;                /* the chunk's data */
            if (at + (foff_t)(sz & 0x7fffffff) > avi.file_size)
                continue;                   /* cut off: a truncated file */
            /* bit 31 of the size: not a key frame */
            clist_add(l, at, sz & 0x7fffffff,
                      !video || !(sz & 0x80000000) ? KEY_YES : KEY_NO);
        }
    }
    return l->n;
}

/* Find the chunks of the streams: the OpenDML index of a file with more
 * than one RIFF part, else idx1, else the movi lists themselves. */
static void avi_find_chunks(void)
{
    int p;

    if (avi.parts > 1 && avi_load_indx(avi.v_indx, avi.v_indx_size, &avi.v, 1)) {
        if (avi.astream < 0 || avi_load_indx(avi.a_indx, avi.a_indx_size, &avi.a, 0)) {
            check_keys();
            return;
        }
    }
    avi.v.n = avi.a.n = 0;
    if (avi_load_idx1()) {
        /* idx1 covers the first part only */
        for (p = 1; p < avi.parts; p++)
            if (avi_scan_movi(p) < 0)
                break;
        check_keys();
        return;
    }
    avi.v.n = avi.a.n = 0;
    for (p = 0; p < avi.parts; p++)
        if (avi_scan_movi(p) < 0)
            break;
}

#ifndef NO_MOV
#include "quicktime.c"
#endif
#ifndef NO_ASF
#include "asf.c"
#endif

static void avi_close(void)
{
    if (avi.f)
        fclose(avi.f);
    free(avi.v.c);
    free(avi.a.c);
    free(avi.v.fpos);
    free(avi.v.flen);
    free(avi.a.fpos);
    free(avi.a.flen);
#ifndef NO_ASF
    free(ASF.ds_buf);
    ASF.ds_buf = NULL;
    asf_vfree();
#endif
    free(avi.a_start);
    free(avi.v_extra);
    free(avi.v_disp);
    memset(&avi, 0, sizeof(avi));
}

#ifdef TINYVID_TRACE
/* tests: CRC-32 (as zlib's) of n bytes, to compare with ffmpeg's */
static uint32_t trace_crc(uint32_t crc, const uint8_t *b, size_t n)
{
    static uint32_t tab[256];
    size_t k;
    if (!tab[1]) {
        uint32_t x, c;
        int j;
        for (x = 0; x < 256; x++) {
            for (c = x, j = 0; j < 8; j++)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            tab[x] = c;
        }
    }
    crc ^= 0xFFFFFFFFu;
    for (k = 0; k < n; k++)
        crc = tab[(crc ^ b[k]) & 255] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}
#endif

/* Chunk i of list l into dst (its size bytes): from its place in the
 * file, or (ASF) from its pieces. 0, or -1 if it can't be read. */
static int chunk_read(const clist_t *l, int i, uint8_t *dst)
{
    const chunk_t *c = &l->c[i];
    uint32_t done = 0;
    int f;

    if (!l->fpos)
        return seek_to(avi.f, c->pos) == 0 &&
               fread(dst, 1, c->size, avi.f) == c->size ? 0 : -1;
    for (f = (int)c->pos; done < c->size && f < l->nf; f++) {
        uint32_t n = l->flen[f] < c->size - done ? l->flen[f] : c->size - done;
        if (seek_to(avi.f, l->fpos[f]) != 0 || fread(dst + done, 1, n, avi.f) != n)
            return -1;
        done += n;
    }
    return done == c->size ? 0 : -1;
}

/* The time video chunk i is shown at: from the frames' own times (ASF:
 * frames in display order, with gaps where frames were dropped), else
 * counted (the first after the edit list's delay) */
static double frame_time(int i)
{
    if (avi.v_ordered && avi.v_disp && avi.v.n) {
        if (i >= avi.v.n)
            return (avi.v_disp[avi.v.n - 1] + 1 + (i - avi.v.n)) / avi.fps;
        return avi.v_disp[i < 0 ? 0 : i] / avi.fps;
    }
    return (i - avi.v_delay) / avi.fps;
}

/* The video chunk shown at time t (the last one starting at or before;
 * before the first one, a number below 0, as counting gives) */
static int frame_at(double t)
{
    if (avi.v_ordered && avi.v_disp && avi.v.n) {
        double f = t * avi.fps + 1e-6;
        int lo = 0, hi = avi.v.n - 1;
        if (f < avi.v_disp[0])
            return (int)(f < 0 ? f - 1 : f) - avi.v_disp[0] - 1;
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            if (avi.v_disp[mid] <= f) lo = mid;
            else hi = mid - 1;
        }
        return lo;
    }
    return (int)(t * avi.fps + 1e-6) + avi.v_delay;
}

static int avi_setup(const char *path);

/* NO_AVI (mp4play, wmvplay): the AVI reading below is left out by the
 * compiler */
#ifdef NO_AVI
#define AVI_FILES 0
#else
#define AVI_FILES 1
#endif

/* What files this player plays, for its message on others */
#if !defined(NO_AVI) && !defined(NO_MOV) && !defined(NO_ASF)
#define FILES_PLAYED "an AVI, MP4, QuickTime or ASF"
#elif !defined(NO_AVI)
#define FILES_PLAYED "an AVI"
#elif !defined(NO_MOV)
#define FILES_PLAYED "an MP4 or QuickTime"
#else
#define FILES_PLAYED "an ASF (WMV)"
#endif

/* An MP4 / QuickTime file's start: one of its top-level atoms */
static int mp4_head(const uint8_t *h)
{
    static const char t[] = "ftypmoovmdatwidefreeskippnotPICTjunkuuid";
    int i;
    for (i = 0; t[i]; i += 4)
        if (!memcmp(h + 4, t + i, 4))
            return 1;
    return 0;
}

/* Or any other start shaped like QuickTime atoms: is there a 'moov' among
 * the first top-level atoms? (Older QuickTime files begin with what their
 * writer liked.) */
static int qt_walk(FILE *f, const uint8_t *h)
{
    uint8_t a[16];
    foff_t at = 0;
    int i, k;

    memcpy(a, h, 16);
    for (k = 0; k < 32; k++) {
        uint64_t size = be32(a);
        for (i = 4; i < 8; i++)
            if (a[i] < 0x20 || a[i] > 0x7e)
                return 0;
        if (!memcmp(a + 4, "moov", 4))
            return 1;
        if (size == 1)
            size = ((uint64_t)be32(a + 8) << 32) | be32(a + 12);
        if (size < 8 || at + (foff_t)size + 8 > avi.file_size)
            return 0;
        at += (foff_t)size;
        if (seek_to(f, at) != 0 || fread(a, 1, 16, f) < 8)
            return 0;
    }
    return 0;
}

/* An ASF file's start: its header object's GUID */
static int asf_head(const uint8_t *h)
{
    static const uint8_t g[16] = { 0x30,0x26,0xB2,0x75,0x8E,0x66,0xCF,0x11,
                                   0xA6,0xD9,0x00,0xAA,0x00,0x62,0xCE,0x6C };
    return !memcmp(h, g, 16);
}

static int avi_open(const char *path)
{
    FILE *f;
    uint8_t h[16];
    foff_t riff_end, at;

    avi_close();
    avi.vstream = avi.astream = -1;

    f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return -1;
    }
    avi.f = f;
    fseeko(f, 0, SEEK_END);
    avi.file_size = fpos_of(f);
    seek_to(f, 0);

    memset(h, 0, sizeof(h));
    if (fread(h, 1, 16, f) < 12 || rd32(h) != FCC('R','I','F','F') ||
        rd32(h + 8) != FCC('A','V','I',' ')) {
        if (mp4_head(h) || qt_walk(f, h)) {
#ifndef NO_MOV
            return qt_open(path) < 0 ? -1 : avi_setup(path);
#else
            fprintf(stderr, "%s: an MP4 or QuickTime file: mp4play plays it\n", path);
            return -1;
#endif
        }
        if (asf_head(h)) {
#ifndef NO_ASF
            return asf_open(path) < 0 ? -1 : avi_setup(path);
#else
            fprintf(stderr, "%s: an ASF (WMV) file: wmvplay plays it\n", path);
            return -1;
#endif
        }
        fprintf(stderr, "%s: not " FILES_PLAYED " file\n", path);
        return -1;
    }
    if (!AVI_FILES) {
        fprintf(stderr, "%s: an AVI file: aviplay plays it\n", path);
        return -1;
    }
    riff_end = 8 + (foff_t)rd32(h + 4);
    if (riff_end > avi.file_size || riff_end < 12 + 8)
        riff_end = avi.file_size;   /* (0: a recording never finished) */
    seek_to(f, 12);                 /* the chunks: after 'RIFF' size 'AVI ' */

    for (;;) {
        while (fpos_of(f) + 8 <= riff_end && fread(h, 1, 8, f) == 8) {
            uint32_t id = rd32(h), sz = rd32(h + 4);
            foff_t start = fpos_of(f);
            foff_t next = start + (foff_t)sz + (foff_t)(sz & 1);

            if (id == FCC('L','I','S','T') && fread(h + 8, 1, 4, f) == 4) {
                uint32_t type = rd32(h + 8);
                if (type == FCC('h','d','r','l') && !avi.parts)
                    avi_parse_hdrl(start + (foff_t)sz);
                else if (type == FCC('m','o','v','i') && avi.parts < MAX_PARTS) {
                    foff_t end = start + (foff_t)sz;
                    avi.part_pos[avi.parts] = start + 4;
                    avi.part_end[avi.parts++] = end < riff_end ? end : riff_end;
                }
            } else if (id == FCC('i','d','x','1') && avi.parts == 1) {
                avi.idx1_pos = start;
                avi.idx1_size = sz;
            }
            if (seek_to(f, next) != 0)
                break;
        }
        /* OpenDML: more RIFF parts ('AVIX') follow, each with a movi list */
        at = riff_end + (riff_end & 1);
        if (!avi.parts || seek_to(f, at) != 0 || fread(h, 1, 12, f) != 12 ||
            rd32(h) != FCC('R','I','F','F') || rd32(h + 8) != FCC('A','V','I','X'))
            break;
        riff_end = at + 8 + (foff_t)rd32(h + 4);
        if (riff_end > avi.file_size)
            riff_end = avi.file_size;
    }
    if (avi.parts) {
        avi.movi_pos = avi.part_pos[0];
        avi.movi_end = avi.part_end[0];
    }

    if (avi.vstream < 0 || !avi.movi_pos || avi.width <= 0 || avi.height <= 0) {
        fprintf(stderr, "%s: no video stream found%s\n", path,
                avi.vstream < 0 && avi.astream >= 0 ? ", sound only" : "");
        return -1;
    }
    return avi_setup(path);
}

/* After the container (AVI or QuickTime): the codecs, the chunks */
static int avi_setup(const char *path)
{
    avi.vcodec = video_codec_of(avi.fourcc);
    if (avi.vcodec == VC_MPEG12) {
        if ((avi.fourcc >> 8) == 0x100000)
            avi.fourcc = 'M' | 'P' << 8 | 'G' << 16 |
                         ((avi.fourcc & 0xff) == 1 ? '1' : '2') << 24;
#ifdef WITH_MPEG12
        if (avi.mov || avi.asf)     /* in AVI files only */
#endif
            avi.vcodec = VC_OTHER;
    }
#ifndef WITH_VC1
    if (avi.vcodec == VC_MSMPEG4 || avi.vcodec == VC_WMV) {
        fprintf(stderr, avi.asf ? "%s: %s video (%.4s) was not compiled in (make VC1=1)\n"
                                : "%s: %s video (%.4s) was not compiled in (make AVI_VC1=1)\n",
                path, avi.vcodec == VC_WMV ? "Windows Media" : "MS-MPEG4 v1/v2",
                (const char *)&avi.fourcc);
        return -1;
    }
#ifndef WITH_DIVX3
    if (avi.vcodec == VC_DIVX3) {
        fprintf(stderr, "%s: DivX 3 support was not compiled in (make DIVX3=1)\n", path);
        return -1;
    }
#endif
#endif
#ifndef WITH_H264
#if !defined(NO_AVI) && !defined(TINYVID_MULTI)
#define MOV_H264 "AVI_H264=1"           /* aviplay with AVI_MOV=1 */
#else
#define MOV_H264 "H264=1"
#endif
#if defined(WITH_AAC) && !defined(NO_MOV)
    /* built without H.264 (H264=0): MP4 films play their sound with a
     * black picture */
    if (avi.vcodec == VC_H264 && avi.mov)
        fprintf(stderr, "%s: H.264 video (%.4s) was not compiled in (make " MOV_H264 "); "
                "sound only\n", path, (const char *)&avi.fourcc);
    else
#endif
    if (avi.vcodec == VC_H264) {
        fprintf(stderr, avi.mov ? "%s: H.264 video (%.4s) was not compiled in (make " MOV_H264 ")\n"
                                : "%s: H.264 video (%.4s) was not compiled in (make AVI_H264=1)\n",
                path, (const char *)&avi.fourcc);
        return -1;
    }
#endif
    if (avi.vcodec == VC_OTHER || (avi.vcodec == VC_NONE && (avi.mov || avi.asf))) {
        fprintf(stderr, "%s: video codec '%.4s' is not supported\n",
                path, (const char *)&avi.fourcc);
        return -1;
    }
#ifndef WITH_MJPEG
    if (avi.vcodec == VC_MJPEG) {
        fprintf(stderr, "%s: Motion-JPEG support was not compiled in (make MJPEG=1)\n", path);
        return -1;
    }
#endif
#ifndef NO_MOV
    if (avi.mov)
        qt_report(path);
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
        int ch = avi.a_channels, al = avi.a_align;
        if (avi.a_tag == 0x0001 && (avi.a_bits == 8 || avi.a_bits == 16) &&
            ch > 0 && al >= ch * avi.a_bits / 8)
            avi.acodec = AC_PCM;
        else if ((avi.a_tag == 0x0006 || avi.a_tag == 0x0007) && ch > 0 && al >= ch)
            avi.acodec = AC_LAW;            /* A-law, u-law */
        else if (avi.a_tag == 0x0055)
            avi.acodec = AC_MPA;
#ifdef WITH_MP2
        else if (avi.a_tag == 0x0050)
            avi.acodec = AC_MPA;
#endif
#ifndef NO_AC3
        else if (avi.a_tag == 0x2000)
            avi.acodec = AC_AC3;
#endif
        /* ADPCM: blocks of a_align bytes, a header per channel, then
         * 4 bits a sample */
        else if (avi.a_tag == 0x0011 && avi.a_bits == 4 && ch > 0 && ch <= 8 &&
                 al > 4 * ch && al % (4 * ch) == 0 && al <= 16384) {
            avi.acodec = AC_IMA;
            avi.a_spb = (al - 4 * ch) * 2 / ch + 1;
        } else if (avi.a_tag == 0x0002 && avi.a_bits == 4 && (ch == 1 || ch == 2) &&
                   al > 7 * ch && al <= 16384) {
            avi.acodec = AC_MSADPCM;
            avi.a_spb = (al - 7 * ch) * 2 / ch + 2;
        } else if (avi.a_tag == TAG_IMA4 && (ch == 1 || ch == 2) && al == 34 * ch) {
            avi.acodec = AC_IMA4;       /* 64 samples in 34 bytes a channel */
            avi.a_spb = 64;
        }
#ifdef WITH_AAC
        else if (avi.a_tag == TAG_AAC && (avi.a_cfg_len || avi.a_extra_len)) {
            if (!avi.a_cfg_len) {       /* AVI: the config after the WAVEFORMATEX */
                memcpy(avi.a_cfg, avi.a_extra, (size_t)avi.a_extra_len);
                avi.a_cfg_len = avi.a_extra_len;
            }
            avi.acodec = AC_AAC;        /* access units, one a chunk */
        }
#endif
#ifdef WITH_WMA
        else if ((avi.a_tag == 0x0160 || avi.a_tag == 0x0161) && (ch == 1 || ch == 2) &&
                 al > 0 && al <= 16384 && avi.a_avgbytes)
            avi.acodec = AC_WMA;        /* packets of a_align bytes */
#endif
#ifdef WITH_WMAPRO
        else if (avi.a_tag == 0x0162 && ch >= 1 && ch <= 8 && al > 0 && al <= 65536 &&
                 avi.a_avgbytes && avi.a_extra_len >= 18)
            avi.acodec = AC_WMA;        /* WMA Pro: the same (A.wmapro) */
#endif
        if (avi.acodec == AC_NONE || avi.a_srate <= 0) {
            fprintf(stderr, "%s: audio format 0x%04x not supported, playing without sound\n",
                    path, avi.a_tag);
            avi.acodec = AC_NONE;
            avi.astream = -1;
        }
    }

    if (AVI_FILES && !avi.mov && !avi.asf)
        avi_find_chunks();
    else if (avi.astream < 0)
        avi.a.n = 0;                    /* sound not played */
    if (!avi.v.n) {
        fprintf(stderr, "%s: no video frames\n", path);
        return -1;
    }

    /* Start time (in samples) of every audio chunk, for seeking
     * (QuickTime: from its tables already). */
    if (avi.a.n && !avi.a_start) {
        int k;
        int64_t bytes = 0;
        int vbr = (avi.acodec == AC_MPA || avi.acodec == AC_AC3 || avi.acodec == AC_AAC) &&
                  avi.a_samplesize == 0 && avi.a_scale && avi.a_rate;
        avi.a_start = xrealloc(NULL, (size_t)avi.a.n * sizeof(int64_t));
        for (k = 0; k < avi.a.n; k++) {
            if (avi.acodec == AC_PCM || avi.acodec == AC_LAW)
                avi.a_start[k] = bytes / avi.a_align;
            else if (avi.a_spb)             /* ADPCM: the first whole block */
                avi.a_start[k] = (bytes + avi.a_align - 1) / avi.a_align * avi.a_spb;
            else if (avi.acodec == AC_WMA)  /* the first whole packet; constant rate */
                avi.a_start[k] = (int64_t)((double)((bytes + avi.a_align - 1) / avi.a_align *
                                 avi.a_align) * avi.a_srate / avi.a_avgbytes + 0.5);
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
    void    *ffv;                   /* ffv_dec: FFmpeg's decoder */
    int      par_n, par_d;          /* FFmpeg: the pixel aspect shown */
    long long held;                 /* MPEG-4: 1 + the sample whose picture was
                                       shown before the decoder gave it out */
#ifdef WITH_MPEG12
    m12_dec *m12;                   /* MPEG-1/2 */
    int      need_key;              /* after a jump: show nothing before an I picture */
#endif
    double   pic_pts;               /* FFmpeg, MPEG-1/2: the time of the picture decoded */
    int      late;                  /* this frame won't be shown: no picture */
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

#ifdef WITH_MJPEG
/* Where the JPEG after the one at bs starts (interlaced Motion-JPEG: one
 * JPEG a field), or -1: past the first one's headers and its compressed
 * data (where 0xFF is followed only by 0 or a restart marker), then its
 * end marker, then any padding. */
static int mjpeg_next(const uint8_t *bs, int len)
{
    int i = 2;

    while (i + 4 <= len && bs[i] == 0xFF) {     /* segments up to SOS */
        int m = bs[i + 1], l = bs[i + 2] << 8 | bs[i + 3];
        i += 2 + l;
        if (m == 0xDA)
            break;
    }
    for (; i + 1 < len; i++)
        if (bs[i] == 0xFF && bs[i + 1] != 0 && (bs[i + 1] < 0xD0 || bs[i + 1] > 0xD7))
            break;
    if (i + 1 >= len || bs[i + 1] != 0xD9)
        return -1;
    for (i += 2; i + 3 <= len; i++)
        if (bs[i] == 0xFF && bs[i + 1] == 0xD8 && bs[i + 2] == 0xFF)
            return i;
    return -1;
}

/* The JPEG standard's Huffman tables (ITU T.81 Annex K.3), as DHT
 * segments: Motion-JPEG in AVI ("AVI1") leaves them out of its frames. */
static const uint8_t mjpeg_std_dht[420] = {
    0xff, 0xc4, 0x01, 0xa2, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02,
    0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x01, 0x00, 0x03,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
    0x0a, 0x0b, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05,
    0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04,
    0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22,
    0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15,
    0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17,
    0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36,
    0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a,
    0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66,
    0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
    0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95,
    0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8,
    0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2,
    0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5,
    0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7,
    0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9,
    0xfa, 0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05,
    0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04,
    0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
    0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33,
    0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25,
    0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
    0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a,
    0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66,
    0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
    0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94,
    0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
    0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
    0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4,
    0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7,
    0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};

/* A JPEG to RGB; one without Huffman tables before its scan gets the
 * standard ones */
static uint8_t *mjpeg_load(const uint8_t *bs, int len, int *w, int *h)
{
    int i = 2, n;
    uint8_t *tmp, *rgb;

    while (i + 4 <= len && bs[i] == 0xFF) {
        int m = bs[i + 1];
        if (m == 0xC4)
            break;                  /* it has tables */
        if (m == 0xDA) {            /* the scan, and no tables: add them */
            tmp = xrealloc(NULL, (size_t)len + sizeof(mjpeg_std_dht));
            memcpy(tmp, bs, 2);
            memcpy(tmp + 2, mjpeg_std_dht, sizeof(mjpeg_std_dht));
            memcpy(tmp + 2 + sizeof(mjpeg_std_dht), bs + 2, (size_t)len - 2);
            rgb = stbi_load_from_memory(tmp, len + (int)sizeof(mjpeg_std_dht), w, h, &n, 3);
            free(tmp);
            return rgb;
        }
        i += 2 + (bs[i + 2] << 8 | bs[i + 3]);
    }
    return stbi_load_from_memory(bs, len, w, h, &n, 3);
}

static int mjpeg_decode(const uint8_t *bs, int len)
{
    int w, h, x, y, w2 = 0, h2 = 0, H, at;
    uint8_t *rgb = mjpeg_load(bs, len, &w, &h), *rgb2 = NULL;

    if (!rgb)
        return 0;
    /* Half the height the file gives: fields, the second in the next
     * JPEG (MJPEG-A, capture cards; Avid's have a few lines more). They
     * are woven together, or the one there is line-doubled. */
    H = h;
    if (h * 2 >= avi.height - 2 && h * 2 <= avi.height + 32 && avi.height > h) {
        H = avi.height;
        if ((at = mjpeg_next(bs, len)) > 0) {
            rgb2 = mjpeg_load(bs + at, len - at, &w2, &h2);
            if (rgb2 && (w2 != w || h2 != h)) {
                stbi_image_free(rgb2);
                rgb2 = NULL;
            }
        }
    }
    if (w != VI.width || H != VI.height)
        vid_set_size(w, H);
    if (!VF.buf) {
        stbi_image_free(rgb);
        stbi_image_free(rgb2);
        return 0;
    }
    for (y = 0; y < H; y++) {
        const uint8_t *s;
        uint8_t *d = VF.buf + (size_t)y * VF.stride;
        if (H == h) {
            s = rgb + (size_t)y * w * 3;
        } else {
            int odd = (y & 1) ^ avi.bottom_first, r = y / 2 < h ? y / 2 : h - 1;
            s = (odd && rgb2 ? rgb2 : rgb) + (size_t)r * w * 3;
        }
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
    stbi_image_free(rgb2);
    return 1;
}
#endif

#include "ffvdec.h"

/* FFmpeg's decoders, named here so that only those of this player are
 * linked in (the structs are AVCodec: their insides are not used here) */
extern struct AVCodec mpeg4_decoder;
#if defined(WITH_DIVX3) || defined(WITH_VC1)
#define WITH_MSMPEG4V3
extern struct AVCodec msmpeg4v3_decoder;
#endif
#ifdef WITH_H264
extern struct AVCodec h264_decoder;
#endif
#ifdef WITH_VC1
extern struct AVCodec wmv1_decoder, wmv2_decoder, ff_wmv3_decoder, ff_vc1_decoder,
                      msmpeg4v1_decoder, msmpeg4v2_decoder;
#endif

/* Is the video codec decoded by FFmpeg (ffvdec.c)? */
static int vc_ffv(void)
{
    if (avi.vcodec == VC_MPEG4)
        return 1;
#ifdef WITH_MSMPEG4V3
    if (avi.vcodec == VC_DIVX3)
        return 1;
#endif
#ifdef WITH_H264
    if (avi.vcodec == VC_H264)
        return 1;
#endif
#ifdef WITH_VC1
    if (avi.vcodec == VC_WMV || avi.vcodec == VC_MSMPEG4)
        return 1;
#endif
    return 0;
}

/* The decoder for the stream. H.264: MP4 gives the 'avcC' record, AVI
 * none (the parameter sets are in the frames); the pictures come out the
 * file's reordering delay late, as its edit list says (or later, if the
 * stream says it needs more). WMV: its header from after the
 * BITMAPINFOHEADER; B-frames make the decoder a picture late. MPEG-4:
 * MP4 gives the stream headers (VOL) apart, AVI has them in the frames;
 * B-frames make it a picture late too (also "packed" ones, two frames in
 * a chunk and then a placeholder: the decoder sorts them out). */
static int ffv_open(void)
{
    const void *codec = NULL;
    const char *name = "MPEG-4";

    if (avi.vcodec == VC_MPEG4)
        codec = &mpeg4_decoder;
#ifdef WITH_MSMPEG4V3
    if (avi.vcodec == VC_DIVX3) {
        name = "DivX 3";
        codec = &msmpeg4v3_decoder;
    }
#endif
#ifdef WITH_H264
    if (avi.vcodec == VC_H264) {
        name = "H.264";
        codec = &h264_decoder;
    }
#endif
#ifdef WITH_VC1
    if (avi.vcodec == VC_WMV) {
        name = "Windows Media video";
        codec = fourcc_in(avi.fourcc, "WMV1 ") ? (const void *)&wmv1_decoder :
                fourcc_in(avi.fourcc, "WMV2 ") ? (const void *)&wmv2_decoder :
                fourcc_in(avi.fourcc, "WMV3 ") ? (const void *)&ff_wmv3_decoder :
                                                 (const void *)&ff_vc1_decoder;
    } else if (avi.vcodec == VC_MSMPEG4) {
        name = "MS-MPEG4";
        codec = fourcc_in(avi.fourcc, "MP42 DIV2 ") ? (const void *)&msmpeg4v2_decoder :
                                                      (const void *)&msmpeg4v1_decoder;
    }
#endif
    if (!codec || !(V.ffv = ffv_create(codec, avi.fourcc, avi.width, avi.height,
                                       avi.v_extra, avi.v_extra_len, avi.v_delay))) {
        msg("cannot start the %s decoder\n", name);
        return -1;
    }
    return 0;
}

/* The stream's pixel aspect: the display aspect */
static void ffv_aspect(int w, int h)
{
    int n, d;

    ffv_par(V.ffv, &n, &d);
    if (n == V.par_n && d == V.par_d)
        return;
    V.par_n = n;
    V.par_d = d;
    if (n != d)
        vid_set_aspect((double)w * n / ((double)h * d));
    else
        vid_set_aspect(avi_aspect());
}

/* Chunk i (or past the last chunk: the delayed pictures). A picture
 * comes out as many samples late as the stream reorders, tagged with its
 * own sample: its time is that sample's frame on the screen (MP4 with
 * B-frames: from the composition offsets), so a sample that gives no
 * picture (damaged) shifts none of the later ones. ASF's times are the
 * decoding order's, and a picture is shown as much later as the stream
 * reorders: at the time of the sample whose decoding gives it out. */
static int ffv_frame(int i, const uint8_t *bs, int len)
{
    ffv_pic p;
    int n;
    long f;

    if (V.discont) {
        ffv_reset(V.ffv);
        V.discont = 0;
    }
    /* Every sample is decoded in full, also when behind: a picture
     * decoded now may be shown later (B-frames), and the player may show
     * a picture it was late for. But MPEG-4's B-frames: nothing refers to
     * them and they come out at once, so late ones are not decoded. */
    ffv_skip_b(V.ffv, V.late && avi.vcodec == VC_MPEG4);
    if ((!len && i < avi.v.n) ||
        !ffv_decode(V.ffv, i < avi.v.n ? bs : NULL, i < avi.v.n ? len : 0, i, &p)) {
        /* MPEG-4: at a dropped frame (an empty chunk, or a frame that says
         * "not coded") show the picture a decoder of B-frames holds back:
         * the next frame may be long in coming */
        if (avi.vcodec != VC_MPEG4 || i >= avi.v.n || len >= 20 ||
            !ffv_held(V.ffv, &p) || p.tag + 1 == V.held)
            return 0;
        V.held = p.tag + 1;
    }
    if ((n = ffv_delay(V.ffv)) > avi.v_delay)
        avi.v_delay = n;
    if (avi.v_ordered) {
        V.pic_pts = frame_time(i);
        f = (long)(V.pic_pts * avi.fps + 0.5);
    } else if (avi.v_disp && p.tag >= 0 && p.tag < avi.v.n) {
        f = avi.v_disp[p.tag];
        V.pic_pts = f / avi.fps;
    } else {                        /* without offsets: as many samples late */
        f = i - avi.v_delay;
        V.pic_pts = f / avi.fps;
    }
    if (!VF.buf || V.pic_pts < VF.skip_before)
        return 0;
    if (p.width != VI.width || p.height != VI.height)
        vid_set_size(p.width, p.height);
    ffv_aspect(p.width, p.height);
    VF.interlaced = p.interlaced;
    ffv_to_rgb(&p, VF.buf, VF.stride, VF.format);
#ifdef TINYVID_TRACE
    {   /* tests: which picture is shown as which frame (its luma's CRC-32) */
        uint32_t crc = 0;
        int y;
        for (y = 0; y < p.height; y++)
            crc = trace_crc(crc, p.y + (size_t)y * p.ystride, (size_t)p.width);
        fprintf(stderr, "TRACE h264 frame %ld luma %08x pts %.3f\n", f, (unsigned)crc, V.pic_pts);
    }
#endif
    return 1;
}

#ifdef WITH_MPEG12
/* The type of chunk i's picture, or 0: from its picture header */
static int mpeg12_type(int i)
{
    const chunk_t *c = &avi.v.c[i];
    uint8_t b[1024];
    size_t n = c->size < sizeof(b) ? c->size : sizeof(b), j;

    if (n < 6 || seek_to(avi.f, c->pos) != 0 || fread(b, 1, n, avi.f) != n)
        return 0;
    for (j = 0; j + 5 < n; j++)
        if (b[j] == 0 && b[j + 1] == 0 && b[j + 2] == 1 && b[j + 3] == 0)
            return (b[j + 5] >> 3) & 7;
    return 0;
}

/* MPEG-1/2, a picture a chunk, in decoding order. mpeg12dec.c holds an I or
 * P picture back until it knows that no B picture goes before it, and takes a
 * picture as complete when something else follows. So each chunk is given an
 * end of its own: a GOP start code, or, if the file has no B pictures, a
 * sequence end code, at which the picture comes out at once. Then a chunk
 * gives one picture: its own, or with B pictures the one that is shown a
 * frame before it. */
static void mpeg12_sequence(void)
{
    const m12_seq *s = m12_sequence(V.m12);

    if (s->width != VI.width || s->height != VI.height)
        vid_set_size(s->width, s->height);
    if (s->par_num != s->par_den)
        vid_set_aspect((double)s->width * s->par_num / ((double)s->height * s->par_den));
    else
        vid_set_aspect(avi_aspect());
}

static int mpeg12_frame(int i, uint8_t *bs, int len)
{
    int shown = 0;

    if (V.discont) {
        m12_reset(V.m12, 1);
        V.discont = 0;
        V.need_key = 1;
    }
    if (i >= avi.v.n) {
        m12_flush(V.m12);
    } else {
        static const uint8_t end[8] = { 0, 0, 1, 0xB7, 0, 0, 1, 0xB7 };
        if (mpeg12_type(i) == M12_B)
            avi.v_delay = 1;
        memcpy(bs + len, end, 8);   /* (V.buf has room) */
        if (avi.v_delay)
            bs[len + 3] = bs[len + 7] = 0xB8;
        m12_feed(V.m12, bs, len + 8, i);
    }
    for (;;) {
        const m12_frame *p;
        long f = i - avi.v_delay;

        switch (m12_next(V.m12)) {
        case M12_SEQUENCE:
            mpeg12_sequence();
            break;
        case M12_PICTURE:           /* late: nothing refers to a B picture */
            if (V.late && m12_type(V.m12) == M12_B)
                m12_skip(V.m12);
            break;
        case M12_FRAME:
            p = m12_frame_get(V.m12);
            if (V.need_key && p->type != M12_I)
                break;              /* after a jump: B pictures without their past */
            V.need_key = 0;
            V.pic_pts = f / avi.fps;
            if (!VF.buf || p->skipped || V.pic_pts < VF.skip_before)
                break;
            VF.interlaced = p->interlaced;
            m12_to_rgb(V.m12, p, VF.buf, VF.stride,
                       VF.format == PIX_BGRA32 ? M12_BGRA32 :
                       VF.format == PIX_RGB565 ? M12_RGB565 : M12_RGB555);
            shown = 1;
#ifdef TINYVID_TRACE
            {
                uint32_t crc = 0;
                int y;
                for (y = 0; y < VI.height; y++)
                    crc = trace_crc(crc, p->plane[0] + (size_t)y * p->stride[0], (size_t)VI.width);
                fprintf(stderr, "TRACE h264 frame %ld luma %08x pts %.3f\n", f, (unsigned)crc, V.pic_pts);
            }
#endif
            break;
        default:                    /* M12_MORE, M12_END, M12_ERROR */
            return shown;
        }
    }
}

/* When the file is opened: the size and shape from the sequence header, and
 * whether there are B pictures */
static int mpeg12_open(void)
{
    int i, seen = 0;

    V.m12 = m12_create();
    if (!V.m12)
        return -1;
    for (i = 0; i < avi.v.n; i++)   /* the index of such files is often wrong */
        avi.v.c[i].key = KEY_UNKNOWN;
    for (i = 0; i < avi.v.n && seen < 50 && i < 500; i++) {
        int type = mpeg12_type(i);
        seen += type != 0;
        if (type == M12_B) {
            avi.v_delay = 1;
            break;
        }
    }
    for (i = 0; i < avi.v.n && i < 25 && !m12_sequence(V.m12)->width; i++)
        if (avi.v.c[i].size && chunk_read(&avi.v, i, V.buf) == 0)
            mpeg12_frame(i, V.buf, (int)avi.v.c[i].size);
    if (m12_sequence(V.m12)->width && !m12_sequence(V.m12)->decodable) {
        msg("this kind of MPEG video is not supported\n");
        return -1;
    }
    V.discont = 1;
    return 0;
}

/* Is frame f there after a jump to the key chunk k? The B pictures that
 * follow k in the file are shown before it, and need what is before k. */
static int mpeg12_reaches(int k, int f)
{
    int j = k + 1;
    while (j < avi.v.n && j <= f + 1 && mpeg12_type(j) == M12_B)
        j++;
    return j - 1 <= f;
}
#endif

/* Do pictures come out later than their chunks? */
static int vc_delayed(void)
{
#ifdef WITH_MPEG12
    if (avi.vcodec == VC_MPEG12)
        return 1;
#endif
    return vc_ffv();
}

/* Decode video chunk i into VF. Returns 1 if it holds a new picture.
 * Before the picture buffers exist, only the stream headers are read. */
static int video_decode(int i)
{
    const chunk_t *c;

#ifdef WITH_MPEG12
    if (avi.vcodec == VC_MPEG12 && i >= avi.v.n)
        return mpeg12_frame(i, NULL, 0);
#endif
    if (vc_ffv() && i >= avi.v.n)
        return ffv_frame(i, NULL, 0);
    c = &avi.v.c[i];
    if (!c->size)                   /* dropped frame: repeat the last one */
        return avi.vcodec == VC_MPEG4 ? ffv_frame(i, NULL, 0) : 0;
#ifndef WITH_H264
    if (avi.vcodec == VC_H264) {    /* no decoder here: a black picture */
        if (!VF.buf || V.late)
            return 0;
        memset(VF.buf, 0, (size_t)VF.stride * VI.height);
        return 1;
    }
#endif
    if (chunk_read(&avi.v, i, V.buf) < 0)
        return 0;
    memset(V.buf + c->size, 0, 64);
#ifdef TINYVID_TRACE
    if (avi.asf)                    /* tests: each frame as put together */
        fprintf(stderr, "TRACE chunk %d size %u crc %08x\n", i, c->size,
                (unsigned)trace_crc(0, V.buf, c->size));
#endif

#ifdef WITH_MJPEG
    if (avi.vcodec == VC_MJPEG)
        return V.late ? 0 : mjpeg_decode(V.buf, (int)c->size);
#endif
#ifdef WITH_MPEG12
    if (avi.vcodec == VC_MPEG12)
        return mpeg12_frame(i, V.buf, (int)c->size);
#endif
    if (vc_ffv())
        return ffv_frame(i, V.buf, (int)c->size);
    return 0;
}

/* MPEG-4: read the stream headers (VOL) when the file is opened, from the
 * first frame if the file has them only there: the real picture size, the
 * pixel aspect, and whether pictures come a frame late. (Playing starts
 * with a jump, which makes the decoder forget the picture.) */
static void mpeg4_headers(void)
{
    ffv_pic p;
    int i, w, h;

    for (i = 0; i < avi.v.n && i < 25 && !avi.v.c[i].size; i++)
        ;                           /* (dropped frames at the start) */
    if (i == avi.v.n || i == 25 || chunk_read(&avi.v, i, V.buf) < 0)
        return;
    ffv_decode(V.ffv, V.buf, (int)avi.v.c[i].size, i, &p);
    ffv_size(V.ffv, &w, &h);
    if (w > 0 && h > 0) {
        if (w != VI.width || h != VI.height)
            vid_set_size(w, h);
        ffv_aspect(w, h);
    }
    if (ffv_delay(V.ffv) > avi.v_delay)
        avi.v_delay = ffv_delay(V.ffv);
    V.discont = 1;
}

static int video_open(void)
{
    V.buf = xrealloc(NULL, (size_t)avi.v.max + 64);
#ifdef WITH_MPEG12
    if (avi.vcodec == VC_MPEG12)
        return mpeg12_open();
#endif
    if (!vc_ffv())
        return 0;
    if (ffv_open() < 0)
        return -1;
    if (avi.vcodec == VC_MPEG4)
        mpeg4_headers();
    return 0;
}

static void video_close(void)
{
    ffv_destroy(V.ffv);
#ifdef WITH_MPEG12
    m12_destroy(V.m12);
#endif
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
#ifdef WITH_MPEG12
        else if (avi.vcodec == VC_MPEG12)
            c->key = mpeg12_type(i) == M12_I ? KEY_YES : KEY_NO;
#endif
        else if (avi.vcodec == VC_DIVX3)    /* picture type 0: I-frame */
            c->key = c->size && seek_to(avi.f, c->pos) == 0 &&
                     fread(b, 1, 1, avi.f) == 1 && (b[0] >> 6) == 0 ? KEY_YES : KEY_NO;
        else if (c->size > 32 &&   /* not a placeholder / not-coded VOP */
                 seek_to(avi.f, c->pos) == 0 &&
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
    int f = frame_at(t), cur = frame_at(from), k;

    if (f >= avi.v.n) f = avi.v.n - 1;
    if (f < 0) f = 0;
    k = f;
    while (k > 0 && !video_is_key(k))
        k--;
#ifdef WITH_MPEG12
    if (avi.vcodec == VC_MPEG12 && k > 0 && avi.v_delay && !mpeg12_reaches(k, f))
        do
            k--;
        while (k > 0 && !video_is_key(k));
#endif
    V.next = k;
    V.discont = 1;
    /* Jumping forward must not land before where we are. */
    if (t > from && f <= cur) {
        int j;
        for (j = cur + 1; j < avi.v.n; j++)
            if (video_is_key(j)) {
                V.next = j;
                return frame_time(j);
            }
    }
    return frame_time(f);
}

static int avi_video(double *pts)
{
    double t;
    int r, end = avi.v.n;

    if (vc_delayed())               /* then the pictures the decoder holds */
        end += avi.v_delay;
    if (V.next >= end)
        return -1;
    t = frame_time(V.next);
    if (t < VF.skip_before) {
        /* Behind: if there is a key frame up to skip_before, go on from
         * there; the frames before it would not be shown. Motion-JPEG
         * (every frame a key frame) then decodes no late frame. */
        int k = frame_at(VF.skip_before);
        if (k >= avi.v.n)
            k = avi.v.n - 1;
        for (; k > V.next; k--)
            if (video_is_key(k)) {
                V.next = k;
                V.discont = 1;
                t = frame_time(k);
                break;
            }
    }
    *pts = t;
    V.late = t < VF.skip_before;
    r = video_decode(V.next++);
    V.late = 0;
    if (r == 1 && vc_delayed())
        *pts = V.pic_pts;           /* the picture's own time */
    return r;
}

/* ======================================================================
 * audio
 * ====================================================================== */

static struct {
    int      next;                  /* next audio chunk */
    int64_t  skip;                  /* decoded samples still to discard */
    int      drop;                  /* ADPCM: bytes before the first whole block */
    int      in_off;                /* ADPCM: blocks before it in A.in are done */
    mp3dec_t mp3;
#ifndef NO_AC3
    ac3s_dec *ac3;
    int      ac3_lost;              /* AC3: no frame found since a jump: bytes
                                       passed over, + 1 */
#endif
    int16_t  law[256];              /* u-law / A-law to 16 bit */
    int      ima4_pred[2], ima4_idx[2], ima4_on;   /* IMA4 across packets */
    void    *wma;                   /* wma_dec */
    void    *wmapro;                /* wmapro_dec (WMA Pro, as AC_WMA) */
    void    *aac;                   /* aac_dec */
    uint8_t *in;                    /* compressed input */
    int      in_len, in_cap;
    int16_t *pcm;                   /* decoded, stereo */
    int      pcm_len, pcm_pos, pcm_cap;
} A;


static int audio_read_chunk(uint8_t *dst)
{
    int i = A.next++;
    if (chunk_read(&avi.a, i, dst) < 0)
        return 0;
#ifndef NO_ASF
    if (avi.asf)
        asf_unspread(dst, (int)avi.a.c[i].size);
#endif
    return (int)avi.a.c[i].size;
}

static int mpa_frame_samples(const mp3dec_frame_info_t *fi)
{
    if (fi->layer == 1) return 384;
    if (fi->layer == 3 && fi->hz < 32000) return 576;
    return 1152;
}

/* G.711 u-law and A-law sample values */
static int ulaw(int u)
{
    int t;
    u = ~u & 0xff;
    t = (((u & 0x0f) << 3) + 0x84) << ((u & 0x70) >> 4);
    return (u & 0x80) ? 0x84 - t : t - 0x84;
}

static int alaw(int a)
{
    int t, seg;
    a ^= 0x55;
    t = (a & 0x0f) << 4;
    seg = (a & 0x70) >> 4;
    if (seg == 0)
        t += 8;
    else
        t = (t + 0x108) << (seg - 1);
    return (a & 0x80) ? t : -t;
}

static int16_t clip16(int v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* IMA ADPCM (DVI, WAVE tag 0x0011): one block of a_align bytes into
 * A.pcm, stereo. A 4-byte header per channel (first sample, step index),
 * then per channel in turn 4 bytes of 8 samples, low nibble first. */
static const int16_t ima_steps[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37,
        41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173,
        190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
        724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
        2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
        6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
        16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

/* One IMA ADPCM sample from 4 bits n */
static int ima_nibble(int *pred, int *idx, int n)
{
    static const int8_t adj[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
    int st = ima_steps[*idx], diff = st >> 3;
    if (n & 1) diff += st >> 2;
    if (n & 2) diff += st >> 1;
    if (n & 4) diff += st;
    *pred = clip16((n & 8) ? *pred - diff : *pred + diff);
    *idx += adj[n & 7];
    *idx = *idx < 0 ? 0 : *idx > 88 ? 88 : *idx;
    return *pred;
}

static void ima_block(const uint8_t *b, int16_t *o)
{
    int nch = avi.a_channels, c, i;

    for (c = 0; c < nch && c < 2; c++) {
        const uint8_t *h = b + 4 * c, *d = b + 4 * nch + 4 * c;
        int pred = (int16_t)rd16(h), idx = h[2] > 88 ? 88 : h[2];
        o[c] = (int16_t)pred;
        for (i = 1; i < avi.a_spb; i++) {
            int j = i - 1, n = d[(j / 8) * 4 * nch + (j % 8) / 2];
            n = (j & 1) ? n >> 4 : n & 15;
            o[2 * i + c] = (int16_t)ima_nibble(&pred, &idx, n);
        }
    }
    if (nch == 1)
        for (i = 0; i < avi.a_spb; i++)
            o[2 * i + 1] = o[2 * i];
}

/* Apple IMA4 (QuickTime 'ima4'): per channel in turn a 34-byte packet,
 * a big-endian header (9 bits of predictor, 7 of step index), then 64
 * samples, low nibble first. */
static void ima4_block(const uint8_t *b, int16_t *o)
{
    int nch = avi.a_channels, c, i;

    for (c = 0; c < nch; c++, b += 34) {
        int h = be16(b), pred = (int16_t)(h & 0xff80), idx = h & 0x7f;
        if (idx > 88)
            idx = 88;
        /* As Apple's decoder: the state carries on from the last packet;
         * the header (the predictor rounded to 9 bits) only resyncs it. */
        if (A.ima4_on && idx == A.ima4_idx[c] && pred - A.ima4_pred[c] <= 0x7f &&
            A.ima4_pred[c] - pred <= 0x7f)
            pred = A.ima4_pred[c];
        for (i = 0; i < 64; i++)
            o[2 * i + c] = (int16_t)ima_nibble(&pred, &idx,
                                                   (i & 1) ? b[2 + i / 2] >> 4
                                                           : b[2 + i / 2] & 15);
        A.ima4_pred[c] = pred;
        A.ima4_idx[c] = idx;
    }
    A.ima4_on = 1;
    if (nch == 1)
        for (i = 0; i < 64; i++)
            o[2 * i + 1] = o[2 * i];
}

/* Microsoft ADPCM (WAVE tag 0x0002), mono or stereo: per channel a
 * predictor number, a step (delta) and the first two samples, then
 * 4 bits a sample, high nibble first, channels taking turns. */
static void msadpcm_block(const uint8_t *b, int16_t *o)
{
    static const int16_t c1[7] = { 256, 512, 0, 192, 240, 460, 392 };
    static const int16_t c2[7] = { 0, -256, 0, 64, 0, -208, -232 };
    static const int16_t adapt[16] = { 230, 230, 230, 230, 307, 409, 512, 614,
                                       768, 614, 512, 409, 307, 230, 230, 230 };
    int nch = avi.a_channels, c, i, k;
    int pr[2], delta[2], s1[2], s2[2];
    const uint8_t *d = b + 7 * nch;

    for (c = 0; c < nch; c++) {
        pr[c] = b[c] > 6 ? 0 : b[c];
        delta[c] = (int16_t)rd16(b + nch + 2 * c);
        s1[c] = (int16_t)rd16(b + 3 * nch + 2 * c);
        s2[c] = (int16_t)rd16(b + 5 * nch + 2 * c);
        o[c] = (int16_t)s2[c];          /* the older sample first */
        o[2 + c] = (int16_t)s1[c];
    }
    for (k = 0; k < (avi.a_spb - 2) * nch; k++) {
        int n = (k & 1) ? d[k / 2] & 15 : d[k / 2] >> 4;
        int sn = n >= 8 ? n - 16 : n, p;
        c = nch == 2 ? (k & 1) : 0;
        i = 2 + k / nch;
        p = (s1[c] * c1[pr[c]] + s2[c] * c2[pr[c]]) / 256 + sn * delta[c];
        s2[c] = s1[c];
        s1[c] = clip16(p);
        delta[c] = adapt[n] * delta[c] / 256;
        if (delta[c] < 16)
            delta[c] = 16;
        o[2 * i + c] = (int16_t)s1[c];
    }
    if (nch == 1)
        for (i = 0; i < avi.a_spb; i++)
            o[2 * i + 1] = o[2 * i];
}

#ifndef NO_AC3
/* One AC3 frame from A.in into A.pcm (mixed down to stereo). Frames, or
 * 0 if A.in has none left. */
static int ac3_decode(void)
{
    for (;;) {
        int size, want = A.ac3_lost ? 2 * AC3S_MAX_FRAME : AC3S_MAX_FRAME;

        while (A.in_len < want && A.next < avi.a.n)
            A.in_len += audio_read_chunk(A.in + A.in_len);
        if (A.in_len < AC3S_HEADER)
            return 0;
        size = ac3s_sync(A.in, NULL, NULL);
        /* after a jump: a sync word may be chance; another must follow */
        if (A.ac3_lost && size && size + AC3S_HEADER <= A.in_len &&
            !ac3s_sync(A.in + size, NULL, NULL))
            size = 0;
        if (!size || size > A.in_len) {
            if (size > A.in_len && A.next >= avi.a.n)
                return 0;                   /* a cut-off last frame */
            A.in_len--;                     /* look for the next sync word */
            memmove(A.in, A.in + 1, (size_t)A.in_len);
            if (A.ac3_lost)
                A.ac3_lost++;
            continue;
        }
        if (A.ac3_lost) {                   /* the chunk began inside a frame */
            A.skip -= (int64_t)(A.ac3_lost - 1) * AC3S_SAMPLES / size;
            if (A.skip < 0)
                A.skip = 0;
            A.ac3_lost = 0;
        }
        /* a damaged frame is silence: the time line stays */
        if (!ac3s_decode(A.ac3, A.in, size, A.pcm))
            memset(A.pcm, 0, AC3S_SAMPLES * 2 * sizeof(int16_t));
        A.in_len -= size;
        memmove(A.in, A.in + size, (size_t)A.in_len);
        return AC3S_SAMPLES;
    }
}
#endif

#ifdef WITH_AAC
#include "aacdec.h"
#endif

/* WMA v1/v2 (wmadec.c) and WMA Pro (wmapro.c): packets of a_align bytes */
#ifdef WITH_WMA
#include "wmadec.h"
#endif
#ifdef WITH_WMAPRO
#include "wmapro.h"
#endif
#if defined(WITH_WMA) && defined(WITH_WMAPRO)
#define WMA_PACKET (WMA_MAX_FRAMES > WMAPRO_MAX_FRAMES ? WMA_MAX_FRAMES : WMAPRO_MAX_FRAMES)
#define wma_packet(b, o) (A.wmapro ? wmapro_decode(A.wmapro, b, o) : wma_decode(A.wma, b, o))
#define wma_end(o) (A.wmapro ? 0 : wma_flush(A.wma, o))
#elif defined(WITH_WMA)
#define WMA_PACKET WMA_MAX_FRAMES
#define wma_packet(b, o) wma_decode(A.wma, b, o)
#define wma_end(o) wma_flush(A.wma, o)
#elif defined(WITH_WMAPRO)
#define WMA_PACKET WMAPRO_MAX_FRAMES
#define wma_packet(b, o) wmapro_decode(A.wmapro, b, o)
#define wma_end(o) 0
#else
#define WMA_PACKET 1
#define wma_packet(b, o) 0
#define wma_end(o) 0
#endif

/* Decode the next piece of sound into A.pcm. Returns frames, 0 at the end. */
static int audio_decode_more(void)
{
    A.pcm_pos = A.pcm_len = 0;

    if (avi.acodec == AC_PCM || avi.acodec == AC_LAW) {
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
                    A.pcm[2 * k + ch] = avi.acodec == AC_LAW ? A.law[p[c]]
                        : avi.a_bits == 8 ? (int16_t)((avi.a_pcm & PCM_S8 ? p[c] ^ 0x80
                                                                         : p[c]) - 128) * 256
                        : avi.a_pcm & PCM_BE16 ? (int16_t)be16(p + 2 * c)
                        : (int16_t)rd16(p + 2 * c);
                }
            if (n > 0)
                return A.pcm_len = n;
        }
        return 0;
    }

    if (avi.acodec == AC_IMA || avi.acodec == AC_MSADPCM || avi.acodec == AC_IMA4 ||
        avi.acodec == AC_WMA) {
        int al = avi.a_align, frames = 0, spb = avi.acodec == AC_WMA ? WMA_PACKET : avi.a_spb;
        /* As many blocks as A.pcm holds (IMA4's have only 64 samples; a
         * WMA packet up to WMA_PACKET). A.in holds whole chunks (QuickTime:
         * up to 64 KB); blocks are taken from A.in_off on, and the rest
         * moved down only to read more */
        while (frames + spb <= A.pcm_cap) {
            const uint8_t *b;
            int16_t *o = A.pcm + 2 * frames;
            if (A.in_len - A.in_off < al + A.drop) {
                A.in_len -= A.in_off;
                memmove(A.in, A.in + A.in_off, (size_t)A.in_len);
                A.in_off = 0;
                while (A.in_len < al + A.drop && A.next < avi.a.n)
                    A.in_len += audio_read_chunk(A.in + A.in_len);
            }
            if (A.drop && A.in_len - A.in_off >= A.drop) {  /* after a jump */
                A.in_off += A.drop;
                A.drop = 0;
            }
            if (A.in_len - A.in_off < al) {    /* the end (or a cut-off block) */
                if (avi.acodec == AC_WMA && !frames)
                    frames = wma_end(o);    /* the codec's last overlap */
                break;
            }
            b = A.in + A.in_off;
            A.in_off += al;
            if (avi.acodec == AC_WMA) {
                frames += wma_packet(b, o);
                continue;
            }
            if (avi.acodec == AC_IMA)
                ima_block(b, o);
            else if (avi.acodec == AC_IMA4)
                ima4_block(b, o);
            else
                msadpcm_block(b, o);
            frames += avi.a_spb;
        }
        return A.pcm_len = frames;
    }

#ifndef NO_AC3
    if (avi.acodec == AC_AC3)
        return A.pcm_len = ac3_decode();
#endif
#ifdef WITH_AAC
    if (avi.acodec == AC_AAC) {     /* a damaged unit is silence: the time line stays */
        int len;
        if (A.next >= avi.a.n)
            return 0;
        len = audio_read_chunk(A.in);
        aac_decode(A.aac, A.in, len, A.pcm);
        return A.pcm_len = AAC_FRAMES;
    }
#endif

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
#ifdef WITH_AAC
    if (A.aac) {                    /* from the unit before: its overlap */
        if (lo > 0)
            lo--;
        aac_reset(A.aac);
    }
#endif
#ifndef NO_AC3
    A.ac3_lost = 0;
    if (A.ac3) {
        /* from two frames before: the first may be cut, the next one's
         * sound overlaps with it */
        while (lo > 0 && avi.a_start[lo] > s - 2 * AC3S_SAMPLES)
            lo--;
        ac3s_reset(A.ac3);
        A.ac3_lost = lo > 0;
    }
#endif
    A.next = lo;
    A.skip = avi.a.n ? s - avi.a_start[lo] : 0;
#ifdef WITH_WMA
    if (A.wma) {                    /* the codec's delay; no packets before */
        A.skip += wma_delay(A.wma);
        wma_reset(A.wma);
    }
#endif
#ifdef WITH_WMAPRO
    if (A.wmapro)
        wmapro_reset(A.wmapro);
#endif
    if (A.skip < 0)
        A.skip = 0;
    A.in_len = A.pcm_len = A.pcm_pos = 0;
    A.drop = A.in_off = 0;
    A.ima4_on = 0;
    if ((avi.a_spb || avi.acodec == AC_WMA) && avi.a.n) {  /* a chunk may start inside a block */
        int64_t bytes = 0;
        int k;
        for (k = 0; k < lo; k++)
            bytes += avi.a.c[k].size;
        A.drop = (int)((avi.a_align - bytes % avi.a_align) % avi.a_align);
    }
    mp3dec_init(&A.mp3);
}

/* ======================================================================
 * the source for the player
 * ====================================================================== */

static void avi_close_all(void)
{
    video_close();
#ifndef NO_AC3
    ac3s_destroy(A.ac3);
#endif
#ifdef WITH_WMA
    wma_destroy(A.wma);
#endif
#ifdef WITH_WMAPRO
    wmapro_destroy(A.wmapro);
#endif
#ifdef WITH_AAC
    aac_destroy(A.aac);
#endif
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
    dur = avi.v_ordered ? frame_time(avi.v.n) : avi.v.n / avi.fps;   /* ASF: by the times */
    VI.duration = dur;
#ifdef WITH_AAC
    if (avi.acodec == AC_AAC && avi.a.n) {
        int rate = 0, ch = 0, k;
        if (!(A.aac = aac_create(avi.a_cfg, avi.a_cfg_len, &rate, &ch))) {
            fprintf(stderr, "%s: AAC sound that is not AAC-LC, playing without sound\n", path);
            avi.acodec = AC_NONE;
        } else {
            if (rate != avi.a_srate)    /* HE-AAC: the core's rate */
                for (k = 0; k < avi.a.n; k++)
                    avi.a_start[k] = avi.a_start[k] * rate / avi.a_srate;
            avi.a_srate = rate;
            avi.a_channels = ch;
        }
    }
#endif

    /* MPEG audio: rate and channels from the first frame, where a header
     * says otherwise (or 0) */
    if (avi.acodec == AC_MPA && avi.a.n) {
        static mp3dec_t d;
        mp3dec_frame_info_t fi;
        uint8_t *b = xrealloc(NULL, 16384);
        int len = 0, k;
        for (k = 0; k < avi.a.n && len < 8192 && avi.a.c[k].size <= 16384u - (unsigned)len; k++) {
            if (chunk_read(&avi.a, k, b + len) < 0)
                break;
#ifndef NO_ASF
            if (avi.asf)
                asf_unspread(b + len, (int)avi.a.c[k].size);
#endif
            len += (int)avi.a.c[k].size;
        }
        mp3dec_init(&d);
        memset(&fi, 0, sizeof(fi));
        if (len > 0)
            mp3dec_decode_frame(&d, b, len, NULL, &fi);
        free(b);
        if (fi.hz > 0 && fi.hz != avi.a_srate && avi.a_srate > 0) {
            for (k = 0; k < avi.a.n; k++)
                avi.a_start[k] = avi.a_start[k] * fi.hz / avi.a_srate;
            avi.a_srate = fi.hz;
        } else if (fi.hz > 0) {
            avi.a_srate = fi.hz;
        }
        if (fi.channels > 0)
            avi.a_channels = fi.channels;
    }

    fprintf(stderr, "%s: %dx%d %.3f fps %s%.4s, %d frames (%d:%02d)",
            path, VI.width, VI.height, avi.fps, avi.mov ? "QuickTime " : avi.asf ? "ASF " : "",
            (const char *)&avi.fourcc,
            avi.v.n, (int)dur / 60, (int)dur % 60);
    if (avi.acodec != AC_NONE) {
        static const char *const name[] = {
            "", "PCM", "PCM", "MPEG audio", "AC3", "IMA ADPCM", "MS ADPCM", "IMA4", "WMA", "AAC"
        };
        fprintf(stderr, ", %s %d Hz %d ch",
                avi.acodec == AC_LAW ? (avi.a_tag == 7 ? "u-law" : "A-law")
                : avi.acodec == AC_WMA && avi.a_tag == 0x0162 ? "WMA Pro" : name[avi.acodec],
                avi.a_srate, avi.a_channels);
    }
    fprintf(stderr, "\n");

    if (avi.acodec != AC_NONE && avi.a.n) {
        int k;
#ifndef NO_AC3
        if (avi.acodec == AC_AC3 && !(A.ac3 = ac3s_create())) {
            msg("cannot start the AC3 decoder, playing without sound\n");
            avi.acodec = AC_NONE;
            return 0;
        }
#endif
#ifdef WITH_WMAPRO
        if (avi.acodec == AC_WMA && avi.a_tag == 0x0162 &&
            !(A.wmapro = wmapro_create(avi.a_channels, avi.a_srate, avi.a_align,
                                       avi.a_extra, avi.a_extra_len))) {
            msg("cannot start the WMA Pro decoder, playing without sound\n");
            avi.acodec = AC_NONE;
            return 0;
        }
#endif
#ifdef WITH_WMA
        if (avi.acodec == AC_WMA && avi.a_tag != 0x0162 &&
            !(A.wma = wma_create(avi.a_tag == 0x0160 ? 1 : 2, avi.a_channels, avi.a_srate,
                                 (int)avi.a_avgbytes, avi.a_align, avi.a_extra,
                                 avi.a_extra_len))) {
            msg("cannot start the WMA decoder, playing without sound\n");
            avi.acodec = AC_NONE;
            return 0;
        }
#endif
        VI.audio_rate = avi.a_srate;
        A.in_cap = 32768 + (int)avi.a.max;  /* + up to two ADPCM blocks */
        A.in = xrealloc(NULL, (size_t)A.in_cap);
        A.pcm_cap = avi.a_spb > 4608 ? avi.a_spb : 4608;
        if (avi.acodec == AC_WMA)
            A.pcm_cap = WMA_PACKET;
        A.pcm = xrealloc(NULL, (size_t)A.pcm_cap * 2 * sizeof(int16_t));
        for (k = 0; k < 256; k++)
            A.law[k] = (int16_t)(avi.a_tag == 7 ? ulaw(k) : alaw(k));
    }
    return 0;
}

/* How sure each player is that it plays a file: 2 by its first bytes,
 * 1 by its name only */
#ifndef NO_AVI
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
#endif

#if !defined(NO_MOV) && (defined(TINYVID_MULTI) || defined(NO_AVI))
/* (aviplay with AVI_MOV=1 reads these files too, as aviplay) */
static int mp4_probe(const uint8_t *b, int n, const char *path)
{
    if (qt_is(b, n))
        return 2;
    return has_extension(path, ".mp4 .m4v .mov .qt") ? 1 : 0;
}

#ifndef TINYVID_MULTI
static
#endif
const struct source mp4play_source = {
    "mp4play", "file.mp4",
    avi_open_all, avi_close_all, avi_video, avi_seek,
    avi_audio_seek, avi_audio_read, mp4_probe,
};
#endif

#ifndef NO_ASF
static int wmv_probe(const uint8_t *b, int n, const char *path)
{
    if (n >= 16 && asf_head(b))
        return 2;
    return has_extension(path, ".wmv .asf") ? 1 : 0;
}

#ifndef TINYVID_MULTI
static
#endif
const struct source wmvplay_source = {
    "wmvplay", "file.wmv",
    avi_open_all, avi_close_all, avi_video, avi_seek,
    avi_audio_seek, avi_audio_read, wmv_probe,
};
#endif

#ifndef TINYVID_MULTI               /* in tinyvid, tinyvid.c has main() */
int main(int argc, char **argv)
{
#if !defined(NO_AVI)
    return player_main(argc, argv, &aviplay_source);
#elif !defined(NO_MOV)
    return player_main(argc, argv, &mp4play_source);
#else
    return player_main(argc, argv, &wmvplay_source);
#endif
}
#endif
