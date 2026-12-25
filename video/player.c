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
 * player.c - what all tinyvid players share: the X11 window and its
 * picture, on-screen text, keys and mouse, sound output, the clock,
 * jumps, pause, volume, several files in a row. See player.h.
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
#ifndef NO_LFS
#define _FILE_OFFSET_BITS 64        /* tinyvid opens a file over 2 GB to see
                                     * which player plays it, and the .srt
                                     * next to it (32-bit systems) */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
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

#include "audio.h"
#include "player.h"

/* on-screen text: xbmfont's font tables and UTF-8 decoding */
#define XBMFONT_STATIC
#define XBMFONT_IMPLEMENTATION
#include "xbmfont.h"
#include "fonts/xbf_fixed_6x13.h"
#ifndef SMALL_FONTS
#include "fonts/xbf_fixed_10x20.h"
#endif

/* How much sound is kept queued in the device. More is safer against
 * stalls (window moves, slow X server), less makes pause/seek snappier. */
#ifndef TINYVID_VERSION
#define TINYVID_VERSION "unknown"
#endif
#ifndef AUDIO_STALL_S
#define AUDIO_STALL_S 2.0           /* sound clock stopped this long: give up */
#endif
#ifndef AUDIO_TARGET_MS
#define AUDIO_TARGET_MS 500
#endif

struct vinfo VI;
struct vframe VF = { NULL, 0, 0, 0, 0, NO_SKIP };

static const struct source *S;      /* the player for the open file */

/* The next frame from the source; frames before skip are not shown. */
static int next_frame(double *pts, double skip)
{
    int r;
    VF.skip_before = skip;
    r = S->video(pts);
    VF.skip_before = NO_SKIP;
    return r;
}
static const struct source *const *SRCS;   /* all players in this program */
static int NSRCS;
static const char *prog = "tinyvid";

/* ======================================================================
 * small helpers
 * ====================================================================== */

#ifndef CLOCK_MONOTONIC         /* old uclibc */
#define CLOCK_MONOTONIC CLOCK_REALTIME
#endif

double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

void msg(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "%s: ", prog);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        msg("out of memory\n");
        exit(1);
    }
    return q;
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
    int      fmt;                   /* PIX_* */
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

/* For front ends, as tinyplay's players: -t reports, -c commands on stdin,
 * -w a window to play in, and the signals tinyctl.sh sends. */
static struct {
    int    report;                  /* -t: time lines, state changes */
    int    cmd, cmd_eof;            /* -c: commands on stdin */
    char   line[512];
    size_t len;
    double last_time;               /* when the last time line went out */
    double shown_pts;               /* the picture on screen (for SIGCONT) */
    Window parent;                  /* -w: inside this window */
    int    gone;                    /* that window was destroyed */
} F;
static volatile sig_atomic_t sig_up, sig_down, sig_mute, sig_cont;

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
    if (on == X.fs || F.parent)     /* -w: the front end's window decides */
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
    snprintf(t, sizeof(t), "%s - %s", base, prog);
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
                    (unsigned char *)u, k - (int)(3 + strlen(prog)) > 0
                    ? k - (int)(3 + strlen(prog)) : k);     /* without " - name" */
}

/* An X error is reported, not fatal: Xlib's default handler would end the
 * program, which is too much for a player. (A lost connection still ends it.) */
static int x_error(Display *d, XErrorEvent *e)
{
    static int count;
    char text[160];

    if (!F.gone && count++ < 5) {
        XGetErrorText(d, e->error_code, text, sizeof(text));
        msg("X error: %s (request %d.%d)\n", text,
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
        msg("cannot open X display\n");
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
        X.fmt = PIX_BGRA32;
        X.white = 0xffffff;
    } else if (bpp == 16 && X.vis->red_mask == 0xf800 &&
               X.vis->green_mask == 0x7e0 && X.vis->blue_mask == 0x1f) {
        X.pb = 2;
        X.fmt = PIX_RGB565;
        X.white = 0xffff;
    } else if (bpp == 16 && X.vis->red_mask == 0x7c00 &&
               X.vis->green_mask == 0x3e0 && X.vis->blue_mask == 0x1f) {
        X.pb = 2;
        X.fmt = PIX_RGB555;
        X.white = 0x7fff;
    } else {
        msg("unsupported display (depth %d, %d bpp)\n",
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
    X.fence = XInternAtom(X.dpy, "_TINYVID_FENCE", False);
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
    if (F.parent) {                 /* -w: the size of the window we are in */
        XWindowAttributes wa;
        XGetWindowAttributes(X.dpy, F.parent, &wa);
        w = wa.width;
        h = wa.height;
        fullscreen = 0;
        XSelectInput(X.dpy, F.parent, StructureNotifyMask);
    }
    X.ww = w;
    X.wh = h;
    X.win = XCreateSimpleWindow(X.dpy, F.parent ? F.parent : RootWindow(X.dpy, X.scr), 0, 0,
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
    cls.res_name = (char *)prog;     /* window rules: the player, or */
    cls.res_class = (char *)"Tinyvid";  /* all tinyvid players */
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
        X.xtab[i] = (int)((long)i * VI.width / X.rw);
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
        msg("MIT-SHM not usable, using XPutImage\n");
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
        msg("XCreateImage failed\n");
        exit(1);
    }
    X.img->byte_order = LSBFirst;   /* our pixels; Xlib swaps if needed */
    x_layout();
}

/* Scale the decoded picture into the window picture. */
static void x_render(void)
{
    int y, x, sstride = VI.width * X.pb, dstride = X.ww * X.pb;

    for (y = 0; y < X.rh; y++) {
        const uint8_t *s = X.dec + (size_t)((long)y * VI.height / X.rh) * sstride;
        uint8_t *d = X.disp + (size_t)(X.ry + y) * dstride + (size_t)X.rx * X.pb;
        if (X.rw == VI.width) {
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
static void sub_render(void);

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
        sub_render();               /* text goes into the picture */
        osd_render();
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
            uint16_t m = X.fmt == PIX_RGB565 ? 0x39e7 : 0x1ce7;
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
    if (VI.duration >= 3600)
        snprintf(b, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        snprintf(b, n, "%d:%02d", s / 60, s % 60);
}

static double position(void);
static int  paused(void);
static int  volume(void);

/* ======================================================================
 * subtitles: a .srt file next to the video, drawn into the picture
 * ====================================================================== */

struct sub_line {
    double start, end;              /* seconds */
    char  *text;                    /* lines separated by '\n', tags removed */
};

static struct {
    struct sub_line *s;
    int     n;
    int     on;                     /* 's' turns them off and on */
    double  delay;                  /* 'z' / 'x': shown this much later */
    double  shown_pts;              /* time of the picture on screen */
    char    file[300];              /* for messages */
    int     y0, y1;                 /* rows drawn last time */
} SUB = { NULL, 0, 1, 0, 0, "", 0, 0 };

static void sub_free(void)
{
    int i;
    for (i = 0; i < SUB.n; i++)
        free(SUB.s[i].text);
    free(SUB.s);
    SUB.s = NULL;
    SUB.n = 0;
    SUB.file[0] = 0;
}

/* "01:02:03,456" (or with '.'): seconds, or -1. */
static double srt_time(const char *p, const char **end)
{
    long h, m, sec, ms = 0;
    char *e;

    h = strtol(p, &e, 10);
    if (*e != ':') return -1;
    m = strtol(e + 1, &e, 10);
    if (*e != ':') return -1;
    sec = strtol(e + 1, &e, 10);
    if (*e == ',' || *e == '.') {
        const char *q = e + 1;
        int digits = 0;
        ms = strtol(q, &e, 10);
        digits = (int)(e - q);
        while (digits < 3) { ms *= 10; digits++; }
        while (digits > 3) { ms /= 10; digits--; }
    }
    if (end)
        *end = e;
    return h * 3600.0 + m * 60.0 + sec + ms / 1000.0;
}

/* Remove <i>, </font ...> and {\an8}-style tags; trim. In place. */
static void sub_clean(char *t)
{
    char *r = t, *w = t;
    while (*r) {
        if (*r == '<' && strchr(r, '>')) {
            r = strchr(r, '>') + 1;
        } else if (*r == '{' && r[1] == '\\' && strchr(r, '}')) {
            r = strchr(r, '}') + 1;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
    while (w > t && (w[-1] == ' ' || w[-1] == '\n'))
        *--w = 0;
}

static int sub_cmp(const void *a, const void *b)
{
    double d = ((const struct sub_line *)a)->start - ((const struct sub_line *)b)->start;
    return d < 0 ? -1 : d > 0;
}

/* UTF-16 (with its byte order mark) to UTF-8, in a new buffer. */
static char *utf16_to_utf8(const unsigned char *b, size_t n, int be)
{
    char *out = xrealloc(NULL, n / 2 * 3 + 1), *w = out;
    size_t i;
    for (i = 2; i + 1 < n; i += 2) {
        unsigned c = be ? (unsigned)(b[i] << 8 | b[i + 1]) : (unsigned)(b[i] | b[i + 1] << 8);
        if (c >= 0xd800 && c < 0xe000)
            c = '?';                /* outside the fonts anyway */
        if (c < 0x80) {
            *w++ = (char)c;
        } else if (c < 0x800) {
            *w++ = (char)(0xc0 | c >> 6);
            *w++ = (char)(0x80 | (c & 0x3f));
        } else {
            *w++ = (char)(0xe0 | c >> 12);
            *w++ = (char)(0x80 | ((c >> 6) & 0x3f));
            *w++ = (char)(0x80 | (c & 0x3f));
        }
    }
    *w = 0;
    return out;
}

static int sub_parse(char *text)
{
    char *p = text, *line, *body = NULL;
    double start = -1, end = -1;
    int cap = 0;

    for (;;) {
        char *nl = p ? strchr(p, '\n') : NULL;
        int blank;
        line = p;
        if (line) {
            if (nl)
                *nl = 0;
            if (nl && nl > line && nl[-1] == '\r')
                nl[-1] = 0;
            p = nl ? nl + 1 : NULL;
        }
        blank = !line || !*line;
        if (line && strstr(line, "-->")) {          /* a time line */
            const char *e;
            start = srt_time(line, &e);
            end = srt_time(strstr(line, "-->") + 3 + strspn(strstr(line, "-->") + 3, " "), NULL);
            body = NULL;
            continue;
        }
        if (start >= 0 && !blank) {                 /* a text line */
            size_t o = body ? strlen(body) : 0;
            body = xrealloc(body, o + strlen(line) + 2);
            if (o)
                body[o++] = '\n';
            strcpy(body + o, line);
            continue;
        }
        if (start >= 0 && body) {                   /* end of an entry */
            sub_clean(body);
            if (*body && end > start) {
                if (SUB.n == cap) {
                    cap = cap ? cap * 2 : 256;
                    SUB.s = xrealloc(SUB.s, (size_t)cap * sizeof(*SUB.s));
                }
                SUB.s[SUB.n].start = start;
                SUB.s[SUB.n].end = end;
                SUB.s[SUB.n].text = body;
                SUB.n++;
            } else {
                free(body);
            }
            body = NULL;
            start = -1;
        }
        if (!line)
            break;
    }
    free(body);
    qsort(SUB.s, (size_t)SUB.n, sizeof(*SUB.s), sub_cmp);
    return SUB.n;
}

/* Subtitles for the video at path: the same name with .srt or .SRT. */
static void sub_load(const char *path)
{
    static const char *const ext[2] = { ".srt", ".SRT" };
    char name[1024];
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    size_t base = dot && (!slash || dot > slash) ? (size_t)(dot - path) : strlen(path);
    int k;

    sub_free();
    if (base + 5 > sizeof(name))
        return;
    for (k = 0; k < 2; k++) {
        FILE *f;
        long n;
        unsigned char *b;
        char *text;

        memcpy(name, path, base);
        strcpy(name + base, ext[k]);
        f = fopen(name, "rb");
        if (!f)
            continue;
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        rewind(f);
        if (n <= 0 || n > 8 * 1024 * 1024) {
            fclose(f);
            continue;
        }
        b = xrealloc(NULL, (size_t)n + 1);
        n = (long)fread(b, 1, (size_t)n, f);
        fclose(f);
        b[n] = 0;
        if (n >= 2 && ((b[0] == 0xff && b[1] == 0xfe) || (b[0] == 0xfe && b[1] == 0xff))) {
            text = utf16_to_utf8(b, (size_t)n, b[0] == 0xfe);
            free(b);
        } else {
            text = (char *)b;       /* UTF-8, or 8-bit (taken as Windows-1252) */
            if (n >= 3 && b[0] == 0xef && b[1] == 0xbb && b[2] == 0xbf)
                memmove(text, text + 3, (size_t)n - 2);
        }
        if (sub_parse(text) > 0) {
            const char *bn = strrchr(name, '/');
            snprintf(SUB.file, sizeof(SUB.file), "%.250s", bn ? bn + 1 : name);
            msg("subtitles from %s (%d lines)\n", SUB.file, SUB.n);
        }
        free(text);
        return;
    }
}

/* The subtitle text for time t, or NULL. */
static const char *sub_at(double t)
{
    int lo = 0, hi = SUB.n - 1, i;

    if (!SUB.n || t < SUB.s[0].start)
        return NULL;
    while (lo < hi) {               /* last one starting at or before t */
        int mid = (lo + hi + 1) / 2;
        if (SUB.s[mid].start <= t) lo = mid;
        else hi = mid - 1;
    }
    for (i = lo; i >= 0 && i > lo - 4; i--)     /* overlaps: the latest wins */
        if (SUB.s[i].end > t)
            return SUB.s[i].text;
    return NULL;
}

/* Draw text with a black outline, so it reads on any picture. */
static void draw_outlined(int x, int y, const char *t)
{
    int o = O.scale, dx, dy;
    for (dy = -o; dy <= o; dy += o)
        for (dx = -o; dx <= o; dx += o)
            if (dx || dy)
                draw_text(x + dx, y + dy, t, X.black);
    draw_text(x, y, t, X.white);
}

#define SUB_LINES 8

/* Put the subtitle for the picture on screen into the window picture:
 * centred near the bottom of the video, wrapped to its width. */
static void sub_render(void)
{
    const char *t;
    char buf[SUB_LINES][256];
    int nl = 0, lh, maxw, i, y;

    if (!SUB.on || !SUB.n || O.help)
        return;
    t = sub_at(SUB.shown_pts - SUB.delay);
    if (!t)
        return;
    osd_pick_font(X.rh / 14);
    lh = O.font->height * O.scale;
    maxw = X.rw * 9 / 10;

    /* words onto lines no wider than maxw; the file's line breaks stay */
    while (*t && nl < SUB_LINES) {
        const char *e = strchr(t, '\n');
        size_t len = e ? (size_t)(e - t) : strlen(t);
        char *cur = buf[nl];
        cur[0] = 0;
        while (len > 0 && nl < SUB_LINES) {
            size_t w = strcspn(t, " \n");
            char tryb[256];
            if (w > len) w = len;
            if (w > 200) w = 200;
            snprintf(tryb, sizeof(tryb), "%s%s%.*s", cur, *cur ? " " : "", (int)w, t);
            if (*cur && text_width(tryb) > maxw) {
                if (++nl >= SUB_LINES)
                    break;
                cur = buf[nl];
                snprintf(cur, 256, "%.*s", (int)w, t);
            } else {
                memcpy(cur, tryb, strlen(tryb) + 1);
            }
            t += w;
            len -= w;
            while (len > 0 && *t == ' ') { t++; len--; }
        }
        if (*cur)
            nl++;
        if (e && t == e)
            t++;
        else if (!e)
            break;
    }
    if (!nl)
        return;
    y = X.ry + X.rh - lh / 2 - nl * lh;
    if (y < 0)
        y = 0;
    for (i = 0; i < nl; i++)
        draw_outlined((X.ww - text_width(buf[i])) / 2, y + i * lh, buf[i]);
    SUB.y0 = y - O.scale;
    SUB.y1 = y + nl * lh + O.scale;
}


/* Show a message for a while (seconds; 0 = until replaced). */
static void osd_show(int kind, const char *text, double seconds)
{
    O.kind = kind;
    snprintf(O.text, sizeof(O.text), "%s", text ? text : "");
    O.until = seconds > 0 ? now_s() + seconds : 0;
    x_show(1);
}

static void erase_rows(int *y0, int *y1)
{
    /* The window may have shrunk since those rows were drawn: stay inside
     * the current picture. */
    if (*y1 > X.wh)
        *y1 = X.wh;
    if (*y0 < 0)
        *y0 = 0;
    if (*y1 > *y0)
        memset(X.disp + (size_t)*y0 * X.ww * X.pb, 0,
               (size_t)(*y1 - *y0) * X.ww * X.pb);
    *y0 = *y1 = 0;
}

/* Clear the rows the last message box and subtitle used (they may reach
 * into the black borders, which the video doesn't repaint). */
static void osd_erase(void)
{
    erase_rows(&O.y0, &O.y1);
    erase_rows(&SUB.y0, &SUB.y1);
}

static const char *const help_lines[] = {
    "",                             /* the player's name */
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
    "s             subtitles on / off",
    "z x           subtitles earlier / later",
    "d             deinterlace: auto / off",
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
        if (text_width(i ? help_lines[i] : prog) > w)
            w = text_width(i ? help_lines[i] : prog);
    shade(0, 0, X.ww, X.wh);
    x = (X.ww - w) / 2;
    y = (X.wh - n * lh) / 2;
    for (i = 0; i < n; i++)
        draw_text(x, y + i * lh, i ? help_lines[i] : prog, X.white);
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
        fmt_time(b, sizeof(b), VI.duration);
        snprintf(line, sizeof(line), "%s %s / %s", paused() ? "||" : "\xe2\x96\xb6", a, b);
        frac = VI.duration > 0 ? position() / VI.duration : 0;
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
 * pictures: the buffers the source decodes into
 * ====================================================================== */

static struct {
    int    have;                    /* a decoded frame is waiting */
    int    pic;                     /* ... and it changed the picture */
    double pts;                     /* ... its time */
    int    eof;                     /* the source has no more frames */
    int    preview;                 /* show the next frame at once */
    double last_shown;              /* wall time */
    int    aspect;                  /* 0 auto, 1 4:3, 2 16:9 */
} V;

/* Width / height of the picture as it should be seen. */
static double display_aspect(void)
{
    if (V.aspect == 1)
        return 4.0 / 3.0;
    if (V.aspect == 2)
        return 16.0 / 9.0;
    if (VI.aspect > 0.2 && VI.aspect < 5)
        return VI.aspect;
    return (double)VI.width / VI.height;
}

/* The source decodes into X.dec_next. */
static void vf_update(void)
{
    VF.buf = X.dec_next;
    VF.stride = VI.width * X.pb;
    VF.format = X.fmt;
    VF.bpp = X.pb;
    VF.interlaced = 0;              /* the source says so per picture */
}

void vid_set_aspect(double a)
{
    if (a == VI.aspect)
        return;
    VI.aspect = a;
    if (X.img) {
        x_layout();
        X.dirty = 1;
    }
}

void vid_set_size(int w, int h)
{
    if (w <= 0 || h <= 0 || (w == VI.width && h == VI.height))
        return;
    if (VI.width)
        msg("picture is %dx%d (header said %dx%d)\n", w, h, VI.width, VI.height);
    VI.width = w;
    VI.height = h;
    if (VF.buf) {                   /* playing: new buffers */
        size_t n = (size_t)w * h * X.pb;
        X.dec = xrealloc(X.dec, n);
        X.dec_next = xrealloc(X.dec_next, n);
        memset(X.dec, 0, n);
        memset(X.dec_next, 0, n);
        vf_update();
    }
    if (X.img)
        x_layout();
}

/* The picture buffers for the open file. */
static void video_alloc(void)
{
    size_t n = (size_t)VI.width * VI.height * X.pb;
    X.dec = xrealloc(X.dec, n);
    X.dec_next = xrealloc(X.dec_next, n);
    memset(X.dec, 0, n);
    memset(X.dec_next, 0, n);
    X.have_pic = 0;
    vf_update();
}

/* ======================================================================
 * deinterlacing: a linear blend, (1 2 1) / 4 over each pixel's column, so
 * the two fields of an interlaced picture show as one, without combs
 * ====================================================================== */

static int deint_on = 1;            /* 'd': 1 = pictures marked interlaced */
static uint8_t *deint_prev;         /* the row above, as it was */

static uint32_t avg32(uint32_t a, uint32_t b)
{
    return (a & b) + (((a ^ b) & 0xfefefefe) >> 1);
}

static uint16_t avg16(uint16_t a, uint16_t b, uint16_t m)
{
    return (uint16_t)((a & b) + (((a ^ b) & m) >> 1));
}

static void deinterlace(uint8_t *pic)
{
    size_t stride = (size_t)VI.width * X.pb;
    int y, x, w = VI.width;

    if (VI.height < 3)
        return;
    deint_prev = xrealloc(deint_prev, stride);
    memcpy(deint_prev, pic, stride);
    for (y = 1; y < VI.height - 1; y++) {
        uint8_t *cur = pic + (size_t)y * stride, *nxt = cur + stride;
        if (X.pb == 4) {
            uint32_t *c = (uint32_t *)cur, *n = (uint32_t *)nxt, *p = (uint32_t *)deint_prev;
            for (x = 0; x < w; x++) {
                uint32_t o = c[x];
                c[x] = avg32(avg32(p[x], n[x]), o);
                p[x] = o;
            }
        } else {
            uint16_t *c = (uint16_t *)cur, *n = (uint16_t *)nxt, *p = (uint16_t *)deint_prev;
            uint16_t m = X.fmt == PIX_RGB565 ? 0xf7de : 0x7bde;
            for (x = 0; x < w; x++) {
                uint16_t o = c[x];
                c[x] = avg16(avg16(p[x], n[x], m), o, m);
                p[x] = o;
            }
        }
    }
}

/* ======================================================================
 * sound output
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

    int      eof;
    int64_t  wr;                    /* stream sample of the next sample written */
    int64_t  dev_written;           /* since the device was opened */
    double   open_time;
    double   start_pts;
    int      started;               /* the device has begun to play */
    int      lost;                  /* given up on the device; m tries again */
    double   last_a, moved_at;      /* sound clock seen last, and when it moved */
    int      target;                /* frames to keep queued */

    int16_t  pcm[2 * PCM_MAX];      /* from the source, stereo */
    int      pcm_len, pcm_pos;
} A;

static int16_t silence[2 * 1024];    /* (not const: .bss, no room in the file) */
static int16_t scaled[2 * 1024];

/* Volume as a gain in 1/32768: squared, so the steps sound even. */
static int volume_gain(void)
{
    return A.volume * A.volume * 32768 / 10000;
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


/* Carry on without sound; the clock then runs freely from where it is. */
static void audio_give_up(const char *why)
{
    msg("%s, continuing without sound (m tries again)\n", why);
    audio_drop();
    A.open = A.enabled = 0;
    A.lost = 1;
    osd_show(OSD_TEXT, "No sound", 3.0);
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

        if (A.pcm_pos >= A.pcm_len) {
            A.pcm_pos = 0;
            A.pcm_len = S->audio_read(A.pcm, PCM_MAX);
            if (A.pcm_len <= 0) {
                A.pcm_len = 0;
                A.eof = 1;
                return;
            }
        }
        n = A.pcm_len - A.pcm_pos;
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
                audio_give_up("sound device failed");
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

/* Throw away what is queued and start the sound again at time t. */
static void audio_restart(double t, int open)
{
    if (A.open) {
        audio_drop();
        A.open = 0;
    }
    if (!A.enabled)
        return;
    S->audio_seek(t);
    A.wr = (int64_t)(t * A.rate + 0.5);
    A.eof = 0;
    A.pcm_len = A.pcm_pos = 0;
    if (!open)
        return;

    if ((A.backend != AUDIO_BACKEND_NONE
             ? audio_init_backend(A.backend, A.rate, 2)
             : audio_init(A.rate, 2)) != 0) {
        msg("no sound device, playing without sound\n");
        A.enabled = 0;
        A.lost = 1;
        return;
    }
    A.backend = audio_get_backend();
    A.open = 1;
    A.open_time = now_s();
    A.dev_written = 0;
    A.start_pts = t;
    A.started = 0;
    A.last_a = t;
    A.moved_at = A.open_time;
    A.target = A.rate * AUDIO_TARGET_MS / 1000 + audio_fragment_frames();
    A.gain = volume_gain();
}

static void audio_close_stream(void)
{
    if (A.open)
        audio_drop();
    A.open = A.enabled = 0;
}

static int audio_init_stream(void)
{
    if (VI.audio_rate <= 0)
        return 0;
    A.enabled = 1;
    A.lost = 0;
    A.rate = VI.audio_rate;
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
    double t, e, k;
    volatile double a;          /* volatile: x87 would keep more digits than last_a holds */

    if (!A.open || (A.eof && audio_queued() == 0))
        return;                     /* no sound: the clock runs freely */
    t = now_s();
    a = audio_clock();
    /* A device that takes sound but doesn't play it (a sound server that
     * can't open a sound card held by another program) would hold the
     * picture forever. */
    if (a != A.last_a) {
        A.last_a = a;
        A.moved_at = t;
    } else if (t - A.moved_at > AUDIO_STALL_S) {
        audio_give_up("the sound device is not playing");
        return;
    }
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

#ifdef TINYVID_TRACE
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


static void on_signal(int s)
{
    if (s == SIGUSR1) sig_up++;
    else if (s == SIGUSR2) sig_down++;
    else if (s == SIGURG) sig_mute++;
    else if (s == SIGCONT) sig_cont = 1;
}

static void report_volume(void)
{
    if (F.report || F.cmd)
        msg("volume %d%%%s\n", A.volume, A.muted ? " (muted)" : "");
}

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
    if (t > VI.duration) t = VI.duration;
    P.seek_to = t;
    P.seek_req = 1;
    osd_show(OSD_TIME, NULL, 1.5);
}

static void do_seek(void)
{
    double pts = S->seek(P.seek_to, P.seek_from), t;
    int skipped = 0;
#ifdef TINYVID_TRACE
    double t0 = now_s();
#endif

    /* from the key frame the source went to, decode up to the frame for
     * pts without showing anything */
    V.have = V.eof = 0;
    for (;;) {
        int r = next_frame(&t, pts - 0.5 / VI.fps);
        if (r < 0) {
            V.eof = 1;
            break;
        }
        if (t + 0.5 / VI.fps >= pts) {
            V.have = 1;
            V.pic = r;
            V.pts = t;
            break;
        }
        skipped++;
    }
#ifdef TINYVID_TRACE
    fprintf(stderr, "TRACE seek %.3f -> %.3f (%d frames decoded first, %.1f ms)\n",
            P.seek_to, pts, skipped, (now_s() - t0) * 1000);
#endif
    (void)skipped;

    P.seek_req = 0;
    V.preview = 1;
    if (F.report || F.cmd) {
        msg("time %.2f\n", pts);
        F.last_time = now_s();
    }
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
        F.last_time = 0;            /* the time again at once */
    }
    if (F.report || F.cmd)
        msg(P.paused ? "paused\n" : "playing\n");
}

static void toggle_mute(void)
{
    if (A.lost && VI.audio_rate > 0 && !A.muted) {
        /* sound was given up: try the device again */
        double pts = position();
        A.lost = 0;
        A.enabled = 1;
        if (!P.paused) {
            audio_restart(pts, 1);
            clock_set(pts);
        }
        if (A.enabled)
            osd_show(OSD_VOLUME, NULL, 1.5);
        report_volume();
        return;
    }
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
    report_volume();
}

static void change_volume(int step)
{
    A.volume += step;
    if (A.volume < 0) A.volume = 0;
    if (A.volume > 100) A.volume = 100;
    /* No restart: the new volume flows in with the sound written from now
     * on, without a break. Only leaving mute restarts, so that is instant. */
    if (A.muted) {
        toggle_mute();
    } else {
        osd_show(OSD_VOLUME, NULL, 1.5);
        report_volume();
    }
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
#ifdef TINYVID_TRACE
    if (A.open && audio_sim_true_queued)
        fprintf(stderr, "TRACE pts=%.4f clock=%.4f heard=%.4f\n", V.pts,
                clock_now(), (double)(A.wr - audio_sim_true_queued()) / A.rate);
    else
        fprintf(stderr, "TRACE pts=%.4f clock=%.4f\n", V.pts, clock_now());
#endif
    if (VF.interlaced && deint_on)
        deinterlace(X.dec_next);
    t = X.dec;                      /* the new picture is now the shown one */
    X.dec = X.dec_next;
    X.dec_next = t;
    vf_update();
    X.have_pic = 1;
    SUB.shown_pts = V.pts;          /* the subtitle goes with the picture */
    F.shown_pts = V.pts;
    x_show(1);
    V.last_shown = now_s();
}

/* '.' while paused: show the next frame. */
static void step_frame(void)
{
    if (!P.paused)
        toggle_pause();
    while (!V.have && !V.eof) {
        int r = next_frame(&V.pts, NO_SKIP);
        if (r < 0)
            V.eof = 1;
        V.pic = r > 0;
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
    case XK_s:
        if (!SUB.n) {
            osd_show(OSD_TEXT, "No subtitles (a .srt file of the same name)", 2);
        } else {
            char t[400];
            SUB.on = !SUB.on;
            snprintf(t, sizeof(t), SUB.on ? "Subtitles: %s" : "Subtitles off", SUB.file);
            osd_show(OSD_TEXT, t, 2);
        }
        break;
    case XK_z: case XK_x:
        if (SUB.n) {
            char t[64];
            SUB.delay += ks == XK_x ? 0.1 : -0.1;
            if (SUB.delay > -0.05 && SUB.delay < 0.05)
                SUB.delay = 0;
            snprintf(t, sizeof(t), "Subtitles %+.1f s", SUB.delay);
            osd_show(OSD_TEXT, t, 1.5);
        }
        break;
    case XK_d:
        deint_on = !deint_on;
        osd_show(OSD_TEXT, deint_on ? "Deinterlace: auto" : "Deinterlace: off", 1.5);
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

/* -c: one command a line on stdin. Front ends get the answers as lines on
 * stderr: "NAME: time 12.5" and the others of -t. */
static void command(char *s)
{
    char *arg, *e;
    double t;

    while (*s == ' ' || *s == '\t')
        s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
        *--e = 0;
    arg = s + strcspn(s, " \t");
    if (*arg) {
        *arg++ = 0;
        while (*arg == ' ' || *arg == '\t')
            arg++;
    }
    if (!*s || *s == '#')
        return;
    if (P.seek_req)                 /* commands in a row: each after the last */
        do_seek();
    if (!strcmp(s, "pause")) {
        if (!P.paused) toggle_pause();
    } else if (!strcmp(s, "resume") || !strcmp(s, "play")) {
        if (P.paused) toggle_pause();
    } else if (!strcmp(s, "toggle")) {
        toggle_pause();
    } else if (!strcmp(s, "seek") && *arg) {
        t = strtod(arg, &e);
        if (e == arg)
            msg("seek: seconds, or +/- seconds\n");
        else
            request_seek(*arg == '+' || *arg == '-' ? position() + t : t);
    } else if (!strcmp(s, "volume") && *arg) {
        long v = strtol(arg, NULL, 10);
        change_volume((int)(v < 0 ? 0 : v > 100 ? 100 : v) - A.volume);
    } else if (!strcmp(s, "up") || !strcmp(s, "down")) {
        change_volume(*s == 'u' ? 5 : -5);
    } else if (!strcmp(s, "mute")) {
        toggle_mute();
    } else if (!strcmp(s, "step")) {
        step_frame();
    } else if (!strcmp(s, "fullscreen")) {
        x_fullscreen(!X.fs);
    } else if (!strcmp(s, "key") && *arg) {
        /* the keys key() knows: a character, or these names (X's; not
         * XStringToKeysym, whose tables are 55 KB in a static build) */
        static const struct { const char *name; KeySym ks; } names[] = {
            { "space", XK_space }, { "Escape", XK_Escape }, { "Right", XK_Right },
            { "Left", XK_Left }, { "Up", XK_Up }, { "Down", XK_Down },
            { "Page_Up", XK_Page_Up }, { "Page_Down", XK_Page_Down },
            { "Home", XK_Home }, { "F1", XK_F1 },
        };
        KeySym ks = NoSymbol;
        size_t k;
        if (!arg[1])
            ks = (unsigned char)arg[0];     /* Latin-1: the character */
        for (k = 0; k < sizeof(names) / sizeof(names[0]); k++)
            if (!strcmp(arg, names[k].name))
                ks = names[k].ks;
        if (ks == NoSymbol)
            msg("key: no key %s\n", arg);
        else
            key(ks);
    } else if (!strcmp(s, "osd")) {
        osd_show(OSD_TEXT, arg, 2);
    } else if (!strcmp(s, "next") || !strcmp(s, "prev")) {
        P.quit = 1;
        P.end = *s == 'n' ? END_NEXT : END_PREV;
    } else if (!strcmp(s, "quit") || !strcmp(s, "stop")) {
        P.quit = 1;
        P.end = END_QUIT;
    } else if (!strcmp(s, "status")) {
        msg("file %s\n", P.name);
        msg("length %.2f\n", VI.duration);
        msg("time %.2f\n", position());
        msg(P.paused ? "paused\n" : "playing\n");
        msg("volume %d%%%s\n", A.volume, A.muted ? " (muted)" : "");
    } else {
        msg("unknown command: %s%s%s\n", s, *arg ? " " : "", arg);
    }
}

/* Signals (tinyctl.sh: USR1 louder, USR2 softer, URG mute; STOP/CONT pause
 * from outside) and -c's commands. */
static void controls(void)
{
    struct pollfd pf;

    while (sig_up > 0) { sig_up--; change_volume(5); }
    while (sig_down > 0) { sig_down--; change_volume(-5); }
    while (sig_mute > 0) { sig_mute--; toggle_mute(); }
    if (sig_cont) {
        /* stopped from outside: the sound ran dry meanwhile; go on from
         * the picture on screen, as after a pause */
        sig_cont = 0;
        if (!P.paused && !P.seek_req && S) {
            audio_restart(F.shown_pts, 1);
            clock_set(F.shown_pts);
        }
    }
    while (F.cmd && !F.cmd_eof) {
        char buf[256], *nl;
        ssize_t n;
        pf.fd = 0;
        pf.events = POLLIN;
        if (poll(&pf, 1, 0) <= 0)
            break;
        n = read(0, buf, sizeof(buf));
        if (n <= 0) {               /* the front end is gone: so are we */
            F.cmd_eof = 1;
            P.quit = 1;
            P.end = END_QUIT;
            break;
        }
        if (F.len + (size_t)n >= sizeof(F.line))
            F.len = 0;              /* a line too long: dropped */
        memcpy(F.line + F.len, buf, (size_t)n);
        F.len += (size_t)n;
        F.line[F.len] = 0;
        while ((nl = strchr(F.line, '\n')) != NULL) {
            size_t used = (size_t)(nl - F.line) + 1;
            *nl = 0;
            command(F.line);
            memmove(F.line, F.line + used, F.len - used + 1);
            F.len -= used;
        }
    }
}

static void handle_events(void)
{
    int resized = 0;

    controls();
    while (XPending(X.dpy)) {
        XEvent ev;
        XNextEvent(X.dpy, &ev);
        switch (ev.type) {
        case Expose:
            if (ev.xexpose.count == 0)
                P.need_put = 1;
            break;
        case ConfigureNotify:
            if (F.parent && ev.xconfigure.window == F.parent) {
                /* -w: the window we are in changed size; so do we */
                XResizeWindow(X.dpy, X.win, (unsigned)ev.xconfigure.width,
                              (unsigned)ev.xconfigure.height);
                break;
            }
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
        case DestroyNotify:
            if (F.parent && ev.xdestroywindow.window == F.parent) {
                F.gone = 1;         /* and ours with it: nothing more to show */
                P.quit = 1;
                P.end = END_QUIT;
                return;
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
                request_seek((double)P.click_x / X.ww * VI.duration);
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
    if (F.report && !P.paused && !P.seek_req) {     /* -t: every half second */
        if (t - F.last_time >= 0.5) {
            msg("time %.2f\n", position());
            F.last_time = t;
        }
        if (wait < 0 || wait > 0.5)
            wait = 0.5;
    }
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
    if (F.cmd && !F.cmd_eof)        /* -c: a command wakes us too */
        FD_SET(0, &rf);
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
    F.shown_pts = P.seek_to;
    if (F.report || F.cmd)
        msg("length %.2f\n", VI.duration);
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

        if (!V.have && !V.eof) {
            /* Behind (decoding can't keep up): frames more than two frames
             * late won't be shown, so the source can skip work for them;
             * but a picture at least every 0.25 s, as below. */
            double skip = NO_SKIP;
            int r;
            if (!V.preview && !P.paused && now_s() - V.last_shown < 0.25)
                skip = clock_now() - 2.0 / VI.fps;
            r = next_frame(&V.pts, skip);
            if (r < 0) {
                V.eof = 1;
            } else {
                V.pic = r;
                V.have = 1;
            }
        }
        if (V.have) {
            c = clock_now();
            if (V.preview || V.pts <= c) {
                /* too late: skip showing it, unless nothing was shown
                 * for a while (decoding can't keep up) */
                int late = !V.preview && c - V.pts > 2.0 / VI.fps &&
                           !V.eof && now_s() - V.last_shown < 0.25;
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

        if (!V.have && V.eof && (!A.open || A.eof))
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
    int ww = VI.width, wh = VI.height;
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

static void usage(void)
{
    fprintf(stderr, "%s (tinyvid %s)\n", prog, TINYVID_VERSION);
    fprintf(stderr, "usage: %s [-f] [-m] [-n] [-b pulse|oss|tinyalsa] [-s seconds] [-v volume]\n"
            "       [-r n] [-t] [-c] [-w window] %s ...\n",
            prog, NSRCS == 1 ? S->files : "file");
    fprintf(stderr,
        "  -f     fullscreen\n"
        "  -m     start muted\n"
        "  -n     no sound\n"
        "  -b x   sound through x only: pulse (PulseAudio/PipeWire), oss or\n"
        "         tinyalsa (default: the first of these that works)\n"
        "  -s t   start the first file at t seconds\n"
        "  -v n   volume 0..100 (default 100)\n"
        "  -r n   play the files n times; n < 1: until stopped\n"
        "  -t     report the time played every half second, and changes\n"
        "         (lines on stderr: \"%s: time 12.5\", volume, paused ...)\n"
        "  -c     take commands on stdin, one a line: pause, resume, toggle,\n"
        "         seek T (+T, -T), volume N, up, down, mute, step, fullscreen,\n"
        "         key K, osd TEXT, next, prev, quit, status\n"
        "  -w id  play inside that X window (-wid id too)\n"
        "Signals: USR1 louder, USR2 softer, URG mute, STOP/CONT pause, TERM stop.\n"
        "Press h in the window for the keys.\n", prog);
}

int has_extension(const char *path, const char *list)
{
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    size_t n;

    if (!dot || (slash && dot < slash))
        return 0;
    n = strlen(dot);
    while (*list) {
        size_t k = strcspn(list, " ");
        if (k == n) {
            size_t j;
            for (j = 0; j < n; j++) {
                char c = dot[j];
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c - 'A' + 'a');
                if (c != list[j])
                    break;
            }
            if (j == n)
                return 1;
        }
        list += k;
        while (*list == ' ')
            list++;
    }
    return 0;
}

/* The player for path: with one player, that one; else the surest probe. */
static const struct source *pick_source(const char *path)
{
    uint8_t head[64];
    int n = 0, i, best = 0;
    const struct source *s = NULL;
    FILE *f;

    if (NSRCS == 1)
        return SRCS[0];
    memset(head, 0, sizeof(head));
    f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return NULL;
    }
    n = (int)fread(head, 1, sizeof(head), f);
    fclose(f);
    for (i = 0; i < NSRCS; i++) {
        int p = SRCS[i]->probe ? SRCS[i]->probe(head, n, path) : 0;
        if (p > best) {
            best = p;
            s = SRCS[i];
        }
    }
    if (!s)
        fprintf(stderr, "%s: not a file %s plays\n", path, prog);
    return s;
}

int player_main(int argc, char **argv, const struct source *src)
{
    const struct source *one[1];
    one[0] = src;
    return player_main_multi(argc, argv, src->name, one, 1);
}

int player_main_multi(int argc, char **argv, const char *name,
                      const struct source *const *srcs, int nsrcs)
{
    double start = 0;
    int opt, nosound = 0, fullscreen = 0, i, dir = 1, played = 0, res = END_NEXT, rounds = 1;

    SRCS = srcs;
    NSRCS = nsrcs;
    S = srcs[0];
    prog = name;

    A.volume = 100;
    while ((opt = getopt(argc, argv, "fmnb:s:v:r:tcw:h")) != -1) {
        switch (opt) {
        case 'b':
            A.backend = !strcmp(optarg, "pulse") ? AUDIO_BACKEND_PULSE
                      : !strcmp(optarg, "oss") ? AUDIO_BACKEND_OSS
                      : !strcmp(optarg, "tinyalsa") ? AUDIO_BACKEND_TINYALSA
                      : AUDIO_BACKEND_NONE;
            if (A.backend == AUDIO_BACKEND_NONE) {
                fprintf(stderr, "%s: -b: pulse, oss or tinyalsa\n", name);
                return 1;
            }
            break;
        case 'f': fullscreen = 1; break;
        case 'm': A.muted = 1; break;
        case 'n': nosound = 1; break;
        case 's': start = atof(optarg); break;
        case 'r': rounds = atoi(optarg); break;  /* < 1: until stopped */
        case 't': F.report = 1; break;
        case 'c': F.cmd = 1; break;
        case 'w': {                 /* -w id, and mplayer's -wid id */
            const char *v = optarg;
            char *e;
            if (!strcmp(v, "id") && optind < argc)
                v = argv[optind++];
            F.parent = (Window)strtoul(v, &e, 0);
            if (!*v || *e || !F.parent) {
                fprintf(stderr, "%s: -w: a window id (0x3a00007 or decimal)\n", name);
                return 1;
            }
            break;
        }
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
    if (F.parent) {
        XWindowAttributes wa;
        int ok;
        F.gone = 1;                 /* (no X error message for a wrong id) */
        ok = XGetWindowAttributes(X.dpy, F.parent, &wa);
        F.gone = 0;
        if (!ok) {
            fprintf(stderr, "%s: -w: no window 0x%lx\n", name, (unsigned long)F.parent);
            return 1;
        }
    }
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_signal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;   /* (select still wakes up) */
        sigaction(SIGUSR1, &sa, NULL);
        sigaction(SIGUSR2, &sa, NULL);
        sigaction(SIGURG, &sa, NULL);
        sigaction(SIGCONT, &sa, NULL);
    }
    P.count = argc - optind;

    for (i = 0; i >= 0 && i < P.count; ) {
        char msg[300];
        int w, h;

        P.name = argv[optind + i];
        P.index = i;
        memset(&VI, 0, sizeof(VI));
        VF.buf = NULL;              /* while opening: headers only */
        S = pick_source(P.name);
        if (!S || S->open(P.name) < 0 || VI.width <= 0 || VI.height <= 0) {
            if (S)
                S->close();
            S = srcs[0];
            i += dir;               /* skip it, in the direction we go */
            continue;
        }
        if (VI.fps <= 0.5 || VI.fps > 1000)
            VI.fps = 25;
        V.aspect = 0;

        natural_size(&w, &h);
        if (!X.win) {
            x_open(w, h, fullscreen);
            x_resize();
        } else {
            if (!X.fs && !F.parent)
                XResizeWindow(X.dpy, X.win, (unsigned)w, (unsigned)h);
            x_layout();             /* for the size we have until it changes */
        }
        video_alloc();
        if (!nosound)
            audio_init_stream();
        V.have = V.eof = 0;
        x_set_title(P.name);
        sub_load(P.name);
        SUB.shown_pts = -1;
        if (P.count > 1)
            snprintf(msg, sizeof(msg), "[%d/%d] %s", i + 1, P.count,
                     strrchr(P.name, '/') ? strrchr(P.name, '/') + 1 : P.name);
        else
            snprintf(msg, sizeof(msg), "%s",
                     strrchr(P.name, '/') ? strrchr(P.name, '/') + 1 : P.name);
        osd_show(OSD_TEXT, msg, 3);

        res = play(played ? 0 : start);
        played = 1;

        if (res == END_NEXT && i == P.count - 1 && (rounds < 1 || --rounds > 0))
            i = -1;                 /* -r: the list again */
        else if (res == END_NEXT && i == P.count - 1 && A.open) {
            audio_close();          /* the last file: let its sound play out */
            A.open = 0;
        }
        audio_close_stream();
        S->close();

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
