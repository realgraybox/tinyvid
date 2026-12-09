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
 * fakewm - just enough of a window manager to test EWMH fullscreen:
 * announces _NET_WM_STATE_FULLSCREEN, maps windows, and answers
 * _NET_WM_STATE requests by resizing the window and setting the property.
 * Build: cc -o fakewm tests/fakewm.c -lX11
 */
#include <stdio.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    Window root;
    Atom state, fs, sup;
    int sw, sh, ox = 0, oy = 0;
    unsigned ow = 0, oh = 0;

    if (!d)
        return 1;
    root = DefaultRootWindow(d);
    sw = DisplayWidth(d, 0);
    sh = DisplayHeight(d, 0);
    state = XInternAtom(d, "_NET_WM_STATE", False);
    fs = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
    sup = XInternAtom(d, "_NET_SUPPORTED", False);
    XSelectInput(d, root, SubstructureRedirectMask | SubstructureNotifyMask);
    XChangeProperty(d, root, sup, XA_ATOM, 32, PropModeReplace, (unsigned char *)&fs, 1);
    XSync(d, False);
    for (;;) {
        XEvent ev;
        XNextEvent(d, &ev);
        if (ev.type == MapRequest) {
            XMapWindow(d, ev.xmaprequest.window);
        } else if (ev.type == ConfigureRequest) {
            XWindowChanges wc;
            wc.x = ev.xconfigurerequest.x;
            wc.y = ev.xconfigurerequest.y;
            wc.width = ev.xconfigurerequest.width;
            wc.height = ev.xconfigurerequest.height;
            XConfigureWindow(d, ev.xconfigurerequest.window,
                             (unsigned)ev.xconfigurerequest.value_mask & 15, &wc);
        } else if (ev.type == ClientMessage && ev.xclient.message_type == state &&
                   (Atom)ev.xclient.data.l[1] == fs) {
            Window w = ev.xclient.window, r;
            int on = (int)ev.xclient.data.l[0];
            unsigned bw, dp;
            printf("fakewm: fullscreen %s\n", on ? "on" : "off");
            fflush(stdout);
            if (on) {
                XGetGeometry(d, w, &r, &ox, &oy, &ow, &oh, &bw, &dp);
                XMoveResizeWindow(d, w, 0, 0, (unsigned)sw, (unsigned)sh);
                XChangeProperty(d, w, state, XA_ATOM, 32, PropModeReplace,
                                (unsigned char *)&fs, 1);
            } else {
                XMoveResizeWindow(d, w, ox, oy, ow, oh);
                XDeleteProperty(d, w, state);
            }
        }
    }
}
