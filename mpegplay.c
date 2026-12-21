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
 * mpegplay - a small MPEG program stream player.
 *
 *   files: MPEG-1 and MPEG-2 program streams (.mpg, .mpeg, .vob), VCD
 *          .dat files (RIFF CDXA sectors), MPEG-1/2 video streams without
 *          a program stream around them (.m1v, .m2v: no sound)
 *   video: MPEG-1 and MPEG-2 through libmpeg2
 *   sound: MPEG audio layer I/II/III (minimp3), AC3 (liba52), DVD LPCM
 *          (16 bit)
 *
 * The file is read by two cursors, one taking the picture stream's packets
 * and one the sound stream's, so each is decoded at its own pace; times
 * come from the packets' time stamps (PTS). Program streams have no index:
 * a jump finds its place by bisection over the time stamps, starts at a
 * key frame (I picture) before the target, and the player decodes up to
 * the target. A bare video stream is cut into packets at its GOP headers,
 * whose time codes (or, if they are no good, the position in the file)
 * stand in for time stamps. The window, keys, sound output and clock are
 * tinyvid's shared player (video/player.c).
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

#include "mpeg2.h"
#include "mpeg2convert.h"
#include "a52.h"
#include "player.h"

#define MINIMP3_IMPLEMENTATION      /* with layer I and II: MPEG files' sound */
#include "minimp3.h"

#define PTS_NONE (-1LL)
#define PTS_HZ   90000

/* ======================================================================
 * reading: a buffered cursor over the file, VCD sectors taken apart
 * ====================================================================== */

#define RD_BUF 65536

typedef struct {
    FILE     *f;
    int       cdxa;                 /* VCD .dat: 2352-byte sectors */
    int       es;                   /* a bare video stream (.m1v, .m2v) */
    long long data_off;             /* where the sectors start */
    long long size;                 /* of the stream, without sector headers */
    long long base;                 /* stream offset of buf[0] */
    int       pos, len;
    uint8_t   buf[RD_BUF];
    uint8_t   pk[65536 + 16];       /* the packet just read */
    uint8_t  *sec;                  /* VCD: whole sectors, read many at once */
} rd_t;

#define SECTOR      2352
#define SECTOR_DATA 2324            /* mode 2 form 2 */
#define SECTOR_HEAD 24

static int rd_fill(rd_t *r)
{
    r->base += r->len;
    r->pos = r->len = 0;
    if (r->base >= r->size)
        return 0;
    if (!r->cdxa) {
        if (fseeko(r->f, (off_t)r->base, SEEK_SET) != 0)
            return 0;
        r->len = (int)fread(r->buf, 1, RD_BUF, r->f);
    } else {
        /* read whole sectors in one go, keep their data parts */
        long long first = r->base / SECTOR_DATA;
        int within = (int)(r->base % SECTOR_DATA), k, got, i;
        k = RD_BUF / SECTOR_DATA;
        if (fseeko(r->f, (off_t)(r->data_off + first * SECTOR), SEEK_SET) != 0)
            return 0;
        got = (int)(fread(r->sec, 1, (size_t)k * SECTOR, r->f) / SECTOR);
        for (i = 0; i < got && r->base + r->len < r->size; i++) {
            int from = i ? 0 : within, n = SECTOR_DATA - from;
            if (r->base + r->len + n > r->size)
                n = (int)(r->size - r->base - r->len);
            memcpy(r->buf + r->len, r->sec + (size_t)i * SECTOR + SECTOR_HEAD + from,
                   (size_t)n);
            r->len += n;
        }
    }
    return r->len > 0;
}

static int rd_byte(rd_t *r)
{
    if (r->pos >= r->len && !rd_fill(r))
        return -1;
    return r->buf[r->pos++];
}

static int rd_read(rd_t *r, uint8_t *d, int n)
{
    int done = 0;
    while (done < n) {
        int k;
        if (r->pos >= r->len && !rd_fill(r))
            break;
        k = r->len - r->pos < n - done ? r->len - r->pos : n - done;
        memcpy(d + done, r->buf + r->pos, (size_t)k);
        r->pos += k;
        done += k;
    }
    return done;
}

static void rd_skip(rd_t *r, int n)
{
    while (n > 0) {
        int k;
        if (r->pos >= r->len && !rd_fill(r))
            return;
        k = r->len - r->pos < n ? r->len - r->pos : n;
        r->pos += k;
        n -= k;
    }
}

static void rd_seek(rd_t *r, long long off)
{
    r->base = off < 0 ? 0 : off;
    r->pos = r->len = 0;
}

static long long rd_tell(const rd_t *r)
{
    return r->base + r->pos;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int rd_open(rd_t *r, const char *path)
{
    uint8_t h[12];

    r->f = NULL;
    r->cdxa = r->es = 0;
    r->data_off = r->size = r->base = 0;
    r->pos = r->len = 0;
    r->sec = NULL;
    r->f = fopen(path, "rb");
    if (!r->f)
        return -1;
    setvbuf(r->f, NULL, _IONBF, 0);     /* we buffer ourselves */
    fseeko(r->f, 0, SEEK_END);
    r->size = (long long)ftello(r->f);
    rewind(r->f);

    /* VCD .dat: RIFF CDXA, whose "data" chunk holds raw CD sectors */
    if (fread(h, 1, 12, r->f) == 12 && !memcmp(h, "RIFF", 4) &&
        !memcmp(h + 8, "CDXA", 4)) {
        long long at = 12;
        while (at + 8 <= r->size) {
            if (fseeko(r->f, (off_t)at, SEEK_SET) != 0 || fread(h, 1, 8, r->f) != 8)
                break;
            if (!memcmp(h, "data", 4)) {
                long long n = (r->size - at - 8) / SECTOR, rest = (r->size - at - 8) % SECTOR;
                r->cdxa = 1;
                r->sec = xrealloc(NULL, (size_t)(RD_BUF / SECTOR_DATA) * SECTOR);
                r->data_off = at + 8;
                r->size = n * SECTOR_DATA +
                          (rest > SECTOR_HEAD ? rest - SECTOR_HEAD : 0);
                break;
            }
            at += 8 + le32(h + 4) + (le32(h + 4) & 1);
        }
    }
    /* a video stream starts with a sequence header */
    r->es = h[0] == 0 && h[1] == 0 && h[2] == 1 && h[3] == 0xB3;
    rd_seek(r, 0);
    return 0;
}

static void rd_close(rd_t *r)
{
    if (r->f)
        fclose(r->f);
    free(r->sec);
    r->f = NULL;
    r->sec = NULL;
}

/* ======================================================================
 * MPEG program stream packets
 * ====================================================================== */

/* Stream numbers: 0xC0..0xDF MPEG audio, 0xE0..0xEF video, and for
 * private stream 1 0x100 + substream: 0x180.. AC3, 0x1A0.. LPCM. */
#define IS_VIDEO(id) ((id) >= 0xE0 && (id) <= 0xEF)
#define IS_MPA(id)   ((id) >= 0xC0 && (id) <= 0xDF)
#define IS_AC3(id)   ((id) >= 0x180 && (id) <= 0x187)
#define IS_LPCM(id)  ((id) >= 0x1A0 && (id) <= 0x1A7)

typedef struct {
    int       id;
    int64_t   pts;                  /* PTS_NONE if the packet has none */
    uint8_t  *data;
    int       len;
    long long pos;                  /* where the packet starts in the stream */
    int       lpcm;                 /* LPCM: the format byte */
} pkt_t;

static int64_t read_pts(const uint8_t *p)
{
    return ((int64_t)((p[0] >> 1) & 7) << 30) | ((int64_t)p[1] << 22) |
           ((int64_t)(p[2] >> 1) << 15) | ((int64_t)p[3] << 7) | (p[4] >> 1);
}

/* ======================================================================
 * bare video streams: packets cut at GOP headers, timed by their time
 * codes or by the position in the file
 * ====================================================================== */

#define ES_ID   0xE0                /* the stream number they get */
#define ES_PKT  65536               /* longest packet */
enum { ES_TC, ES_POS };

static struct {
    int       mode;                 /* ES_TC: GOP time codes; ES_POS: position */
    int       rate_n, rate_d;       /* frame rate, from the sequence header */
    double    byte_rate;            /* ES_POS: bytes a second */
    int64_t   last_tc;              /* checking the time codes when opening */
    int       tc_bad, gops;
} ES;

/* Frame rate of a sequence header's frame_rate_code: 1-8 are MPEG's,
 * 9-13 the unofficial ones libmpeg2 knows too (Xing 15 fps; the
 * "economy rates" 5, 10, 12, 15 fps of webcam and capture software) */
static void es_rate(int code)
{
    static const int n[14] = { 25, 24000, 24, 25, 30000, 30, 50, 60000, 60,
                               15, 5, 10, 12, 15 };
    static const int d[14] = { 1, 1001, 1, 1, 1001, 1, 1, 1001, 1,
                               1, 1, 1, 1, 1 };
    if (code < 1 || code > 13)
        code = 0;
    ES.rate_n = n[code];
    ES.rate_d = d[code];
}

/* A GOP header's time code (b: the 4 bytes after its start code) in 90 kHz.
 * Its seconds are nominal (30 for 29.97 fps); drop-frame codes skip
 * frame numbers 0 and 1 (0-3 at 59.94) each minute but every tenth. */
static int64_t es_tc(const uint8_t *b)
{
    int drop = b[0] >> 7, h = (b[0] >> 2) & 31,
        m = ((b[0] & 3) << 4) | (b[1] >> 4),
        sec = ((b[1] & 7) << 3) | (b[2] >> 5),
        f = ((b[2] & 31) << 1) | (b[3] >> 7);
    int nom = (ES.rate_n + ES.rate_d / 2) / ES.rate_d;
    int64_t frames = ((int64_t)(h * 60 + m) * 60 + sec) * nom + f, mins = h * 60 + m;
    if (drop && nom % 30 == 0)
        frames -= (int64_t)(nom / 15) * (mins - mins / 10);
    return frames * PTS_HZ * ES.rate_d / ES.rate_n;
}

/* The next packet of a bare video stream: a GOP (with the sequence
 * header before it, if there is one), or up to ES_PKT bytes of one. */
static int es_next(rd_t *r, pkt_t *p)
{
    uint8_t *b = r->pk;
    int n = 0, i, seq = -1, pic = 0, gop = -1;

    p->pos = rd_tell(r);
    while (n < ES_PKT) {
        int avail, end, cut = -1;
        if (r->pos >= r->len && !rd_fill(r))
            break;
        avail = r->len - r->pos;
        if (avail > ES_PKT - n)
            avail = ES_PKT - n;
        memcpy(b + n, r->buf + r->pos, (size_t)avail);
        end = n + avail;
        /* A sequence header or a GOP header ends the packet, but not one
         * at its start, nor a GOP header right after the sequence header
         * the packet starts with. */
        for (i = n > 3 ? n - 3 : 0; i + 3 < end && cut < 0; i++) {
            int c;
            if (b[i + 2] != 1 || b[i] || b[i + 1])
                continue;
            c = b[i + 3];
            if (c == 0)
                pic = 1;
            else if (c == 0xB3 && i == 0)
                seq = 0;
            else if (c == 0xB8 && (i == 0 || (seq == 0 && !pic)))
                gop = gop < 0 ? i : gop;
            else if (c == 0xB3 || c == 0xB8)
                cut = i;
        }
        if (cut >= 0) {
            n = cut;
            rd_seek(r, p->pos + cut);       /* the next packet starts there */
            break;
        }
        r->pos += avail;
        n = end;
    }
    if (n == 0)
        return -1;
    p->id = ES_ID;
    p->pts = PTS_NONE;
    p->lpcm = 0;
    p->data = b;
    p->len = n;
    if (gop >= 0 && gop + 8 <= n) {
        b += gop;
        if (ES.mode == ES_POS) {
            p->pts = (int64_t)((double)p->pos * PTS_HZ / ES.byte_rate);
        } else {
            p->pts = es_tc(b + 4);
            ES.tc_bad |= ES.gops && p->pts <= ES.last_tc;
            ES.last_tc = p->pts;
            ES.gops++;
        }
    }
    return 0;
}

/* Picture start codes in a packet */
static int count_pictures(const pkt_t *p)
{
    int i, k = 0;
    for (i = 0; i + 3 < p->len; i++)
        if (p->data[i] == 0 && p->data[i + 1] == 0 && p->data[i + 2] == 1 &&
            p->data[i + 3] == 0)
            k++;
    return k;
}

/* The next packet of any stream. 0, or -1 at the end of the file. */
static int ps_next(rd_t *r, pkt_t *p)
{
    if (r->es)
        return es_next(r, p);
    for (;;) {
        uint32_t code = 0xffffffff;
        int c, len, i, n;
        uint8_t *b = r->pk;

        for (;;) {                  /* a start code of the system layer */
            c = rd_byte(r);
            if (c < 0)
                return -1;
            code = (code << 8) | (uint32_t)c;
            if ((code & 0xffffff00) == 0x100 && c >= 0xB9)
                break;
        }
        p->pos = rd_tell(r) - 4;
        if (c == 0xBA) {            /* pack header */
            int k = rd_byte(r);
            if (k < 0)
                return -1;
            if ((k & 0xC0) == 0x40) {               /* MPEG-2 */
                int s;
                rd_skip(r, 8);
                s = rd_byte(r);
                if (s < 0)
                    return -1;
                rd_skip(r, s & 7);
            } else {
                rd_skip(r, 7);                      /* MPEG-1 */
            }
            continue;
        }
        if (c == 0xB9)              /* end of the program stream */
            continue;
        len = rd_byte(r);
        n = rd_byte(r);
        if (len < 0 || n < 0)
            return -1;
        len = (len << 8) | n;
        if (!IS_VIDEO(c) && !IS_MPA(c) && c != 0xBD) {
            rd_skip(r, len);        /* system header, padding, nav packs */
            continue;
        }
        if (rd_read(r, b, len) != len)
            return -1;

        p->pts = PTS_NONE;
        p->lpcm = 0;
        if (len >= 3 && (b[0] & 0xC0) == 0x80) {    /* MPEG-2 PES header */
            i = 3 + b[2];
            if ((b[1] & 0x80) && b[2] >= 5 && len >= 8)
                p->pts = read_pts(b + 3);
        } else {                                    /* MPEG-1 */
            i = 0;
            while (i < len && b[i] == 0xFF)
                i++;
            if (i < len && (b[i] & 0xC0) == 0x40)
                i += 2;
            if (i + 5 <= len && (b[i] & 0xE0) == 0x20) {
                p->pts = read_pts(b + i);
                i += (b[i] & 0x10) ? 10 : 5;
            } else {
                i++;
            }
        }
        if (i > len)
            continue;
        p->id = c;
        if (c == 0xBD) {            /* private stream 1: substream number */
            int sub;
            if (i >= len)
                continue;
            sub = b[i];
            p->id = 0x100 | sub;
            if (IS_AC3(p->id)) {
                i += 4;             /* number, frames, first access unit */
            } else if (IS_LPCM(p->id)) {
                if (i + 7 > len)
                    continue;
                p->lpcm = b[i + 5];
                i += 7;
            } else {
                continue;           /* subtitles, DTS: not played */
            }
            if (i > len)
                continue;
        }
        p->data = b + i;
        p->len = len - i;
        return 0;
    }
}

/* The next packet of stream id. */
static int ps_next_of(rd_t *r, int id, pkt_t *p)
{
    while (ps_next(r, p) == 0)
        if (p->id == id)
            return 0;
    return -1;
}

/* The first time stamp of stream id at or after offset off (looking at no
 * more than about 2 MB), or PTS_NONE. */
static int64_t pts_after(rd_t *r, int id, long long off, long long *at)
{
    pkt_t p;
    rd_seek(r, off);
    while (ps_next(r, &p) == 0 && p.pos < off + 2 * 1024 * 1024)
        if (p.id == id && p.pts != PTS_NONE) {
            if (at)
                *at = p.pos;
            return p.pts;
        }
    return PTS_NONE;
}

/* Bisection over the file: an offset where stream id's time stamps are
 * a little before pts. */
static long long find_pos(rd_t *r, int id, int64_t pts)
{
    long long lo = 0, hi = r->size;
    int k;

    for (k = 0; k < 40 && hi - lo > 64 * 1024; k++) {
        long long mid = lo + (hi - lo) / 2;
        int64_t t = pts_after(r, id, mid, NULL);
        if (t == PTS_NONE || t > pts)
            hi = mid;
        else
            lo = mid;
    }
    return lo;
}

/* ======================================================================
 * the file
 * ====================================================================== */

static struct {
    rd_t     *vr, *ar;              /* the two cursors */
    int       vid, aid;             /* stream numbers; aid 0: no sound */
    int64_t   base;                 /* time stamp of time 0 */
    int       mpeg2;
    unsigned  byte_rate;            /* from the sequence header */
    int       lpcm_ch;              /* LPCM channels */
} F;

static double pts_to_t(int64_t pts)
{
    return (double)(pts - F.base) / PTS_HZ;
}

/* ======================================================================
 * video
 * ====================================================================== */

static struct {
    mpeg2dec_t          *dec;
    const mpeg2_info_t  *info;
    int                  have_seq;  /* a sequence header has been seen */
    int                  rgb;       /* conversion set up for this sequence */
    int                  need_key;  /* after a jump: show nothing before an I picture */
    int                  flushed;   /* end of file: sequence end code fed */
    int64_t              next_pts;  /* expected time stamp of the next picture */
    int64_t              frame_dur; /* in 90 kHz */
} M;

static const uint8_t seq_end[4] = { 0, 0, 1, 0xB7 };

static void new_sequence(void)
{
    const mpeg2_sequence_t *s = M.info->sequence;
    unsigned int pw = 1, ph = 1;

    M.rgb = 0;
    if (VF.buf) {
        mpeg2_convert_t *conv = VF.format == PIX_BGRA32 ? mpeg2convert_rgb32
                              : VF.format == PIX_RGB565 ? mpeg2convert_rgb16
                              : mpeg2convert_rgb15;
        M.rgb = mpeg2_convert(M.dec, conv, NULL) == 0;
        if (!M.rgb)
            msg("unsupported picture format %ux%u\n", s->width, s->height);
    }
    F.mpeg2 = (s->flags & SEQ_FLAG_MPEG2) != 0;
    F.byte_rate = s->byte_rate;
    vid_set_size((int)s->picture_width, (int)s->picture_height);
    if (s->frame_period)
        M.frame_dur = s->frame_period / 300;        /* 27 MHz -> 90 kHz */
    VI.fps = s->frame_period ? 27000000.0 / s->frame_period : 25;
    mpeg2_guess_aspect(s, &pw, &ph);
    if (pw && ph && s->picture_height)
        vid_set_aspect((double)s->picture_width * pw / ((double)s->picture_height * ph));
}

/* Copy the picture to show into VF (rows of the coded width there). */
static void copy_picture(const uint8_t *src)
{
    const mpeg2_sequence_t *s = M.info->sequence;
    int y, bpp = VF.bpp, sstride = (int)s->width * bpp;
    int w = VI.width < (int)s->width ? VI.width : (int)s->width;
    int h = VI.height < (int)s->height ? VI.height : (int)s->height;

    for (y = 0; y < h; y++)
        memcpy(VF.buf + (size_t)y * VF.stride, src + (size_t)y * sstride,
               (size_t)w * bpp);
}

static int mp_video(double *pts)
{
    for (;;) {
        int state = mpeg2_parse(M.dec);
        pkt_t p;

        switch (state) {
        case STATE_BUFFER:
            if (ps_next_of(F.vr, F.vid, &p) < 0) {
                if (M.flushed)
                    return -1;
                M.flushed = 1;      /* gets the last picture out */
                mpeg2_buffer(M.dec, (uint8_t *)seq_end, (uint8_t *)seq_end + 4);
                break;
            }
            if (p.pts != PTS_NONE)
                mpeg2_tag_picture(M.dec, (uint32_t)p.pts, (uint32_t)(p.pts >> 32));
            mpeg2_buffer(M.dec, p.data, p.data + p.len);
            break;
        case STATE_SEQUENCE:
            M.have_seq = 1;
            new_sequence();
            break;
        case STATE_PICTURE:
            /* Behind: a B picture (nothing refers to it) that will not be
             * shown is not decoded; it is shown at the expected time */
            mpeg2_skip(M.dec, VF.skip_before > NO_SKIP && M.next_pts != PTS_NONE &&
                       pts_to_t(M.next_pts) < VF.skip_before &&
                       (M.info->current_picture->flags & PIC_MASK_CODING_TYPE) ==
                           PIC_FLAG_CODING_TYPE_B);
            break;
        case STATE_SLICE:
        case STATE_END:
        case STATE_INVALID_END:
            if (M.info->display_fbuf && M.info->display_picture) {
                const mpeg2_picture_t *pic = M.info->display_picture;
                const mpeg2_picture_t *pic2 = M.info->display_picture_2nd;
                unsigned int fields = pic->nb_fields + (pic2 ? pic2->nb_fields : 0);
                int64_t t;

                /* field pictures: either field may carry the time stamp */
                if (!(pic->flags & PIC_FLAG_TAGS) && pic2 && (pic2->flags & PIC_FLAG_TAGS))
                    pic = pic2;
                if ((pic->flags & PIC_FLAG_TAGS) && !(F.vr->es && M.next_pts != PTS_NONE)) {
                    t = ((int64_t)pic->tag2 << 32) | pic->tag;
                    /* a bare stream: the time is the GOP's (its first picture
                     * shown); this picture is temporal_reference after it */
                    if (F.vr->es && ES.mode == ES_TC)
                        t += (int64_t)pic->temporal_reference * M.frame_dur;
                } else {
                    t = M.next_pts;     /* a bare stream: counted from its GOP */
                }
                if (t != PTS_NONE)
                    M.next_pts = t + M.frame_dur * (int64_t)(fields ? fields : 2) / 2;

                if (M.need_key) {   /* after a jump: B pictures before the
                                       first I lack their references */
                    if ((M.info->display_picture->flags & PIC_MASK_CODING_TYPE) !=
                        PIC_FLAG_CODING_TYPE_I)
                        break;
                    M.need_key = 0;
                }
                if (t == PTS_NONE)
                    break;          /* no time yet: wait for a stamped one */
                *pts = pts_to_t(t);
                if ((M.info->display_picture->flags & PIC_FLAG_SKIP) || *pts < VF.skip_before)
                    return 0;       /* not decoded, or not to be shown */
                if (VF.buf && M.rgb) {
                    copy_picture(M.info->display_fbuf->buf[0]);
                    /* two fields: coded as field pictures, or a frame of
                     * interlaced video (MPEG-2 only) */
                    VF.interlaced = F.mpeg2 && (pic2 != NULL ||
                        !(M.info->display_picture->flags & PIC_FLAG_PROGRESSIVE_FRAME));
                    return 1;
                }
                return 0;
            }
            break;
        default:
            break;
        }
    }
}

/* Does this video packet start an I picture? (Looks for a picture start
 * code with coding type 1.) */
static int starts_key(const pkt_t *p)
{
    int i;
    for (i = 0; i + 5 < p->len; i++)
        if (p->data[i] == 0 && p->data[i + 1] == 0 && p->data[i + 2] == 1 &&
            p->data[i + 3] == 0)
            return ((p->data[i + 5] >> 3) & 7) == 1;
    return 0;
}

static double mp_seek(double t, double from)
{
    int64_t target = F.base + (int64_t)(t * PTS_HZ);
    long long pos = 0;
    (void)from;

    if (t > 0.2) {
        /* from a little before t, the first I picture whose time stamp is
         * not after t; further back if the key frames are far apart */
        double back = 1.0;
        int tries;
        for (tries = 0; tries < 6; tries++, back *= 2) {
            long long at = find_pos(F.vr, F.vid, target - (int64_t)(back * PTS_HZ));
            pkt_t p;
            int found = 0;
            rd_seek(F.vr, at);
            while (ps_next_of(F.vr, F.vid, &p) == 0 && p.pos < at + 8 * 1024 * 1024)
                if (p.pts != PTS_NONE && starts_key(&p)) {
                    found = 1;
                    break;
                }
            if (found && p.pts <= target) {
                pos = p.pos;
                break;
            }
            if (at == 0)
                break;
        }
    }
    if (F.vr->es && !M.have_seq && pos > 0) {
        /* a bare stream may have its only sequence header at the start */
        pkt_t p;
        rd_seek(F.vr, 0);
        while (!M.have_seq) {
            int state = mpeg2_parse(M.dec);
            if (state == STATE_BUFFER) {
                if (ps_next_of(F.vr, F.vid, &p) < 0)
                    break;
                mpeg2_buffer(M.dec, p.data, p.data + p.len);
            } else if (state == STATE_SEQUENCE) {
                M.have_seq = 1;
                new_sequence();
            }
        }
    }
    rd_seek(F.vr, pos);
    mpeg2_reset(M.dec, !M.have_seq);    /* keep the sequence if known */
    M.need_key = 1;
    M.flushed = 0;
    M.next_pts = PTS_NONE;
    if (t > VI.duration)
        t = VI.duration;
    return t;
}

/* ======================================================================
 * sound
 * ====================================================================== */

static struct {
    mp3dec_t     mp3;
    a52_state_t *a52;
    uint8_t     *in;                /* compressed */
    int          in_len;
    int16_t      pcm[2 * 4096];     /* decoded, stereo */
    int          pcm_len, pcm_pos;
    double       want;              /* time asked for (audio_seek) */
    int          started;           /* the first time stamp was seen */
    long long    skip;              /* frames to drop (or silence to add, < 0) */
    int          eof;
} S;

#define IN_MAX (65536 * 2)

/* Append the next packet of the sound stream to S.in. 0 at the end. */
static int sound_more(void)
{
    pkt_t p;
    for (;;) {
        if (ps_next_of(F.ar, F.aid, &p) < 0)
            return 0;
        if (!S.started) {
            /* the first stamped packet decides where the sound is */
            double t0;
            if (p.pts == PTS_NONE)
                continue;
            t0 = pts_to_t(p.pts);
            S.started = 1;
            S.skip = (long long)((S.want - t0) * VI.audio_rate + 0.5);
        }
        if (S.in_len + p.len > IN_MAX)
            S.in_len = 0;           /* garbage piled up: start afresh */
        memcpy(S.in + S.in_len, p.data, (size_t)p.len);
        S.in_len += p.len;
        return 1;
    }
}

static void in_drop(int n)
{
    S.in_len -= n;
    memmove(S.in, S.in + n, (size_t)S.in_len);
}

static int16_t clamp16(float v)
{
    v *= 32767.0f;
    if (v > 32767.0f) return 32767;
    if (v < -32768.0f) return -32768;
    return (int16_t)v;
}

/* Decode the next piece of sound into S.pcm. Frames, 0 at the end. */
static int sound_decode(void)
{
    S.pcm_pos = S.pcm_len = 0;
    for (;;) {
        if (IS_MPA(F.aid)) {
            mp3dec_frame_info_t fi;
            int16_t out[MINIMP3_MAX_SAMPLES_PER_FRAME];
            int n, k;
            while (S.in_len < 4096 && sound_more())
                ;
            if (S.in_len == 0)
                return 0;
            memset(&fi, 0, sizeof(fi));
            n = mp3dec_decode_frame(&S.mp3, S.in, S.in_len, out, &fi);
            if (fi.frame_bytes == 0) {
                if (!sound_more())
                    return 0;
                continue;
            }
            in_drop(fi.frame_bytes);
            if (n <= 0)
                continue;
            for (k = 0; k < n; k++) {
                S.pcm[2 * k] = out[k * fi.channels];
                S.pcm[2 * k + 1] = out[k * fi.channels + (fi.channels > 1)];
            }
            return S.pcm_len = n;
        } else if (IS_AC3(F.aid)) {
            int flags, rate, br, size, i, j;
            sample_t level = 1, *s;
            /* find a sync frame and have all of it */
            while (S.in_len < 7 && sound_more())
                ;
            if (S.in_len < 7)
                return 0;
            size = a52_syncinfo(S.in, &flags, &rate, &br);
            if (!size) {
                in_drop(1);
                continue;
            }
            while (S.in_len < size && sound_more())
                ;
            if (S.in_len < size)
                return 0;
            flags = A52_STEREO | A52_ADJUST_LEVEL;
            if (a52_frame(S.a52, S.in, &flags, &level, 0) != 0) {
                in_drop(size);
                continue;
            }
            for (i = 0; i < 6; i++) {
                if (a52_block(S.a52) != 0)
                    break;
                s = a52_samples(S.a52);
                for (j = 0; j < 256; j++) {
                    S.pcm[2 * (i * 256 + j)] = clamp16(s[j]);
                    S.pcm[2 * (i * 256 + j) + 1] = clamp16(s[256 + j]);
                }
            }
            in_drop(size);
            if (i == 0)
                continue;
            return S.pcm_len = i * 256;
        } else {                    /* LPCM, 16 bit big endian */
            int ch = F.lpcm_ch, fb = 2 * ch, n, k;
            while (S.in_len < fb && sound_more())
                ;
            n = S.in_len / fb;
            if (n == 0)
                return 0;
            if (n > 4096)
                n = 4096;
            for (k = 0; k < n; k++) {
                const uint8_t *q = S.in + k * fb;
                S.pcm[2 * k] = (int16_t)((q[0] << 8) | q[1]);
                S.pcm[2 * k + 1] = ch > 1 ? (int16_t)((q[2] << 8) | q[3])
                                          : S.pcm[2 * k];
            }
            in_drop(n * fb);
            return S.pcm_len = n;
        }
    }
}

static void mp_audio_seek(double t)
{
    int64_t target = F.base + (int64_t)(t * PTS_HZ);
    long long pos = 0;

    if (t > 0.2)
        pos = find_pos(F.ar, F.aid, target - PTS_HZ / 2);
    rd_seek(F.ar, pos);
    S.in_len = S.pcm_len = S.pcm_pos = 0;
    S.want = t;
    S.started = 0;
    S.skip = 0;
    S.eof = 0;
    mp3dec_init(&S.mp3);
}

static int mp_audio_read(int16_t *out, int max)
{
    for (;;) {
        int n;
        if (S.skip < 0) {           /* sound starts later than asked: silence */
            n = (int)(-S.skip < max ? -S.skip : max);
            memset(out, 0, (size_t)n * 2 * sizeof(int16_t));
            S.skip += n;
            return n;
        }
        if (S.pcm_pos >= S.pcm_len && !sound_decode())
            return 0;
        if (S.skip < 0)
            continue;               /* the first time stamp was later than asked */
        n = S.pcm_len - S.pcm_pos;
        if (S.skip > 0) {
            if (n > S.skip)
                n = (int)S.skip;
            S.pcm_pos += n;
            S.skip -= n;
            continue;
        }
        if (n > max)
            n = max;
        memcpy(out, S.pcm + 2 * S.pcm_pos, (size_t)n * 2 * sizeof(int16_t));
        S.pcm_pos += n;
        return n;
    }
}

/* ======================================================================
 * opening a file
 * ====================================================================== */

static rd_t *rd_new(void)
{
    return xrealloc(NULL, sizeof(rd_t));
}

static void mp_close(void)
{
    if (M.dec)
        mpeg2_close(M.dec);
    memset(&M, 0, sizeof(M));
    if (S.a52)
        a52_free(S.a52);
    free(S.in);
    memset(&S, 0, sizeof(S));
    if (F.vr) {
        rd_close(F.vr);
        free(F.vr);
    }
    if (F.ar) {
        rd_close(F.ar);
        free(F.ar);
    }
    memset(&F, 0, sizeof(F));
}

/* Sample rate of the first MPEG audio frame in buf, or 0. */
static int mpa_rate(const uint8_t *b, int n)
{
    static const int rates[3] = { 44100, 48000, 32000 };
    int i;
    for (i = 0; i + 4 <= n; i++)
        if (b[i] == 0xFF && (b[i + 1] & 0xE0) == 0xE0) {
            int ver = (b[i + 1] >> 3) & 3, layer = (b[i + 1] >> 1) & 3,
                sr = (b[i + 2] >> 2) & 3, br = b[i + 2] >> 4;
            if (ver == 1 || layer == 0 || sr == 3 || br == 15)
                continue;
            return ver == 3 ? rates[sr] : ver == 2 ? rates[sr] / 2 : rates[sr] / 4;
        }
    return 0;
}

/* An H.264 sequence parameter set (a start code, NAL type 7, a known
 * profile): no MPEG-1/2 slice start looks like that */
static int h264_sps_in(const uint8_t *d, int n)
{
    int i;
    for (i = 0; i + 4 < n; i++)
        if (!d[i] && !d[i + 1] && d[i + 2] == 1 && (d[i + 3] & 0x9f) == 7) {
            switch (d[i + 4]) {
            case 66: case 77: case 88: case 100: case 110: case 122: case 244:
                return 1;
            }
        }
    return 0;
}

static int mp_open(const char *path)
{
    pkt_t p;
    int64_t vpts = PTS_NONE, apts = PTS_NONE, last = PTS_NONE;
    int best = 0, rank = 9, arate = 0, pics_after = 0, h264 = 0;
    long long from;
    const char *what = "";

    F.vr = rd_new();
    F.ar = rd_new();
    if (rd_open(F.vr, path) < 0 || rd_open(F.ar, path) < 0) {
        perror(path);
        return -1;
    }
    if (F.vr->es) {
        /* a bare video stream: no sound; times from its GOP time codes if
         * they go up, else from the position at the bytes a second of
         * its first few MB */
        uint8_t h[8];
        long long bytes = 0;
        int pics = 0;
        memset(&ES, 0, sizeof(ES));
        ES.mode = ES_TC;
        if (rd_read(F.vr, h, 8) == 8)
            es_rate(h[7] & 15);
        rd_seek(F.vr, 0);
        while (ps_next(F.vr, &p) == 0 && p.pos < 8 * 1024 * 1024) {
            if (vpts == PTS_NONE)
                vpts = p.pts;
            pics += count_pictures(&p);
            bytes = p.pos + p.len;
        }
        F.vid = ES_ID;
        if (ES.tc_bad || vpts == PTS_NONE) {
            ES.mode = ES_POS;
            ES.byte_rate = pics ? (double)bytes * ES.rate_n / ES.rate_d / pics : 500000;
            vpts = 0;
        }
    }

    /* which streams, and their first time stamps (first 8 MB) */
    while (!F.vr->es && ps_next(F.vr, &p) == 0 && p.pos < 8 * 1024 * 1024) {
        int r = IS_MPA(p.id) ? 0 : IS_AC3(p.id) ? 1 : IS_LPCM(p.id) ? 2 : 9;
        if (IS_VIDEO(p.id) && !F.vid)
            F.vid = p.id;
        if (p.id == F.vid && vpts == PTS_NONE)
            vpts = p.pts;
        if (r < rank || (r == rank && p.id < best)) {
            if (r == 0)
                arate = mpa_rate(p.data, p.len);
            else if (r == 1 && p.len >= 7) {
                int fl, br;
                int k;
                arate = 0;
                for (k = 0; k + 7 <= p.len && !arate; k++)
                    if (a52_syncinfo(p.data + k, &fl, &arate, &br) == 0)
                        arate = 0;
            } else if (r == 2) {
                if ((p.lpcm >> 6) != 0)         /* 20 / 24 bit: not played */
                    continue;
                arate = ((p.lpcm >> 4) & 3) == 1 ? 96000 : 48000;
                F.lpcm_ch = (p.lpcm & 7) + 1;
            }
            if (arate) {
                best = p.id;
                rank = r;
                apts = p.pts;
                VI.audio_rate = arate;
            }
        }
        if (p.id == best && apts == PTS_NONE)
            apts = p.pts;
        if (F.vid && vpts != PTS_NONE && best && apts != PTS_NONE && p.pos > 1024 * 1024)
            break;
    }
    if (!F.vid) {
        fprintf(stderr, "%s: no MPEG video found\n", path);
        return -1;
    }
    F.aid = best;
    F.base = vpts;
    if (apts != PTS_NONE && (F.base == PTS_NONE || apts < F.base))
        F.base = apts;
    if (F.base == PTS_NONE)
        F.base = 0;

    /* the picture: size, rate, aspect from the first sequence header */
    M.dec = mpeg2_init();
    M.info = mpeg2_info(M.dec);
    rd_seek(F.vr, 0);
    while (!M.have_seq) {
        int state = mpeg2_parse(M.dec);
        if (state == STATE_BUFFER) {
            if (ps_next_of(F.vr, F.vid, &p) < 0 || p.pos > 8 * 1024 * 1024)
                break;
            if (!h264)
                h264 = h264_sps_in(p.data, p.len);
            mpeg2_buffer(M.dec, p.data, p.data + p.len);
        } else if (state == STATE_SEQUENCE) {
            M.have_seq = 1;
            new_sequence();
        }
    }
    if (!M.have_seq && h264) {
        fprintf(stderr, "%s: H.264 video in an MPEG program stream, not supported\n"
                "  (ffmpeg -i in.mpg -c:v libx264 -crf 20 -c:a aac out.mp4 makes a copy mp4play plays)\n", path);
        return -1;
    }
    if (!M.have_seq) {
        fprintf(stderr, "%s: no MPEG video sequence header found\n", path);
        return -1;
    }
    mpeg2_close(M.dec);             /* the jump to the start makes a new one */
    M.dec = mpeg2_init();
    M.info = mpeg2_info(M.dec);
    M.have_seq = 0;

    /* length: the last video time stamp in the last few MB (a bare
     * stream: its last GOP's time and the pictures after it) */
    from = F.vr->size - 4 * 1024 * 1024;
    rd_seek(F.vr, from < 0 ? 0 : from);
    while (ps_next(F.vr, &p) == 0) {
        if (p.id == F.vid && p.pts != PTS_NONE && (last == PTS_NONE || p.pts > last)) {
            last = p.pts;
            pics_after = 0;
        }
        if (F.vr->es)
            pics_after += count_pictures(&p);
    }
    if (F.vr->es && last != PTS_NONE)
        VI.duration = pts_to_t(last) + (pics_after ? pics_after : 1) / VI.fps;
    else if (last != PTS_NONE && last > F.base)
        VI.duration = pts_to_t(last) + 1.0 / VI.fps;
    else                            /* no stamps: guess from the size */
        VI.duration = (double)F.vr->size / (F.byte_rate ? F.byte_rate : 500000);

    if (F.aid) {
        S.in = xrealloc(NULL, IN_MAX);
        if (IS_AC3(F.aid)) {
            S.a52 = a52_init(0);
            if (!S.a52)
                F.aid = 0;
        }
        mp3dec_init(&S.mp3);
    }
    if (!F.aid)
        VI.audio_rate = 0;
    what = !F.aid ? "no sound" : IS_MPA(F.aid) ? "MPEG audio" : IS_AC3(F.aid) ? "AC3" : "LPCM";
    fprintf(stderr, "%s: %dx%d %.3f fps MPEG-%d%s, %d:%02d, %s",
            path, VI.width, VI.height, VI.fps, F.mpeg2 ? 2 : 1,
            F.vr->cdxa ? " (VCD)" : !F.vr->es ? "" :
            ES.mode == ES_TC ? " video stream" : " video stream (no time codes)", (int)VI.duration / 60, (int)VI.duration % 60, what);
    if (F.aid)
        fprintf(stderr, " %d Hz", VI.audio_rate);
    fprintf(stderr, "\n");
    return 0;
}

static int mp_probe(const uint8_t *b, int n, const char *path)
{
    if (n >= 4 && b[0] == 0 && b[1] == 0 && b[2] == 1 && b[3] == 0xBA)
        return 2;                   /* a pack header: a program stream */
    if (n >= 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "CDXA", 4))
        return 2;                   /* VCD .dat */
    if (n >= 4 && b[0] == 0 && b[1] == 0 && b[2] == 1 && b[3] == 0xB3)
        return 2;                   /* a sequence header: a bare video stream */
    return has_extension(path, ".mpg .mpeg .mpe .vob .dat .m2p .vro"
                               " .m1v .m2v .mpv") ? 1 : 0;
}

#ifndef TINYVID_MULTI
static
#endif
const struct source mpegplay_source = {
    "mpegplay", "file.mpg",
    mp_open, mp_close, mp_video, mp_seek,
    mp_audio_seek, mp_audio_read, mp_probe,
};

#ifndef TINYVID_MULTI               /* in tinyvid, tinyvid.c has main() */
int main(int argc, char **argv)
{
    return player_main(argc, argv, &mpegplay_source);
}
#endif
