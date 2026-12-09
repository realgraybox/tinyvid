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
 *   output: X11 (XPutImage), sound through audio.c (Pulse, OSS, TinyALSA)
 *
 * Single threaded. The sound card is the master clock: a picture is shown
 * when the sound that belongs to it is being heard. The program never waits
 * for the X server, so a busy or frozen server (window moves) can cost
 * pictures but not sound.
 *
 * Keys: see help_lines[] below, or press h in the window.
 * Mouse: click to jump to that point (x position = time), double click for
 * fullscreen, wheel -/+10 s.
 */
#define _XOPEN_SOURCE 500           /* sys/ipc.h (MIT-SHM) on old uclibc */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/select.h>
#include <poll.h>
#include <sys/time.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>
#ifdef WITH_XSHM
#include <sys/ipc.h>
#include <sys/shm.h>
#include <X11/extensions/XShm.h>
#endif

#include <xvid.h>
#include "audio.h"

/* on-screen text: xbmfont's font tables and UTF-8 decoding */
#define XBMFONT_STATIC
#define XBMFONT_IMPLEMENTATION
#include "xbmfont.h"
#include "fonts/xbf_fixed_6x13.h"
#ifndef SMALL_FONTS
#include "fonts/xbf_fixed_10x20.h"
#endif

#ifndef WITH_MP2
#define MINIMP3_ONLY_MP3
#endif
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#ifdef WITH_MJPEG
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"
#endif

/* How much sound is kept queued in the device. More is safer against
 * stalls (window moves, slow X server), less makes pause/seek snappier. */
#ifndef AUDIO_TARGET_MS
#define AUDIO_TARGET_MS 500
#endif

/* ======================================================================
 * small helpers
 * ====================================================================== */

#ifndef CLOCK_MONOTONIC         /* old uclibc */
#define CLOCK_MONOTONIC CLOCK_REALTIME
#endif

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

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

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fprintf(stderr, "aviplay: out of memory\n");
        exit(1);
    }
    return q;
}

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

static double frame_pts(int i)
{
    return (double)i / avi.fps;
}

static double duration(void)
{
    return (double)avi.v.n / avi.fps;
}

/* ======================================================================
 * X11 output
 * ====================================================================== */

static struct {
    Display *dpy;
    Window   win;
    GC       gc;
    Visual  *vis;
    int      scr, depth, pb;        /* bytes per pixel: 2 or 4 */
    int      csp;                   /* Xvid output colour space */
    uint32_t white, black;          /* in the display's pixel format */
    Atom     wm_delete, net_wm_state, net_fullscreen, utf8, net_wm_name,
             net_wm_icon_name;

    int      ww, wh;                /* window size, = the picture's size */
    int      cfg_w, cfg_h;          /* size from the last ConfigureNotify; it
                                       becomes ww, wh in x_resize(), together
                                       with the new picture, never before */
    uint8_t *disp;                  /* window-sized picture */
    XImage  *img;
    int      rx, ry, rw, rh;        /* where the video goes in the window */
    int     *xtab;                  /* scaling: source x for each column */

    /* Decoding writes into dec_next; showing a frame swaps it with dec. So
     * dec always holds the picture on screen, and redrawing it (for the
     * on-screen text) never shows a frame decoded ahead of its time. */
    uint8_t *dec, *dec_next;
    int      have_pic;

    int      fs;                    /* fullscreen */
    int      ewmh_fs;               /* the window manager does fullscreen */
    int      save_x, save_y, save_w, save_h;   /* window before fullscreen */
    Cursor   blank;
    int      cursor_hidden;
    int      cursor_show;           /* wanted: 1 shown, 0 hidden */
    double   last_motion;

    /* At most one picture is on its way to the server. After it we send a
     * marker (a property change, or the MIT-SHM completion event) and send
     * the next picture only when the server has answered. */
    Atom     fence;
    int      pending;               /* a picture is with the server */
    double   pending_since;
    int      want_put;              /* the window needs repainting */
    int      strip_y;               /* XPutImage: next row to send, -1 = none */
    int      dirty;                 /* X.dec is newer than X.disp */
#ifdef WITH_XSHM
    int      shm;                   /* MIT-SHM in use */
    int      shm_event;
    XShmSegmentInfo shminfo;
#endif
} X;

/* The window manager supports EWMH fullscreen. */
static int x_wm_has_fullscreen(void)
{
    Atom type, *list;
    int fmt, ok = 0;
    unsigned long n, after, i;
    unsigned char *data = NULL;
    Atom supported = XInternAtom(X.dpy, "_NET_SUPPORTED", False);

    if (XGetWindowProperty(X.dpy, RootWindow(X.dpy, X.scr), supported, 0, 4096,
                           False, XA_ATOM, &type, &fmt, &n, &after, &data) == Success &&
        data && type == XA_ATOM && fmt == 32) {
        list = (Atom *)data;
        for (i = 0; i < n; i++)
            ok |= list[i] == X.net_fullscreen;
    }
    if (data)
        XFree(data);
    return ok;
}

/* Is our window fullscreen, as the window manager says? */
static int x_read_fullscreen(void)
{
    Atom type, *list;
    int fmt, on = 0;
    unsigned long n, after, i;
    unsigned char *data = NULL;

    if (XGetWindowProperty(X.dpy, X.win, X.net_wm_state, 0, 64, False, XA_ATOM,
                           &type, &fmt, &n, &after, &data) == Success &&
        data && type == XA_ATOM && fmt == 32) {
        list = (Atom *)data;
        for (i = 0; i < n; i++)
            on |= list[i] == X.net_fullscreen;
    }
    if (data)
        XFree(data);
    return on;
}

static void x_fullscreen(int on)
{
    if (on == X.fs)
        return;
    if (X.ewmh_fs) {
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage;
        ev.xclient.window = X.win;
        ev.xclient.message_type = X.net_wm_state;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = on ? 1 : 0;      /* _NET_WM_STATE_ADD/REMOVE */
        ev.xclient.data.l[1] = (long)X.net_fullscreen;
        ev.xclient.data.l[3] = 1;               /* from a normal application */
        XSendEvent(X.dpy, RootWindow(X.dpy, X.scr), False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    } else if (on) {
        /* no (EWMH) window manager: cover the screen ourselves */
        Window child;
        XTranslateCoordinates(X.dpy, X.win, RootWindow(X.dpy, X.scr), 0, 0,
                              &X.save_x, &X.save_y, &child);
        X.save_w = X.ww;
        X.save_h = X.wh;
        XMoveResizeWindow(X.dpy, X.win, 0, 0,
                          (unsigned)DisplayWidth(X.dpy, X.scr),
                          (unsigned)DisplayHeight(X.dpy, X.scr));
        XRaiseWindow(X.dpy, X.win);
    } else {
        XMoveResizeWindow(X.dpy, X.win, X.save_x, X.save_y,
                          (unsigned)X.save_w, (unsigned)X.save_h);
    }
    X.fs = on;
}

/* Window icon: drawn here instead of stored, a film frame with a play sign.
 * Returns the ARGB pixel at (x, y) of an n x n icon. */
static unsigned long icon_pixel(int x, int y, int n)
{
    int b = n / 8, h = n / 16 > 0 ? n / 16 : 1;     /* border, hole size */
    int fx = x * 64 / n, fy = y * 64 / n;          /* 64 x 64 design grid */

    if (fy < 2 || fy >= 62 || fx < 2 || fx >= 62)
        return 0;                                   /* transparent edge */
    if (fy < 12 || fy >= 52) {                      /* film strip */
        int hx = (x - b / 2) % (n / 4);
        int hy = fy < 12 ? y - n * 4 / 64 : y - n * 54 / 64;
        if (hx >= 0 && hx < 2 * h && hy >= 0 && hy < 2 * h)
            return 0xffd8d8d8;                      /* sprocket hole */
        return 0xff202020;
    }
    /* picture area: blue, with a white play triangle */
    if (fx >= 24 && fx < 44) {
        int half = (44 - fx) / 2 + 1, cy = 32;
        if (fy >= cy - half && fy < cy + half)
            return 0xffffffff;
    }
    return 0xff2a5a9a;
}

static void x_set_icon(void)
{
    static const int sizes[3] = { 16, 32, 48 };
    unsigned long *data;
    int i, x, y, k = 0, total = 0;

    for (i = 0; i < 3; i++)
        total += 2 + sizes[i] * sizes[i];
    data = xrealloc(NULL, (size_t)total * sizeof(unsigned long));
    for (i = 0; i < 3; i++) {
        int n = sizes[i];
        data[k++] = (unsigned long)n;
        data[k++] = (unsigned long)n;
        for (y = 0; y < n; y++)
            for (x = 0; x < n; x++)
                data[k++] = icon_pixel(x, y, n);
    }
    /* format 32 properties are passed as longs, also on 64-bit */
    XChangeProperty(X.dpy, X.win, XInternAtom(X.dpy, "_NET_WM_ICON", False),
                    XA_CARDINAL, 32, PropModeReplace, (unsigned char *)data, total);
    free(data);
}

/* File name in the title: plain for old window managers, UTF-8 (old 8-bit
 * names taken as Windows-1252) for EWMH ones. */
static void x_set_title(const char *path)
{
    const char *base = strrchr(path, '/');
    char t[600], u[1800];
    const unsigned char *p, *end;
    int k = 0;

    base = base ? base + 1 : path;
    snprintf(t, sizeof(t), "%s - aviplay", base);
    XStoreName(X.dpy, X.win, t);
    XSetIconName(X.dpy, X.win, base);

    p = (const unsigned char *)t;
    end = p + strlen(t);
    while (p < end && k < (int)sizeof(u) - 5) {
        unsigned long cp = xbf__next(&p, end);
        if (cp < 0x80) {
            u[k++] = (char)cp;
        } else if (cp < 0x800) {
            u[k++] = (char)(0xc0 | (cp >> 6));
            u[k++] = (char)(0x80 | (cp & 0x3f));
        } else if (cp < 0x10000) {
            u[k++] = (char)(0xe0 | (cp >> 12));
            u[k++] = (char)(0x80 | ((cp >> 6) & 0x3f));
            u[k++] = (char)(0x80 | (cp & 0x3f));
        } else {
            u[k++] = (char)(0xf0 | (cp >> 18));
            u[k++] = (char)(0x80 | ((cp >> 12) & 0x3f));
            u[k++] = (char)(0x80 | ((cp >> 6) & 0x3f));
            u[k++] = (char)(0x80 | (cp & 0x3f));
        }
    }
    XChangeProperty(X.dpy, X.win, X.net_wm_name, X.utf8, 8, PropModeReplace,
                    (unsigned char *)u, k);
    XChangeProperty(X.dpy, X.win, X.net_wm_icon_name, X.utf8, 8, PropModeReplace,
                    (unsigned char *)u + 0, k - 10 > 0 ? k - 10 : k);  /* without " - aviplay" */
}

/* An X error is reported, not fatal: Xlib's default handler would end the
 * program, which is too much for a player. (A lost connection still ends it.) */
static int x_error(Display *d, XErrorEvent *e)
{
    static int count;
    char msg[160];

    if (count++ < 5) {
        XGetErrorText(d, e->error_code, msg, sizeof(msg));
        fprintf(stderr, "aviplay: X error: %s (request %d.%d)\n", msg,
                e->request_code, e->minor_code);
    }
    return 0;
}

/* Open the display and find out its pixel format. */
static int x_init(void)
{
    XPixmapFormatValues *pf;
    int i, n, bpp = 0;

    X.dpy = XOpenDisplay(NULL);
    if (!X.dpy) {
        fprintf(stderr, "aviplay: cannot open X display\n");
        return -1;
    }
    XSetErrorHandler(x_error);
    X.scr = DefaultScreen(X.dpy);
    X.vis = DefaultVisual(X.dpy, X.scr);
    X.depth = DefaultDepth(X.dpy, X.scr);

    pf = XListPixmapFormats(X.dpy, &n);
    for (i = 0; pf && i < n; i++)
        if (pf[i].depth == X.depth)
            bpp = pf[i].bits_per_pixel;
    if (pf)
        XFree(pf);

    if (bpp == 32 && X.vis->red_mask == 0xff0000 &&
        X.vis->green_mask == 0xff00 && X.vis->blue_mask == 0xff) {
        X.pb = 4;
        X.csp = XVID_CSP_BGRA;
        X.white = 0xffffff;
    } else if (bpp == 16 && X.vis->red_mask == 0xf800 &&
               X.vis->green_mask == 0x7e0 && X.vis->blue_mask == 0x1f) {
        X.pb = 2;
        X.csp = XVID_CSP_RGB565;
        X.white = 0xffff;
    } else if (bpp == 16 && X.vis->red_mask == 0x7c00 &&
               X.vis->green_mask == 0x3e0 && X.vis->blue_mask == 0x1f) {
        X.pb = 2;
        X.csp = XVID_CSP_RGB555;
        X.white = 0x7fff;
    } else {
        fprintf(stderr, "aviplay: unsupported display (depth %d, %d bpp)\n",
                X.depth, bpp);
        return -1;
    }
    X.black = 0;
    X.wm_delete = XInternAtom(X.dpy, "WM_DELETE_WINDOW", False);
    X.net_wm_state = XInternAtom(X.dpy, "_NET_WM_STATE", False);
    X.net_fullscreen = XInternAtom(X.dpy, "_NET_WM_STATE_FULLSCREEN", False);
    X.utf8 = XInternAtom(X.dpy, "UTF8_STRING", False);
    X.net_wm_name = XInternAtom(X.dpy, "_NET_WM_NAME", False);
    X.net_wm_icon_name = XInternAtom(X.dpy, "_NET_WM_ICON_NAME", False);
    X.fence = XInternAtom(X.dpy, "_AVIPLAY_FENCE", False);
    X.strip_y = -1;
#ifdef WITH_XSHM
    if (XShmQueryExtension(X.dpy)) {
        X.shm = 1;
        X.shm_event = XShmGetEventBase(X.dpy) + ShmCompletion;
    }
#endif
    return 0;
}

static void x_open(int w, int h, int fullscreen)
{
    XSizeHints hints;
    XClassHint cls;
    char bits[1] = { 0 };
    Pixmap pm;
    XColor c;

    X.ewmh_fs = x_wm_has_fullscreen();
    if (fullscreen && !X.ewmh_fs) {
        X.save_x = X.save_y = 0;
        X.save_w = w;
        X.save_h = h;
        w = DisplayWidth(X.dpy, X.scr);
        h = DisplayHeight(X.dpy, X.scr);
    }
    X.ww = w;
    X.wh = h;
    X.win = XCreateSimpleWindow(X.dpy, RootWindow(X.dpy, X.scr), 0, 0,
                                (unsigned)w, (unsigned)h, 0,
                                BlackPixel(X.dpy, X.scr), BlackPixel(X.dpy, X.scr));
    /* No background: the server never clears the window to a colour before
     * we repaint it, so moving or uncovering it does not flicker. */
    XSetWindowBackgroundPixmap(X.dpy, X.win, None);
    XSelectInput(X.dpy, X.win, ExposureMask | KeyPressMask | ButtonPressMask |
                 StructureNotifyMask | PropertyChangeMask | PointerMotionMask);
    XSetWMProtocols(X.dpy, X.win, &X.wm_delete, 1);
    hints.flags = PMinSize;
    hints.min_width = 32;
    hints.min_height = 32;
    XSetWMNormalHints(X.dpy, X.win, &hints);
    cls.res_name = (char *)"aviplay";
    cls.res_class = (char *)"Aviplay";
    XSetClassHint(X.dpy, X.win, &cls);
    x_set_icon();
    if (fullscreen && X.ewmh_fs)      /* asked for before mapping */
        XChangeProperty(X.dpy, X.win, X.net_wm_state, XA_ATOM, 32, PropModeReplace,
                        (unsigned char *)&X.net_fullscreen, 1);
    X.fs = fullscreen;
    X.gc = DefaultGC(X.dpy, X.scr);

    pm = XCreateBitmapFromData(X.dpy, X.win, bits, 1, 1);
    memset(&c, 0, sizeof(c));
    X.blank = XCreatePixmapCursor(X.dpy, pm, pm, &c, &c, 0, 0);
    XFreePixmap(X.dpy, pm);
    X.last_motion = now_s();
    X.cursor_show = 1;

    XMapWindow(X.dpy, X.win);
}

static int x_writable(void);

/* Show or hide the pointer. Like every request that isn't urgent, it waits
 * while the X connection is full (a picture strip still with a frozen
 * server): Xlib would block on any write until the server reads again.
 * timers() tries again. */
static void x_show_cursor(int show)
{
    X.cursor_show = show;
    if (show == !X.cursor_hidden || !x_writable())
        return;
    if (show)
        XUndefineCursor(X.dpy, X.win);
    else
        XDefineCursor(X.dpy, X.win, X.blank);
    X.cursor_hidden = !show;
}

#ifdef WITH_XSHM
static int shm_failed, shm_major;
static int (*shm_old_handler)(Display *, XErrorEvent *);
static int shm_error(Display *d, XErrorEvent *e)
{
    if (e->request_code == shm_major && e->minor_code == 1) {  /* ShmAttach */
        shm_failed = 1;             /* e.g. a display on another machine */
        return 0;
    }
    return shm_old_handler(d, e);   /* not ours: the usual handling */
}

static void shm_free(void)
{
    if (!X.shminfo.shmaddr)
        return;
    XShmDetach(X.dpy, &X.shminfo);
    shmdt(X.shminfo.shmaddr);
    X.shminfo.shmaddr = NULL;
    X.disp = NULL;
}

/* Put the window picture in shared memory. 0 if that is not possible
 * (e.g. a display on another machine). */
static int shm_create(void)
{
    size_t size = (size_t)X.ww * X.wh * X.pb;
    int (*old)(Display *, XErrorEvent *);

    X.img = XShmCreateImage(X.dpy, X.vis, (unsigned)X.depth, ZPixmap, NULL,
                            &X.shminfo, (unsigned)X.ww, (unsigned)X.wh);
    if (!X.img)
        return 0;
    X.shminfo.shmid = shmget(IPC_PRIVATE, size, IPC_CREAT | 0600);
    if (X.shminfo.shmid < 0)
        goto fail;
    X.shminfo.shmaddr = shmat(X.shminfo.shmid, NULL, 0);
    shmctl(X.shminfo.shmid, IPC_RMID, NULL);    /* freed at the last detach */
    if (X.shminfo.shmaddr == (char *)-1) {
        X.shminfo.shmaddr = NULL;
        goto fail;
    }
    X.shminfo.readOnly = True;
    shm_failed = 0;
    {
        int ev, err;
        XQueryExtension(X.dpy, "MIT-SHM", &shm_major, &ev, &err);
    }
    XSync(X.dpy, False);            /* earlier requests' errors: not ours */
    old = shm_old_handler = XSetErrorHandler(shm_error);
    XShmAttach(X.dpy, &X.shminfo);
    XSync(X.dpy, False);
    XSetErrorHandler(old);
    if (shm_failed) {
        shmdt(X.shminfo.shmaddr);
        X.shminfo.shmaddr = NULL;
        goto fail;
    }
    X.img->data = X.shminfo.shmaddr;
    X.disp = (uint8_t *)X.shminfo.shmaddr;
    memset(X.disp, 0, size);                    /* black borders */
    return 1;
fail:
    X.img->data = NULL;
    XDestroyImage(X.img);
    X.img = NULL;
    return 0;
}
#endif

static double display_aspect(void);

/* Where the video goes in the window: keep the aspect ratio, centre it. */
static void x_layout(void)
{
    double dar = display_aspect();
    int i;

    X.rw = X.ww;
    X.rh = (int)(X.ww / dar + 0.5);
    if (X.rh > X.wh) {
        X.rh = X.wh;
        X.rw = (int)(X.wh * dar + 0.5);
    }
    if (X.rw < 1) X.rw = 1;
    if (X.rh < 1) X.rh = 1;
    if (X.rw > X.ww) X.rw = X.ww;
    X.rx = (X.ww - X.rw) / 2;
    X.ry = (X.wh - X.rh) / 2;

    X.xtab = xrealloc(X.xtab, (size_t)X.rw * sizeof(int));
    for (i = 0; i < X.rw; i++)
        X.xtab[i] = (int)((long)i * avi.width / X.rw);
    if (X.disp)
        memset(X.disp, 0, (size_t)X.ww * X.wh * X.pb);   /* black borders */
}

/* (Re)allocate the window-sized picture and work out the scaling. */
static void x_resize(void)
{
    if (X.img) {
#ifdef WITH_XSHM
        if (X.shm) {
            /* the server may still be reading the old picture */
            if (X.pending)
                XSync(X.dpy, False);
            X.pending = 0;
            shm_free();
        }
#endif
        X.img->data = NULL;         /* X.disp is ours */
        XDestroyImage(X.img);
        X.img = NULL;
    }
    if (X.strip_y >= 0 && X.pending) {
        X.strip_y = -1;             /* half sent: send the new size again */
        X.pending = 0;
    }
#ifdef WITH_XSHM
    if (X.shm && !shm_create()) {
        fprintf(stderr, "aviplay: MIT-SHM not usable, using XPutImage\n");
        X.shm = 0;
    }
    if (!X.shm)
#endif
    {
        X.disp = xrealloc(X.disp, (size_t)X.ww * X.wh * X.pb);
        X.img = XCreateImage(X.dpy, X.vis, (unsigned)X.depth, ZPixmap, 0,
                             (char *)X.disp, (unsigned)X.ww, (unsigned)X.wh,
                             X.pb == 4 ? 32 : 16, X.ww * X.pb);
    }
    if (!X.img) {
        fprintf(stderr, "aviplay: XCreateImage failed\n");
        exit(1);
    }
    X.img->byte_order = LSBFirst;   /* our pixels; Xlib swaps if needed */
    x_layout();
}

/* Scale the decoded picture into the window picture. */
static void x_render(void)
{
    int y, x, sstride = avi.width * X.pb, dstride = X.ww * X.pb;

    for (y = 0; y < X.rh; y++) {
        const uint8_t *s = X.dec + (size_t)((long)y * avi.height / X.rh) * sstride;
        uint8_t *d = X.disp + (size_t)(X.ry + y) * dstride + (size_t)X.rx * X.pb;
        if (X.rw == avi.width) {
            memcpy(d, s, (size_t)X.rw * X.pb);
        } else if (X.pb == 4) {
            const uint32_t *s4 = (const uint32_t *)s;
            uint32_t *d4 = (uint32_t *)d;
            for (x = 0; x < X.rw; x++)
                d4[x] = s4[X.xtab[x]];
        } else {
            const uint16_t *s2 = (const uint16_t *)s;
            uint16_t *d2 = (uint16_t *)d;
            for (x = 0; x < X.rw; x++)
                d2[x] = s2[X.xtab[x]];
        }
    }
}

static void osd_render(void);
static void osd_erase(void);

/* The X connection can take more data without blocking. */
static int x_writable(void)
{
    struct pollfd pf;
    pf.fd = ConnectionNumber(X.dpy);
    pf.events = POLLOUT;
    pf.revents = 0;
    return poll(&pf, 1, 0) > 0 && (pf.revents & POLLOUT);
}

/* XPutImage: send the picture in strips of about 32 KB, each only when the
 * connection has room for it, so a server that stops reading (a frozen
 * server during a window move) never blocks us. The marker follows the
 * last strip. */
static void x_pump(void)
{
    int rows = 32768 / (X.ww * X.pb);

    if (rows < 1)
        rows = 1;
    while (X.strip_y >= 0 && x_writable()) {
        int n = X.wh - X.strip_y < rows ? X.wh - X.strip_y : rows;
        XPutImage(X.dpy, X.win, X.gc, X.img, 0, X.strip_y, 0, X.strip_y,
                  (unsigned)X.ww, (unsigned)n);
        X.strip_y += n;
        if (X.strip_y >= X.wh) {
            XChangeProperty(X.dpy, X.win, X.fence, XA_INTEGER, 8,
                            PropModeReplace, (const unsigned char *)"", 0);
            X.strip_y = -1;
        }
        XFlush(X.dpy);
    }
}

/* Send the window picture, followed by the marker. Never waits. */
static void x_send(void)
{
    if (X.dirty) {
        osd_erase();                /* rows the last message box covered */
        if (X.have_pic)
            x_render();
        osd_render();               /* text goes into the picture */
        X.dirty = 0;
    }
    X.pending = 1;
    X.pending_since = now_s();
    X.want_put = 0;
#ifdef WITH_XSHM
    if (X.shm) {
        /* a few bytes: the server reads the picture from shared memory */
        XShmPutImage(X.dpy, X.win, X.gc, X.img, 0, 0, 0, 0,
                     (unsigned)X.ww, (unsigned)X.wh, True);
        XFlush(X.dpy);
        return;
    }
#endif
    X.strip_y = 0;
    x_pump();
}

/* Show the window picture: now, or when the server is ready for it.
 * redraw: build it again from X.dec and the on-screen text. */
static void x_show(int redraw)
{
    if (redraw)
        X.dirty = 1;
    X.want_put = 1;
    if (!X.pending)
        x_send();
}

/* The server has dealt with the last picture. */
static void x_done(void)
{
    X.pending = 0;
    if (X.want_put || X.dirty)
        x_send();
}

/* ======================================================================
 * on-screen text, drawn into the picture before it is sent
 * ====================================================================== */

enum { OSD_NONE, OSD_TEXT, OSD_TIME, OSD_VOLUME };

static struct {
    int    kind;                    /* message shown now (OSD_*) */
    char   text[300];
    double until;                   /* wall time it goes away; 0 = stays */
    int    time_on;                 /* 'o': always show the time */
    int    help;                    /* help screen shown */
    int    y0, y1;                  /* rows used by the last message box */
    const xbf_font *font;
    int    scale, for_h;            /* font chosen for window height for_h */
} O;

static const xbf_font *const osd_fonts[] = {
    &xbf_fixed_6x13,
#ifndef SMALL_FONTS
    &xbf_fixed_10x20,
#endif
};

static void osd_pick_font(int line_px)
{
    if (line_px < 13)
        line_px = 13;
    O.font = xbf_pick(osd_fonts, (int)(sizeof(osd_fonts) / sizeof(osd_fonts[0])),
                      line_px, &O.scale);
}

static void put_px(int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= X.ww || y >= X.wh)
        return;
    if (X.pb == 4)
        ((uint32_t *)X.disp)[(size_t)y * X.ww + x] = c;
    else
        ((uint16_t *)X.disp)[(size_t)y * X.ww + x] = (uint16_t)c;
}

static void fill(int x0, int y0, int w, int h, uint32_t c)
{
    int x, y;
    for (y = y0; y < y0 + h; y++)
        for (x = x0; x < x0 + w; x++)
            put_px(x, y, c);
}

/* Darken a rectangle to about a third, so text on it is easy to read. */
static void shade(int x0, int y0, int w, int h)
{
    int x, y;

    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > X.ww) w = X.ww - x0;
    if (y0 + h > X.wh) h = X.wh - y0;
    for (y = y0; y < y0 + h; y++) {
        if (X.pb == 4) {
            uint32_t *p = (uint32_t *)X.disp + (size_t)y * X.ww + x0;
            for (x = 0; x < w; x++)
                p[x] = (p[x] >> 2) & 0x3f3f3f;
        } else {
            uint16_t *p = (uint16_t *)X.disp + (size_t)y * X.ww + x0;
            uint16_t m = X.csp == XVID_CSP_RGB565 ? 0x39e7 : 0x1ce7;
            for (x = 0; x < w; x++)
                p[x] = (uint16_t)((p[x] >> 2) & m);
        }
    }
}

static int text_width(const char *s)
{
    return xbf_strlen(s) * O.font->width * O.scale;
}

/* Draw UTF-8 text with its top-left corner at (x, y). */
static void draw_text(int x, int y, const char *s, uint32_t c)
{
    const xbf_font *f = O.font;
    const unsigned char *p = (const unsigned char *)s, *end = p + strlen(s);
    int bpr = (f->width + 7) / 8, sc = O.scale;

    while (p < end) {
        int g = xbf__index(f, xbf__next(&p, end)), r, col;
        if (g >= 0)
            for (r = 0; r < f->height; r++) {
                const unsigned char *row = f->bits + ((size_t)g * f->height + r) * bpr;
                for (col = 0; col < f->width; col++)
                    if (row[col >> 3] & (0x80 >> (col & 7)))
                        fill(x + col * sc, y + r * sc, sc, sc, c);
            }
        x += f->width * sc;
    }
}

static void fmt_time(char *b, size_t n, double t)
{
    int s = t > 0 ? (int)t : 0;
    if (duration() >= 3600)
        snprintf(b, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        snprintf(b, n, "%d:%02d", s / 60, s % 60);
}

static double position(void);
static int  paused(void);
static int  volume(void);

/* Show a message for a while (seconds; 0 = until replaced). */
static void osd_show(int kind, const char *text, double seconds)
{
    O.kind = kind;
    snprintf(O.text, sizeof(O.text), "%s", text ? text : "");
    O.until = seconds > 0 ? now_s() + seconds : 0;
    x_show(1);
}

static void osd_erase(void)
{
    /* The window may have shrunk since those rows were drawn: stay inside
     * the current picture. */
    if (O.y1 > X.wh)
        O.y1 = X.wh;
    if (O.y0 < 0)
        O.y0 = 0;
    if (O.y1 > O.y0)
        memset(X.disp + (size_t)O.y0 * X.ww * X.pb, 0,
               (size_t)(O.y1 - O.y0) * X.ww * X.pb);
    O.y0 = O.y1 = 0;
}

static const char *const help_lines[] = {
    "aviplay",
    "",
    "space, p      pause / play",
    ".             next frame (when paused)",
    "left, right   back / forward 10 s",
    "down, up      back / forward 1 min",
    "pgdn, pgup    back / forward 10 min",
    "home          start of the file",
    "click         jump there (wheel: 10 s)",
    "+ -   9 0     volume",
    "m             mute",
    "f, dbl-click  fullscreen",
    "a             aspect: auto, 4:3, 16:9",
    "o             show the time",
    "n, b          next / previous file",
    "h, F1         this help",
    "q             quit",
};

static void osd_help(void)
{
    int n = (int)(sizeof(help_lines) / sizeof(help_lines[0])), i, w = 0, lh, x, y;

    osd_pick_font(X.wh / (n + 4));
    lh = O.font->height * O.scale;
    /* The help covers the black borders too: clear the whole window when
     * it goes away, not only the video (see osd_erase()). */
    O.y0 = 0;
    O.y1 = X.wh;
    for (i = 0; i < n; i++)
        if (text_width(help_lines[i]) > w)
            w = text_width(help_lines[i]);
    shade(0, 0, X.ww, X.wh);
    x = (X.ww - w) / 2;
    y = (X.wh - n * lh) / 2;
    for (i = 0; i < n; i++)
        draw_text(x, y + i * lh, help_lines[i], X.white);
}

/* Put the current message (and the help screen) into the window picture. */
static void osd_render(void)
{
    char line[400], a[32], b[32];
    int kind = O.kind, bar = 0, m, lh, w, x, y, bw = 0, bh;
    double frac = 0;

    if (O.help) {
        osd_help();
        return;
    }
    if (kind == OSD_NONE && (O.time_on || paused()))
        kind = OSD_TIME;
    if (kind == OSD_NONE)
        return;

    osd_pick_font(X.wh / 24);
    lh = O.font->height * O.scale;
    m = lh / 2;

    switch (kind) {
    case OSD_TIME:
        fmt_time(a, sizeof(a), position());
        fmt_time(b, sizeof(b), duration());
        snprintf(line, sizeof(line), "%s %s / %s", paused() ? "||" : "\xe2\x96\xb6", a, b);
        frac = duration() > 0 ? position() / duration() : 0;
        bar = 1;
        break;
    case OSD_VOLUME:
        snprintf(line, sizeof(line), "Volume %d%%", volume());
        frac = volume() / 100.0;
        bar = 1;
        break;
    default:
        snprintf(line, sizeof(line), "%s", O.text);
        break;
    }

    w = text_width(line);
    bh = bar ? lh / 2 : 0;
    if (bar) {
        bw = X.ww / 3 > w ? X.ww / 3 : w;
        if (bw > X.ww - 4 * m)
            bw = X.ww - 4 * m;
        if (w < bw)
            w = bw;
    }
    if (w > X.ww - 4 * m)
        w = X.ww - 4 * m;
    x = 2 * m;
    y = 2 * m;
    shade(x - m, y - m / 2, w + 2 * m, lh + (bar ? bh + m : 0) + m);
    O.y0 = y - m / 2 < 0 ? 0 : y - m / 2;
    O.y1 = y + lh + (bar ? bh + m : 0) + m;
    if (O.y1 > X.wh) O.y1 = X.wh;
    draw_text(x, y, line, X.white);
    if (bar) {
        int by = y + lh + m / 2, t = O.scale;
        if (frac < 0) frac = 0;
        if (frac > 1) frac = 1;
        fill(x, by, bw, t, X.white);                 /* outline */
        fill(x, by + bh - t, bw, t, X.white);
        fill(x, by, t, bh, X.white);
        fill(x + bw - t, by, t, bh, X.white);
        fill(x, by, (int)(bw * frac), bh, X.white);  /* done part */
    }
}

/* ======================================================================
 * video decoding
 * ====================================================================== */

static struct {
    void    *xvid;
    uint8_t *buf;                   /* compressed frame (+ padding) */
    int      next;                  /* next chunk to decode */
    int      have;                  /* a decoded frame is waiting */
    int      pic;                   /* ... and it changed the picture */
    double   pts;                   /* ... its time */
    int      discont;               /* first decode after a jump */
    int      preview;               /* show the next frame at once */
    double   last_shown;            /* wall time */
    int      par_w, par_h;          /* pixel aspect from the stream */
    int      aspect;                /* 0 auto, 1 4:3, 2 16:9 */
} V;

/* Width / height of the picture as it should be seen. */
static double display_aspect(void)
{
    double w = avi.width, h = avi.height;

    if (V.aspect == 1)
        return 4.0 / 3.0;
    if (V.aspect == 2)
        return 16.0 / 9.0;
    if (V.par_w > 0 && V.par_h > 0 && V.par_w != V.par_h)
        return w * V.par_w / (h * V.par_h);
    if (avi.ar_x > 0 && avi.ar_y > 0) {
        double a = (double)avi.ar_x / avi.ar_y;
        if (a > 0.5 && a < 4)
            return a;
    }
    return w / h;
}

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
    if (pw != V.par_w || ph != V.par_h) {
        V.par_w = pw;
        V.par_h = ph;
        if (X.img) {
            x_layout();
            X.dirty = 1;
        }
    }
}

/* The stream says the picture has another size than the AVI header. */
static void video_set_size(int w, int h)
{
    if (w <= 0 || h <= 0 || (w == avi.width && h == avi.height))
        return;
    fprintf(stderr, "aviplay: picture is %dx%d (header said %dx%d)\n",
            w, h, avi.width, avi.height);
    avi.width = w;
    avi.height = h;
    if (X.dec) {
        X.dec = xrealloc(X.dec, (size_t)w * h * X.pb);
        X.dec_next = xrealloc(X.dec_next, (size_t)w * h * X.pb);
        memset(X.dec, 0, (size_t)w * h * X.pb);
        memset(X.dec_next, 0, (size_t)w * h * X.pb);
    }
    if (X.img)
        x_layout();
}

#ifdef WITH_MJPEG
static int mjpeg_decode(const uint8_t *bs, int len)
{
    int w, h, n, x, y;
    uint8_t *rgb = stbi_load_from_memory(bs, len, &w, &h, &n, 3);

    if (!rgb)
        return 0;
    if (w != avi.width || h != avi.height)
        video_set_size(w, h);
    if (!X.dec_next) {
        stbi_image_free(rgb);
        return 0;
    }
    for (y = 0; y < h; y++) {
        const uint8_t *s = rgb + (size_t)y * w * 3;
        uint8_t *d = X.dec_next + (size_t)y * w * X.pb;
        for (x = 0; x < w; x++, s += 3) {
            if (X.pb == 4) {
                d[4 * x] = s[2];
                d[4 * x + 1] = s[1];
                d[4 * x + 2] = s[0];
                d[4 * x + 3] = 0;
            } else if (X.csp == XVID_CSP_RGB565) {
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

/* Decode video chunk i into X.dec_next. Returns 1 if it holds a new picture.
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
        if (X.dec_next) {
            fr.output.plane[0] = X.dec_next;
            fr.output.stride[0] = avi.width * X.pb;
            fr.output.csp = X.csp;
        } else {
            fr.output.csp = XVID_CSP_NULL;
        }

        used = xvid_decore(V.xvid, XVID_DEC_DECODE, &fr, &st);
        if (used < 0)
            break;
        if (st.type == XVID_TYPE_VOL) {
            video_set_size(st.data.vol.width, st.data.vol.height);
            video_set_par(st.data.vol.par, st.data.vol.par_width,
                          st.data.vol.par_height);
        } else if (st.type > 0) {
            got = X.dec_next != NULL;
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
    dc.width = avi.width;
    dc.height = avi.height;
    if (xvid_decore(NULL, XVID_DEC_CREATE, &dc, NULL) < 0) {
        fprintf(stderr, "aviplay: cannot create Xvid decoder\n");
        return -1;
    }
    V.xvid = dc.handle;
    /* Read the stream headers (VOL) of the first frame: the real picture
     * size and pixel aspect, and in case the file has them only there. */
    video_decode(0);
    return 0;
}

/* The picture buffers; the display's pixel format is known by now. */
static void video_alloc(void)
{
    size_t n = (size_t)avi.width * avi.height * X.pb;
    X.dec = xrealloc(X.dec, n);
    X.dec_next = xrealloc(X.dec_next, n);
    memset(X.dec, 0, n);
    memset(X.dec_next, 0, n);
    X.have_pic = 0;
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
 * Returns the frame to show first; frames before it are decoded silently. */
static int video_seek(double t, double from)
{
    int f = (int)(t * avi.fps + 1e-6), cur = (int)(from * avi.fps), k;

    if (f >= avi.v.n) f = avi.v.n - 1;
    if (f < 0) f = 0;
    k = f;
    while (k > 0 && !video_is_key(k))
        k--;
    V.next = k;
    V.have = 0;
    V.discont = 1;
    /* Jumping forward must not land before where we are. */
    if (t > from && f <= cur) {
        int j;
        for (j = cur + 1; j < avi.v.n; j++)
            if (video_is_key(j)) {
                V.next = j;
                return j;
            }
    }
    return f;
}

/* Decode up to (not including) frame f without showing anything. */
static void video_skip_to(int f)
{
    while (V.next < f) {
        video_decode(V.next);
        V.next++;
    }
}

/* ======================================================================
 * audio
 * ====================================================================== */

#define PCM_MAX 4608                /* frames held in A.pcm */

static struct {
    int      enabled;               /* the file has playable sound */
    int      open;                  /* device open */
    enum audio_backend backend;     /* reused when reopening */
    int      rate;
    int      muted;
    int      volume;                /* 0..100 % */
    int      gain;                  /* applied now, in 1/32768; moves to the
                                       volume's gain over about 10 ms */

    int      next;                  /* next audio chunk */
    int      eof;
    int64_t  wr;                    /* stream sample of the next sample written */
    int64_t  skip;                  /* decoded samples still to discard */
    int64_t  dev_written;           /* since the device was opened */
    double   open_time;
    double   start_pts;
    int      started;               /* the device has begun to play */
    int      target;                /* frames to keep queued */

    mp3dec_t mp3;
    uint8_t *in;                    /* compressed input */
    int      in_len, in_cap;
    int16_t *pcm;                   /* decoded, stereo */
    int      pcm_len, pcm_pos, pcm_cap;
} A;

static const int16_t silence[2 * 1024];
static int16_t scaled[2 * 1024];

/* Volume as a gain in 1/32768: squared, so the steps sound even. */
static int volume_gain(void)
{
    return A.volume * A.volume * 32768 / 10000;
}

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

static int audio_queued(void)
{
    int q = audio_queued_frames();
    if (q < 0) {        /* backend can't tell: assume it plays in real time */
        double played = (now_s() - A.open_time) * A.rate;
        q = (int)((double)A.dev_written - played);
        if (q < 0)
            q = 0;
    }
    return q;
}

/* Time of the sound being heard now. */
static double audio_clock(void)
{
    double q = audio_queued();
    return ((double)A.wr - q) / A.rate;
}

/* Keep about AUDIO_TARGET_MS of sound queued, without blocking for long. */
static void audio_fill(void)
{
    int target;

    if (!A.open)
        return;
    target = A.target;

    for (;;) {
        int n;
        double t0;

        if (A.pcm_pos >= A.pcm_len && !audio_decode_more()) {
            A.eof = 1;
            return;
        }
        n = A.pcm_len - A.pcm_pos;
        if (A.skip > 0) {
            if (n > A.skip)
                n = (int)A.skip;
            A.pcm_pos += n;
            A.skip -= n;
            continue;
        }
        if (audio_queued() >= target)
            return;
        if (n > 1024)
            n = 1024;
        t0 = now_s();
        {
            const int16_t *src = A.muted ? silence : A.pcm + 2 * A.pcm_pos;
            int g = volume_gain();
            /* A new volume is applied to the sound written from now on
             * (heard once the queue ahead of it has played), ramped so
             * the step doesn't click. */
            if (!A.muted && (g != 32768 || A.gain != 32768)) {
                int k;
                for (k = 0; k < n; k++) {
                    if (A.gain < g)
                        A.gain = A.gain + 68 < g ? A.gain + 68 : g;
                    else if (A.gain > g)
                        A.gain = A.gain - 68 > g ? A.gain - 68 : g;
                    scaled[2 * k] = (int16_t)((src[2 * k] * A.gain) >> 15);
                    scaled[2 * k + 1] = (int16_t)((src[2 * k + 1] * A.gain) >> 15);
                }
                src = scaled;
            }
            if (audio_write(src, n) < 0) {
                fprintf(stderr, "aviplay: sound device failed, continuing without sound\n");
                audio_drop();
                A.open = A.enabled = 0;
                return;
            }
        }
        A.pcm_pos += n;
        A.wr += n;
        A.dev_written += n;
        if (now_s() - t0 > 0.004) {
            /* The device holds less than we aimed for: aim lower, so that
             * writing (up to 1024 frames) rarely waits for it again. But
             * never below one whole fragment plus a margin: some OSS
             * drivers play only whole fragments, and a queue kept smaller
             * than that would leave a part-filled one waiting forever. */
            int frag = audio_fragment_frames();
            int full = audio_queued() - 1024;
            int lowest = frag + 2048;
            if (full < lowest)
                full = lowest;
            if (full < A.target)
                A.target = full;
            return;
        }
    }
}

/* Position the sound at time t (sample exact). */
static void audio_seek(double t)
{
    int64_t s = (int64_t)(t * avi.a_srate + 0.5);
    int lo = 0, hi = avi.a.n - 1;

    while (lo < hi) {               /* last chunk starting at or before s */
        int mid = (lo + hi + 1) / 2;
        if (avi.a_start[mid] <= s) lo = mid;
        else hi = mid - 1;
    }
    A.next = lo;
    A.wr = s;
    A.skip = avi.a.n ? s - avi.a_start[lo] : 0;
    if (A.skip < 0)
        A.skip = 0;
    A.eof = 0;
    A.in_len = A.pcm_len = A.pcm_pos = 0;
    mp3dec_init(&A.mp3);
}

/* Throw away what is queued and start the sound again at time t. */
static void audio_restart(double t, int open)
{
    if (A.open) {
        audio_drop();
        A.open = 0;
    }
    if (!A.enabled)
        return;
    audio_seek(t);
    if (!open)
        return;

    if ((A.backend != AUDIO_BACKEND_NONE
             ? audio_init_backend(A.backend, A.rate, 2)
             : audio_init(A.rate, 2)) != 0) {
        fprintf(stderr, "aviplay: no sound device, playing without sound\n");
        A.enabled = 0;
        return;
    }
    A.backend = audio_get_backend();
    A.open = 1;
    A.open_time = now_s();
    A.dev_written = 0;
    A.start_pts = t;
    A.started = 0;
    A.target = A.rate * AUDIO_TARGET_MS / 1000 + audio_fragment_frames();
    A.gain = volume_gain();
}

static void audio_close_stream(void)
{
    if (A.open)
        audio_drop();
    A.open = A.enabled = 0;
    free(A.in);
    free(A.pcm);
    A.in = NULL;
    A.pcm = NULL;
}

static int audio_init_stream(void)
{
    if (avi.acodec == AC_NONE || !avi.a.n)
        return 0;
    A.enabled = 1;
    A.rate = avi.a_srate;
    A.in_cap = 16384 + (int)avi.a.max;
    A.in = xrealloc(NULL, (size_t)A.in_cap);
    A.pcm_cap = PCM_MAX;
    A.pcm = xrealloc(NULL, (size_t)PCM_MAX * 2 * sizeof(int16_t));
    return 1;
}

/* ======================================================================
 * clock
 * ====================================================================== */

static struct {
    double pts, wall;               /* the clock read pts at wall time */
    double last;
} C;

static double clock_now(void)
{
    return C.pts + (now_s() - C.wall);
}

static void clock_set(double pts)
{
    C.pts = pts;
    C.wall = C.last = now_s();
}

/* Follow the sound card: small differences are smoothed, big ones are
 * taken at once. OSS reports the queue in whole fragments and never too
 * little, so its readings are a lower bound of the real time: there the
 * clock follows the highest readings and only slowly moves down. A reading
 * is exact just after the queue drops a fragment, which is before we top
 * it up again, so this runs before audio_fill(). */
static void clock_sync(void)
{
    double t, a, e, k;

    if (!A.open || (A.eof && audio_queued() == 0))
        return;                     /* no sound: the clock runs freely */
    t = now_s();
    a = audio_clock();
    if (!A.started) {
        /* hold the picture until the sound has really started */
        if (a > A.start_pts + 0.001 || t - A.open_time > 0.5)
            A.started = 1;
        else {
            clock_set(A.start_pts);
            return;
        }
    }
    e = a - (C.pts + t - C.wall);
    if (A.backend == AUDIO_BACKEND_OSS) {
        double frag = (double)audio_fragment_frames() / A.rate;
        if (e > 0.2 || e < -(frag + 0.2)) {
            C.pts = a;
            C.wall = t;
        } else if (e > 0) {
            C.pts += e;
        } else {
            k = (t - C.last) / 4.0;
            C.pts += e * (k > 1 ? 1 : k);
        }
    } else if (fabs(e) > 0.2) {
        C.pts = a;
        C.wall = t;
    } else {
        k = (t - C.last) / 0.3;
        C.pts += e * (k > 1 ? 1 : k);
    }
    C.last = t;
}

#ifdef AVIPLAY_TRACE
/* test builds: the simulated sound device tells what is really heard */
extern int audio_sim_true_queued(void) __attribute__((weak));
#endif

/* ======================================================================
 * player
 * ====================================================================== */

enum { END_NEXT, END_PREV, END_QUIT };

static struct {
    const char *name;
    int    index, count;            /* file number in the list */
    int    quit, end;               /* end: END_* when leaving this file */
    int    paused;
    double pause_pts;               /* position while paused */
    int    seek_req;
    double seek_to, seek_from;
    int    need_put;
    double click_at, last_click;    /* single click waits: double click? */
    int    click_x, click_y;
    double last_ss;                 /* screen saver last reset */
} P;

static double position(void)
{
    if (P.seek_req)
        return P.seek_to;
    return P.paused ? P.pause_pts : clock_now();
}

static int paused(void) { return P.paused; }
static int volume(void) { return A.volume; }

static void request_seek(double t)
{
    if (!P.seek_req)
        P.seek_from = position();
    if (t < 0) t = 0;
    if (t > duration()) t = duration();
    P.seek_to = t;
    P.seek_req = 1;
    osd_show(OSD_TIME, NULL, 1.5);
}

static void do_seek(void)
{
    int f = video_seek(P.seek_to, P.seek_from);
    double pts = frame_pts(f);
#ifdef AVIPLAY_TRACE
    double t0 = now_s();
    int k = V.next;
#endif

    video_skip_to(f);
#ifdef AVIPLAY_TRACE
    fprintf(stderr, "TRACE seek %.3f -> frame %d (key %d, %.1f ms)\n",
            P.seek_to, f, k, (now_s() - t0) * 1000);
#endif

    P.seek_req = 0;
    V.preview = 1;
    if (P.paused) {
        P.pause_pts = pts;
    } else {
        audio_restart(pts, 1);
        clock_set(pts);
    }
}

static void toggle_pause(void)
{
    if (!P.paused) {
        P.pause_pts = clock_now();
        if (A.open) {
            audio_drop();
            A.open = 0;
        }
        P.paused = 1;
        O.kind = OSD_NONE;          /* paused: the time stays on screen */
        x_show(1);
    } else {
        P.paused = 0;
        audio_restart(P.pause_pts, 1);
        clock_set(P.pause_pts);
        osd_show(OSD_TIME, NULL, 1.5);
    }
}

static void toggle_mute(void)
{
    A.muted = !A.muted;
    if (A.open) {                   /* make it heard at once */
        double pts = clock_now();
        audio_restart(pts, 1);
        clock_set(pts);
    }
    if (A.muted)
        osd_show(OSD_TEXT, "Mute", 1.5);
    else
        osd_show(OSD_VOLUME, NULL, 1.5);
}

static void change_volume(int step)
{
    A.volume += step;
    if (A.volume < 0) A.volume = 0;
    if (A.volume > 100) A.volume = 100;
    /* No restart: the new volume flows in with the sound written from now
     * on, without a break. Only leaving mute restarts, so that is instant. */
    if (A.muted)
        toggle_mute();
    else
        osd_show(OSD_VOLUME, NULL, 1.5);
}

static void cycle_aspect(void)
{
    static const char *const names[3] = { "auto", "4:3", "16:9" };
    char t[64];

    V.aspect = (V.aspect + 1) % 3;
    x_layout();
    snprintf(t, sizeof(t), "Aspect: %s", names[V.aspect]);
    osd_show(OSD_TEXT, t, 1.5);
}

static void present(void)
{
    uint8_t *t;
#ifdef AVIPLAY_TRACE
    if (A.open && audio_sim_true_queued)
        fprintf(stderr, "TRACE pts=%.4f clock=%.4f heard=%.4f\n", V.pts,
                clock_now(), (double)(A.wr - audio_sim_true_queued()) / A.rate);
    else
        fprintf(stderr, "TRACE pts=%.4f clock=%.4f\n", V.pts, clock_now());
#endif
    t = X.dec;                      /* the new picture is now the shown one */
    X.dec = X.dec_next;
    X.dec_next = t;
    X.have_pic = 1;
    x_show(1);
    V.last_shown = now_s();
}

/* '.' while paused: show the next frame. */
static void step_frame(void)
{
    if (!P.paused)
        toggle_pause();
    while (!V.have && V.next < avi.v.n) {
        V.pts = frame_pts(V.next);
        V.pic = video_decode(V.next);
        V.next++;
        V.have = V.pic;             /* skip frames that change nothing */
    }
    if (V.have) {
        present();
        P.pause_pts = V.pts;
        V.have = 0;
    }
}

static void key(KeySym ks)
{
    if (ks >= XK_A && ks <= XK_Z)
        ks += XK_a - XK_A;
    switch (ks) {
    case XK_q:
        P.quit = 1;
        P.end = END_QUIT;
        break;
    case XK_Escape:                 /* close help, leave fullscreen, quit */
        if (O.help) {
            O.help = 0;
            x_show(1);
        } else if (X.fs) {
            x_fullscreen(0);
        } else {
            P.quit = 1;
            P.end = END_QUIT;
        }
        break;
    case XK_space: case XK_p:          toggle_pause(); break;
    case XK_period:                    step_frame(); break;
    case XK_m:                         toggle_mute(); break;
    case XK_plus: case XK_equal: case XK_KP_Add: case XK_0:
        change_volume(5);
        break;
    case XK_minus: case XK_KP_Subtract: case XK_9:
        change_volume(-5);
        break;
    case XK_f:                         x_fullscreen(!X.fs); break;
    case XK_a:                         cycle_aspect(); break;
    case XK_o:
        O.time_on = !O.time_on;
        O.kind = OSD_NONE;
        x_show(1);
        break;
    case XK_h: case XK_F1: case XK_question:
        O.help = !O.help;
        x_show(1);
        break;
    case XK_n:  P.quit = 1; P.end = END_NEXT; break;
    case XK_b:  P.quit = 1; P.end = END_PREV; break;
    case XK_Right:     request_seek(position() + 10); break;
    case XK_Left:      request_seek(position() - 10); break;
    case XK_Up:        request_seek(position() + 60); break;
    case XK_Down:      request_seek(position() - 60); break;
    case XK_Page_Up:   request_seek(position() + 600); break;
    case XK_Page_Down: request_seek(position() - 600); break;
    case XK_Home:      request_seek(0); break;
    default: break;
    }
}

static void click(const XButtonEvent *e)
{
    double t = now_s();

    if (e->button == Button4) {
        request_seek(position() + 10);
    } else if (e->button == Button5) {
        request_seek(position() - 10);
    } else if (e->button == Button1) {
        if (t - P.last_click < 0.35 && abs(e->x - P.click_x) < 6 &&
            abs(e->y - P.click_y) < 6) {
            P.click_at = P.last_click = 0;      /* double click */
            x_fullscreen(!X.fs);
        } else {
            P.click_at = P.last_click = t;      /* jump, unless a 2nd click */
            P.click_x = e->x;
            P.click_y = e->y;
        }
    }
}

static void handle_events(void)
{
    int resized = 0;

    while (XPending(X.dpy)) {
        XEvent ev;
        XNextEvent(X.dpy, &ev);
        switch (ev.type) {
        case Expose:
            if (ev.xexpose.count == 0)
                P.need_put = 1;
            break;
        case ConfigureNotify:
            /* Only note it: a picture may still be sent before the loop
             * ends (a marker coming in the same batch), and it must have
             * the size of the image it is sent from. */
            X.cfg_w = ev.xconfigure.width;
            X.cfg_h = ev.xconfigure.height;
            resized = X.cfg_w != X.ww || X.cfg_h != X.wh;
            break;
        case ClientMessage:
            if ((Atom)ev.xclient.data.l[0] == X.wm_delete) {
                P.quit = 1;
                P.end = END_QUIT;
            }
            break;
        case ButtonPress:
            click(&ev.xbutton);
            break;
        case MotionNotify:
            X.last_motion = now_s();
            x_show_cursor(1);
            break;
        case KeyPress: {
            char buf[8];
            KeySym ks = NoSymbol;
            XLookupString(&ev.xkey, buf, sizeof(buf), &ks, NULL);
            key(ks);
            break;
        }
        case PropertyNotify:
            if (ev.xproperty.atom == X.fence)
                x_done();
            else if (ev.xproperty.atom == X.net_wm_state && X.ewmh_fs)
                X.fs = x_read_fullscreen();
            break;
        default:
#ifdef WITH_XSHM
            if (X.shm && ev.type == X.shm_event)
                x_done();
#endif
            break;
        }
    }
    /* many resize/expose events in a row cost one repaint */
    if (resized && X.cfg_w > 0 && X.cfg_h > 0) {
        X.ww = X.cfg_w;
        X.wh = X.cfg_h;
        x_resize();
        X.dirty = 1;
        P.need_put = 1;
    }
    if (P.need_put) {
        P.need_put = 0;
        x_show(0);
    }
    x_pump();
    /* never get stuck if a marker went missing */
    if (X.pending && X.strip_y < 0 && now_s() - X.pending_since > 2.0)
        x_done();
}

/* Things that happen after a while. Returns how long the loop may sleep
 * (<0: until an event). */
static double timers(void)
{
    double t = now_s(), wait = -1;

    if (P.click_at) {
        if (t - P.click_at >= 0.35) {
            P.click_at = 0;
            if (X.ww > 0)
                request_seek((double)P.click_x / X.ww * duration());
        } else {
            wait = 0.05;
        }
    }
    if (O.until) {
        if (t >= O.until) {
            O.until = 0;
            O.kind = OSD_NONE;
            x_show(1);
        } else {
            wait = 0.1;
        }
    }
    if (X.cursor_show && t - X.last_motion > 2.0)
        x_show_cursor(0);
    else if (X.cursor_show != !X.cursor_hidden)
        x_show_cursor(X.cursor_show);           /* it waited for room */
    if (X.cursor_show || X.cursor_show != !X.cursor_hidden)
        wait = 0.25;
    if (!P.paused && t - P.last_ss > 30 && x_writable()) {
        XResetScreenSaver(X.dpy);   /* no blanking while a film plays */
        P.last_ss = t;
    }
    return wait;
}

/* Sleep until an X event arrives or timeout seconds pass (<0: forever). */
static void wait_events(double timeout)
{
    int fd = ConnectionNumber(X.dpy);
    fd_set rf, wf;
    struct timeval tv;

    XFlush(X.dpy);
    if (XPending(X.dpy))
        return;
    FD_ZERO(&rf);
    FD_ZERO(&wf);
    FD_SET(fd, &rf);
    if (X.strip_y >= 0)             /* a picture waits for room to be sent */
        FD_SET(fd, &wf);
    if (timeout >= 0) {
        tv.tv_sec = (long)timeout;
        tv.tv_usec = (long)((timeout - (double)tv.tv_sec) * 1e6);
    }
    select(fd + 1, &rf, &wf, NULL, timeout >= 0 ? &tv : NULL);
}

/* Play the open file from time start. Returns END_*. */
static int play(double start)
{
    P.quit = 0;
    P.end = END_NEXT;
    P.paused = 0;
    P.seek_req = 0;
    P.click_at = 0;
    P.seek_from = -1;
    P.seek_to = start > 0 ? start : 0;
    do_seek();

    while (!P.quit) {
        double wait, c, tw;

        handle_events();
        if (P.quit)
            break;
        if (P.seek_req)
            do_seek();
        tw = timers();
        if (P.paused && !V.preview) {
            wait_events(tw);
            continue;
        }

        clock_sync();               /* before writing: see clock_sync() */
        audio_fill();

        if (!V.have && V.next < avi.v.n) {
            V.pts = frame_pts(V.next);
            V.pic = video_decode(V.next);
            V.next++;
            V.have = 1;
        }
        if (V.have) {
            c = clock_now();
            if (V.preview || V.pts <= c) {
                /* too late: skip showing it, unless nothing was shown
                 * for a while (decoding can't keep up) */
                int late = !V.preview && c - V.pts > 2.0 / avi.fps &&
                           V.next < avi.v.n && now_s() - V.last_shown < 0.25;
                if (V.pic && !late) {
                    present();
                    V.preview = 0;
                } else if (V.preview && ++V.preview > 8) {
                    V.preview = 0;  /* give up waiting for a picture */
                }
                V.have = 0;
                continue;
            }
        }

        if (!V.have && V.next >= avi.v.n && (!A.open || A.eof))
            break;                  /* the end */

        wait = A.open ? 0.010 : 0.050;
        if (V.have) {
            double d = V.pts - clock_now();
            if (d < wait)
                wait = d;
        }
        wait_events(wait > 0 ? wait : 0);
    }
    return P.end;
}

/* Window size for the open file: its picture at its aspect, on screen. */
static void natural_size(int *w, int *h)
{
    double dar = display_aspect();
    int ww = avi.width, wh = avi.height;
    int sw = DisplayWidth(X.dpy, X.scr) * 9 / 10;
    int sh = DisplayHeight(X.dpy, X.scr) * 9 / 10;

    if (dar > (double)ww / wh)
        ww = (int)(wh * dar + 0.5);
    else
        wh = (int)(ww / dar + 0.5);
    if (ww > sw) {
        wh = (int)((long)wh * sw / ww);
        ww = sw;
    }
    if (wh > sh) {
        ww = (int)((long)ww * sh / wh);
        wh = sh;
    }
    *w = ww > 32 ? ww : 32;
    *h = wh > 32 ? wh : 32;
}

static void print_info(void)
{
    fprintf(stderr, "%s: %dx%d %.3f fps %.4s, %d frames (%d:%02d)",
            P.name, avi.width, avi.height, avi.fps, (const char *)&avi.fourcc,
            avi.v.n, (int)duration() / 60, (int)duration() % 60);
    if (avi.acodec != AC_NONE)
        fprintf(stderr, ", %s %d Hz %d ch", avi.acodec == AC_PCM ? "PCM" : "MPEG audio",
                avi.a_srate, avi.a_channels);
    fprintf(stderr, "\n");
}

static void usage(void)
{
    fprintf(stderr,
        "usage: aviplay [-f] [-m] [-n] [-s seconds] [-v volume] file.avi ...\n"
        "  -f     fullscreen\n"
        "  -m     start muted\n"
        "  -n     no sound\n"
        "  -s t   start the first file at t seconds\n"
        "  -v n   volume 0..100 (default 100)\n"
        "Press h in the window for the keys.\n");
}

int main(int argc, char **argv)
{
    double start = 0;
    int opt, nosound = 0, fullscreen = 0, i, dir = 1, played = 0, res = END_NEXT;

    A.volume = 100;
    while ((opt = getopt(argc, argv, "fmns:v:h")) != -1) {
        switch (opt) {
        case 'f': fullscreen = 1; break;
        case 'm': A.muted = 1; break;
        case 'n': nosound = 1; break;
        case 's': start = atof(optarg); break;
        case 'v':
            A.volume = atoi(optarg);
            if (A.volume < 0) A.volume = 0;
            if (A.volume > 100) A.volume = 100;
            break;
        default: usage(); return opt == 'h' ? 0 : 1;
        }
    }
    if (optind >= argc) {
        usage();
        return 1;
    }
    if (x_init() < 0)
        return 1;
    P.count = argc - optind;

    for (i = 0; i >= 0 && i < P.count; ) {
        char msg[300];
        int w, h;

        P.name = argv[optind + i];
        P.index = i;
        if (avi_open(P.name) < 0 || video_open() < 0) {
            video_close();
            avi_close();
            i += dir;               /* skip it, in the direction we go */
            continue;
        }
        print_info();

        natural_size(&w, &h);
        if (!X.win) {
            x_open(w, h, fullscreen);
            x_resize();
        } else {
            if (!X.fs)
                XResizeWindow(X.dpy, X.win, (unsigned)w, (unsigned)h);
            x_layout();             /* for the size we have until it changes */
        }
        video_alloc();
        if (!nosound)
            audio_init_stream();
        x_set_title(P.name);
        if (P.count > 1)
            snprintf(msg, sizeof(msg), "[%d/%d] %s", i + 1, P.count,
                     strrchr(P.name, '/') ? strrchr(P.name, '/') + 1 : P.name);
        else
            snprintf(msg, sizeof(msg), "%s",
                     strrchr(P.name, '/') ? strrchr(P.name, '/') + 1 : P.name);
        osd_show(OSD_TEXT, msg, 3);

        res = play(played ? 0 : start);
        played = 1;

        if (res == END_NEXT && i == P.count - 1 && A.open) {
            audio_close();          /* the last file: let its sound play out */
            A.open = 0;
        }
        audio_close_stream();
        video_close();
        avi_close();

        if (res == END_QUIT)
            break;
        dir = res == END_PREV ? -1 : 1;
        i += dir;
        if (i < 0)
            i = 0;                  /* 'b' on the first file: play it again */
    }

    if (X.win)
        XCloseDisplay(X.dpy);
    return played ? 0 : 1;
}
