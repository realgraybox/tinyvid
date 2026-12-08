/*
 * xvidplay - a small AVI player.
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
 * Keys: space/p pause, m mute, left/right -/+10 s, down/up -/+1 min,
 *       page down/up -/+10 min, home start, q/esc quit.
 * Mouse: click to jump to that point (x position = time), wheel -/+10 s.
 */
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
        fprintf(stderr, "xvidplay: out of memory\n");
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
        if ((id == FCC('s','t','r','h') || id == FCC('s','t','r','f')) &&
            fread(b, 1, n, f) != n)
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

static int avi_open(const char *path)
{
    FILE *f;
    uint8_t h[12];
    long riff_end;

    memset(&avi, 0, sizeof(avi));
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
    int      depth, pb;             /* bytes per pixel: 2 or 4 */
    int      csp;                   /* Xvid output colour space */
    Atom     wm_delete;

    int      ww, wh;                /* window size */
    uint8_t *disp;                  /* window-sized picture */
    XImage  *img;
    int      rx, ry, rw, rh;        /* where the video goes in the window */
    int     *xtab;                  /* scaling: source x for each column */

    uint8_t *dec;                   /* decoded picture, video size */
    int      have_pic;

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

static int x_open(const char *title)
{
    XPixmapFormatValues *pf;
    XSizeHints hints;
    int i, n, bpp = 0, scr;

    X.dpy = XOpenDisplay(NULL);
    if (!X.dpy) {
        fprintf(stderr, "xvidplay: cannot open X display\n");
        return -1;
    }
    scr = DefaultScreen(X.dpy);
    X.vis = DefaultVisual(X.dpy, scr);
    X.depth = DefaultDepth(X.dpy, scr);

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
    } else if (bpp == 16 && X.vis->red_mask == 0xf800 &&
               X.vis->green_mask == 0x7e0 && X.vis->blue_mask == 0x1f) {
        X.pb = 2;
        X.csp = XVID_CSP_RGB565;
    } else if (bpp == 16 && X.vis->red_mask == 0x7c00 &&
               X.vis->green_mask == 0x3e0 && X.vis->blue_mask == 0x1f) {
        X.pb = 2;
        X.csp = XVID_CSP_RGB555;
    } else {
        fprintf(stderr, "xvidplay: unsupported display (depth %d, %d bpp)\n",
                X.depth, bpp);
        return -1;
    }

    X.ww = avi.width;
    X.wh = avi.height;
    X.win = XCreateSimpleWindow(X.dpy, RootWindow(X.dpy, scr), 0, 0,
                                (unsigned)X.ww, (unsigned)X.wh, 0,
                                BlackPixel(X.dpy, scr), BlackPixel(X.dpy, scr));
    /* No background: the server never clears the window to a colour before
     * we repaint it, so moving or uncovering it does not flicker. */
    XSetWindowBackgroundPixmap(X.dpy, X.win, None);
    XSelectInput(X.dpy, X.win, ExposureMask | KeyPressMask | ButtonPressMask |
                 StructureNotifyMask | PropertyChangeMask);
    X.fence = XInternAtom(X.dpy, "_XVIDPLAY_FENCE", False);
    X.strip_y = -1;
#ifdef WITH_XSHM
    if (XShmQueryExtension(X.dpy)) {
        X.shm = 1;
        X.shm_event = XShmGetEventBase(X.dpy) + ShmCompletion;
    }
#endif
    X.wm_delete = XInternAtom(X.dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(X.dpy, X.win, &X.wm_delete, 1);
    hints.flags = PMinSize;
    hints.min_width = 32;
    hints.min_height = 32;
    XSetWMNormalHints(X.dpy, X.win, &hints);
    XStoreName(X.dpy, X.win, title);
    XSetIconName(X.dpy, X.win, title);
    X.gc = DefaultGC(X.dpy, scr);
    XMapWindow(X.dpy, X.win);
    return 0;
}

#ifdef WITH_XSHM
static int shm_failed;
static int shm_error(Display *d, XErrorEvent *e)
{
    (void)d; (void)e;
    shm_failed = 1;
    return 0;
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
    old = XSetErrorHandler(shm_error);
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

/* (Re)allocate the window-sized picture and work out the scaling. */
static void x_resize(void)
{
    int i;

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
        fprintf(stderr, "xvidplay: MIT-SHM not usable, using XPutImage\n");
        X.shm = 0;
    }
    if (!X.shm)
#endif
    {
        X.disp = xrealloc(X.disp, (size_t)X.ww * X.wh * X.pb);
        memset(X.disp, 0, (size_t)X.ww * X.wh * X.pb);   /* black borders */
        X.img = XCreateImage(X.dpy, X.vis, (unsigned)X.depth, ZPixmap, 0,
                             (char *)X.disp, (unsigned)X.ww, (unsigned)X.wh,
                             X.pb == 4 ? 32 : 16, X.ww * X.pb);
    }
    if (!X.img) {
        fprintf(stderr, "xvidplay: XCreateImage failed\n");
        exit(1);
    }
    X.img->byte_order = LSBFirst;   /* our pixels; Xlib swaps if needed */

    /* keep the aspect ratio, centre the picture */
    X.rw = X.ww;
    X.rh = (int)((long)X.ww * avi.height / avi.width);
    if (X.rh > X.wh) {
        X.rh = X.wh;
        X.rw = (int)((long)X.wh * avi.width / avi.height);
    }
    if (X.rw < 1) X.rw = 1;
    if (X.rh < 1) X.rh = 1;
    X.rx = (X.ww - X.rw) / 2;
    X.ry = (X.wh - X.rh) / 2;

    X.xtab = xrealloc(X.xtab, (size_t)X.rw * sizeof(int));
    for (i = 0; i < X.rw; i++)
        X.xtab[i] = (int)((long)i * avi.width / X.rw);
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
        x_render();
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
 * new_pic: X.dec holds a new decoded picture. */
static void x_show(int new_pic)
{
    if (new_pic)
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
} V;

static int video_decode(int i);

static int video_init(void)
{
    xvid_gbl_init_t gi;
    xvid_dec_create_t dc;

    V.buf = xrealloc(NULL, (size_t)avi.v.max + 64);
    X.dec = xrealloc(NULL, (size_t)avi.width * avi.height * X.pb);
    memset(X.dec, 0, (size_t)avi.width * avi.height * X.pb);

    if (avi.vcodec != VC_MPEG4)
        return 0;

    memset(&gi, 0, sizeof(gi));
    gi.version = XVID_VERSION;
    xvid_global(NULL, XVID_GBL_INIT, &gi, NULL);

    memset(&dc, 0, sizeof(dc));
    dc.version = XVID_VERSION;
    dc.width = avi.width;
    dc.height = avi.height;
    if (xvid_decore(NULL, XVID_DEC_CREATE, &dc, NULL) < 0) {
        fprintf(stderr, "xvidplay: cannot create Xvid decoder\n");
        return -1;
    }
    V.xvid = dc.handle;
    /* Let the decoder see the stream headers (VOL) of the first frame, in
     * case the file has them only there and we start somewhere else. */
    video_decode(0);
    return 0;
}

/* The stream says the picture has another size than the AVI header. */
static void video_set_size(int w, int h)
{
    if (w <= 0 || h <= 0 || (w == avi.width && h == avi.height))
        return;
    fprintf(stderr, "xvidplay: picture is %dx%d (header said %dx%d)\n",
            w, h, avi.width, avi.height);
    avi.width = w;
    avi.height = h;
    X.dec = xrealloc(X.dec, (size_t)w * h * X.pb);
    memset(X.dec, 0, (size_t)w * h * X.pb);
    x_resize();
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
    for (y = 0; y < h; y++) {
        const uint8_t *s = rgb + (size_t)y * w * 3;
        uint8_t *d = X.dec + (size_t)y * w * X.pb;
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

/* Decode video chunk i. Returns 1 if X.dec holds a new picture. */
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
        fr.output.plane[0] = X.dec;
        fr.output.stride[0] = avi.width * X.pb;
        fr.output.csp = X.csp;

        used = xvid_decore(V.xvid, XVID_DEC_DECODE, &fr, &st);
        if (used < 0)
            break;
        if (st.type == XVID_TYPE_VOL)
            video_set_size(st.data.vol.width, st.data.vol.height);
        else if (st.type > 0)
            got = 1;
        if (used == 0)
            break;
        bs += used;
        len -= used;
    }
    return got;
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
        if (video_decode(V.next))
            X.have_pic = 1;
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
        if (audio_write(A.muted ? silence : A.pcm + 2 * A.pcm_pos, n) < 0) {
            fprintf(stderr, "xvidplay: sound device failed, continuing without sound\n");
            audio_drop();
            A.open = A.enabled = 0;
            return;
        }
        A.pcm_pos += n;
        A.wr += n;
        A.dev_written += n;
        if (now_s() - t0 > 0.004) {
            /* The device holds less than we aimed for: aim lower, so that
             * writing never waits for it again. */
            int full = audio_queued() - 1024 - audio_fragment_frames();
            if (full < A.target)
                A.target = full > 2048 ? full : 2048;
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
        fprintf(stderr, "xvidplay: no sound device, playing without sound\n");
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

#ifdef XVIDPLAY_TRACE
/* test builds: the simulated sound device tells what is really heard */
extern int audio_sim_true_queued(void) __attribute__((weak));
#endif

/* ======================================================================
 * player
 * ====================================================================== */

static struct {
    const char *name;
    int    quit, paused;
    double pause_pts;               /* position while paused */
    int    seek_req;
    double seek_to, seek_from;
    int    need_put;
} P;

static double position(void)
{
    if (P.seek_req)
        return P.seek_to;
    return P.paused ? P.pause_pts : clock_now();
}

static void set_title(void)
{
    char t[512];
    snprintf(t, sizeof(t), "xvidplay - %s%s%s", P.name,
             P.paused ? " [paused]" : "", A.muted ? " [muted]" : "");
    XStoreName(X.dpy, X.win, t);
}

static void request_seek(double t)
{
    if (!P.seek_req)
        P.seek_from = position();
    if (t < 0) t = 0;
    if (t > duration()) t = duration();
    P.seek_to = t;
    P.seek_req = 1;
}

static void do_seek(void)
{
    int f = video_seek(P.seek_to, P.seek_from);
    double pts = frame_pts(f);
#ifdef XVIDPLAY_TRACE
    double t0 = now_s();
    int k = V.next;
#endif

    video_skip_to(f);
#ifdef XVIDPLAY_TRACE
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
    } else {
        P.paused = 0;
        audio_restart(P.pause_pts, 1);
        clock_set(P.pause_pts);
    }
    set_title();
}

static void toggle_mute(void)
{
    A.muted = !A.muted;
    if (A.open) {                   /* make it heard at once */
        double pts = clock_now();
        audio_restart(pts, 1);
        clock_set(pts);
    }
    set_title();
}

static void present(void)
{
#ifdef XVIDPLAY_TRACE
    if (A.open && audio_sim_true_queued)
        fprintf(stderr, "TRACE pts=%.4f clock=%.4f heard=%.4f\n", V.pts,
                clock_now(), (double)(A.wr - audio_sim_true_queued()) / A.rate);
    else
        fprintf(stderr, "TRACE pts=%.4f clock=%.4f\n", V.pts, clock_now());
#endif
    x_show(1);
    X.have_pic = 1;
    V.last_shown = now_s();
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
            if (ev.xconfigure.width != X.ww || ev.xconfigure.height != X.wh) {
                X.ww = ev.xconfigure.width;
                X.wh = ev.xconfigure.height;
                resized = 1;
            }
            break;
        case ClientMessage:
            if ((Atom)ev.xclient.data.l[0] == X.wm_delete)
                P.quit = 1;
            break;
        case ButtonPress:
            if (ev.xbutton.button == Button1 && X.ww > 0)
                request_seek((double)ev.xbutton.x / X.ww * duration());
            else if (ev.xbutton.button == Button4)
                request_seek(position() + 10);
            else if (ev.xbutton.button == Button5)
                request_seek(position() - 10);
            break;
        case KeyPress:
            switch (XLookupKeysym(&ev.xkey, 0)) {
            case XK_q: case XK_Escape: P.quit = 1; break;
            case XK_space: case XK_p:  toggle_pause(); break;
            case XK_m:                 toggle_mute(); break;
            case XK_Right:             request_seek(position() + 10); break;
            case XK_Left:              request_seek(position() - 10); break;
            case XK_Up:                request_seek(position() + 60); break;
            case XK_Down:              request_seek(position() - 60); break;
            case XK_Page_Up:           request_seek(position() + 600); break;
            case XK_Page_Down:         request_seek(position() - 600); break;
            case XK_Home:              request_seek(0); break;
            default: break;
            }
            break;
        case PropertyNotify:
            if (ev.xproperty.atom == X.fence)
                x_done();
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
    if (resized) {
        x_resize();
        if (X.have_pic)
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

static void usage(void)
{
    fprintf(stderr,
        "usage: xvidplay [-s seconds] [-m] [-n] file.avi\n"
        "  -s t   start at t seconds\n"
        "  -m     start muted\n"
        "  -n     no sound\n"
        "keys: space pause, m mute, left/right 10 s, down/up 1 min,\n"
        "      pgdn/pgup 10 min, home start, q quit; click to jump\n");
}

int main(int argc, char **argv)
{
    double start = 0;
    int opt, nosound = 0;
    char title[512];

    while ((opt = getopt(argc, argv, "s:mnh")) != -1) {
        switch (opt) {
        case 's': start = atof(optarg); break;
        case 'm': A.muted = 1; break;
        case 'n': nosound = 1; break;
        default: usage(); return opt == 'h' ? 0 : 1;
        }
    }
    if (optind != argc - 1) {
        usage();
        return 1;
    }
    P.name = argv[optind];
    if (avi_open(P.name) < 0)
        return 1;

    fprintf(stderr, "%s: %dx%d %.3f fps %.4s, %d frames (%d:%02d)",
            P.name, avi.width, avi.height, avi.fps, (const char *)&avi.fourcc,
            avi.v.n, (int)duration() / 60, (int)duration() % 60);
    if (avi.acodec != AC_NONE)
        fprintf(stderr, ", %s %d Hz %d ch", avi.acodec == AC_PCM ? "PCM" : "MPEG audio",
                avi.a_srate, avi.a_channels);
    fprintf(stderr, "\n");

    snprintf(title, sizeof(title), "xvidplay - %s", P.name);
    if (x_open(title) < 0)
        return 1;
    x_resize();
    if (video_init() < 0)
        return 1;
    if (!nosound)
        audio_init_stream();
    set_title();

    /* first picture and sound */
    P.seek_from = -1;
    P.seek_to = start > 0 ? start : 0;
    do_seek();

    while (!P.quit) {
        double wait, c;

        handle_events();
        if (P.quit)
            break;
        if (P.seek_req)
            do_seek();
        if (P.paused && !V.preview) {
            wait_events(-1);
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

    if (A.open) {
        if (P.quit)
            audio_drop();
        else
            audio_close();          /* let the last sound play out */
    }
    if (V.xvid)
        xvid_decore(V.xvid, XVID_DEC_DESTROY, NULL, NULL);
    XCloseDisplay(X.dpy);
    fclose(avi.f);
    return 0;
}
