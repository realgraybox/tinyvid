/*
 * xkey - send a key press, a click or a resize to the aviplay window.
 *   xkey key space | xkey click X | xkey resize W H | xkey grab MS [TIMES]
 *   xkey geom   (prints the window size)
 * grab: freeze the X server for MS milliseconds (TIMES times, 50 ms apart),
 * as some window managers do while a window is dragged.
 * Build: cc -o xkey test/xkey.c -lX11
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
        int ok = ch.res_name && !strcmp(ch.res_name, "aviplay");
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
    w = find(d, DefaultRootWindow(d));
    if (!w) {
        fprintf(stderr, "xkey: no aviplay window\n");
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
