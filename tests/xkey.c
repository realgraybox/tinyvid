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
 * xkey - send a key press, a click or a resize to the aviplay window.
 *   xkey key space | xkey click X | xkey resize W H | xkey grab MS [TIMES]
 *   xkey geom   (prints the window size)
 *   xkey grabresize W H MS: freeze the server, resize the window, wait MS,
 *   release: the player then gets the resize together with other events
 *   xkey racesize W H: with the server frozen (a picture in flight, the next
 *   one waiting), deliver a resize and the player's "picture done" marker
 *   in one batch: the order a window manager can produce
 * grab: freeze the X server for MS milliseconds (TIMES times, 50 ms apart),
 * as some window managers do while a window is dragged.
 * xkey host W H: a front end's window for -w: prints its id, then takes
 *   lines on stdin: "resize W H", "child" (prints the player window's size
 *   and whether it is inside), "destroy" (the window, and ends)
 * Build: cc -o xkey tests/xkey.c -lX11
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <unistd.h>

static Window find(Display *d, Window w)
{
    Window r, p, *kids, found = 0;
    unsigned n, i;
    XClassHint ch;

    if (XGetClassHint(d, w, &ch)) {
        int ok = ch.res_class && !strcmp(ch.res_class, "Tinyvid");
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
        if (ok)
            return w;
    }
    if (!XQueryTree(d, w, &r, &p, &kids, &n))
        return 0;
    for (i = 0; i < n && !found; i++)
        found = find(d, kids[i]);
    if (kids)
        XFree(kids);
    return found;
}

int main(int argc, char **argv)
{
    Display *d = XOpenDisplay(NULL);
    Window w;
    XEvent ev;

    if (!d || argc < 2)
        return 2;
    if (!strcmp(argv[1], "grab")) {
        int i, n = argc > 3 ? atoi(argv[3]) : 1;
        for (i = 0; i < n; i++) {
            XGrabServer(d);
            XSync(d, False);
            usleep((useconds_t)atoi(argv[2]) * 1000);
            XUngrabServer(d);
            XSync(d, False);
            usleep(50000);
        }
        XCloseDisplay(d);
        return 0;
    }
    if (!strcmp(argv[1], "host") && argc > 3) {
        char line[100];
        Window host = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0,
                                          (unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]),
                                          0, 0, 0);
        XMapWindow(d, host);
        XSync(d, False);
        printf("0x%lx\n", (unsigned long)host);
        fflush(stdout);
        while (fgets(line, sizeof(line), stdin)) {
            int cw, ch;
            if (sscanf(line, "resize %d %d", &cw, &ch) == 2) {
                XResizeWindow(d, host, (unsigned)cw, (unsigned)ch);
            } else if (!strncmp(line, "child", 5)) {
                Window c = find(d, host), r, p, *kids;
                unsigned n;
                XWindowAttributes a;
                if (!c || c == host) {
                    printf("no player window inside\n");
                } else {
                    XGetWindowAttributes(d, c, &a);
                    XQueryTree(d, c, &r, &p, &kids, &n);
                    if (kids)
                        XFree(kids);
                    printf("player window %dx%d, %s\n", a.width, a.height,
                           p == host ? "inside" : "elsewhere");
                }
            } else if (!strncmp(line, "destroy", 7)) {
                break;
            }
            XSync(d, False);
            fflush(stdout);
        }
        XDestroyWindow(d, host);
        XSync(d, False);
        XCloseDisplay(d);
        return 0;
    }
    {   /* a player started just before (slow under AddressSanitizer)
           may not have its window yet: wait up to 10 s */
        int tries;
        for (tries = 0; !(w = find(d, DefaultRootWindow(d))) && tries < 200; tries++)
            usleep(50000);
    }
    if (!w) {
        fprintf(stderr, "xkey: no player window\n");
        return 1;
    }
    memset(&ev, 0, sizeof(ev));
    if (!strcmp(argv[1], "key")) {
        ev.xkey.type = KeyPress;
        ev.xkey.display = d;
        ev.xkey.window = w;
        ev.xkey.keycode = XKeysymToKeycode(d, XStringToKeysym(argv[2]));
        XSendEvent(d, w, True, KeyPressMask, &ev);
    } else if (!strcmp(argv[1], "click")) {
        ev.xbutton.type = ButtonPress;
        ev.xbutton.display = d;
        ev.xbutton.window = w;
        ev.xbutton.button = Button1;
        ev.xbutton.x = atoi(argv[2]);
        XSendEvent(d, w, True, ButtonPressMask, &ev);
    } else if (!strcmp(argv[1], "grabresize") && argc > 4) {
        XGrabServer(d);
        XResizeWindow(d, w, (unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]));
        XSync(d, False);
        usleep((useconds_t)atoi(argv[4]) * 1000);
        XUngrabServer(d);
    } else if (!strcmp(argv[1], "racesize") && argc > 3) {
        XEvent c, m;
        XGrabServer(d);
        XSync(d, False);
        usleep(150000);             /* the player presents meanwhile */
        memset(&c, 0, sizeof(c));
        c.xconfigure.type = ConfigureNotify;
        c.xconfigure.event = c.xconfigure.window = w;
        c.xconfigure.width = atoi(argv[2]);
        c.xconfigure.height = atoi(argv[3]);
        memset(&m, 0, sizeof(m));
        m.xproperty.type = PropertyNotify;
        m.xproperty.window = w;
        m.xproperty.atom = XInternAtom(d, "_TINYVID_FENCE", False);
        XSendEvent(d, w, False, StructureNotifyMask, &c);
        XSendEvent(d, w, False, PropertyChangeMask, &m);
        XSync(d, False);
        usleep(100000);
        XResizeWindow(d, w, (unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]));
        XUngrabServer(d);
    } else if (!strcmp(argv[1], "geom")) {
        XWindowAttributes a;
        XGetWindowAttributes(d, w, &a);
        printf("%dx%d\n", a.width, a.height);
    } else if (!strcmp(argv[1], "resize") && argc > 3) {
        XResizeWindow(d, w, (unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]));
    } else {
        return 2;
    }
    XSync(d, False);
    XCloseDisplay(d);
    return 0;
}
