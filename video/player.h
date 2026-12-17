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
 * player.h - the part all tinyvid players share: the X11 window and its
 * picture, on-screen text, keys and mouse, sound output with the sound
 * card as the clock, jumps, pause, volume, several files in a row.
 *
 * A player is a "source": it opens a file, decodes pictures into the
 * buffer it is given, delivers sound, and jumps. It fills in VI when a
 * file is opened and calls player_main() from its main().
 */
#ifndef TINYVID_PLAYER_H
#define TINYVID_PLAYER_H

#include <stddef.h>
#include <stdint.h>

/* Pixel formats of the picture buffers: the display's. */
enum { PIX_BGRA32, PIX_RGB565, PIX_RGB555 };

/* About the open file; the source fills it in open(). */
struct vinfo {
    int    width, height;   /* picture size */
    double fps;             /* frames per second */
    double duration;        /* seconds */
    double aspect;          /* width / height as it should be seen; 0: square pixels */
    int    audio_rate;      /* sample rate of the sound; 0: no sound */
};
extern struct vinfo VI;

/* Where the source decodes a picture to: VI.width x VI.height pixels of
 * VF.format, VF.stride bytes per row. VF.buf is NULL while the file is
 * being opened (decode headers only then). Read it again after calling
 * vid_set_size(): the buffer may have moved. */
struct vframe {
    uint8_t *buf;
    int      stride;
    int      format;        /* PIX_* */
    int      bpp;           /* bytes per pixel: 4 or 2 */
    int      interlaced;    /* set by the source: this picture is two fields
                               (the player then deinterlaces it, 'd') */
    double   skip_before;   /* set by the player for each video() call:
                               frames before this time will not be shown
                               (playing is behind), so the source need not
                               make their pictures, may leave out frames
                               nothing else needs (B-frames) and may jump to
                               a key frame up to this time. Else NO_SKIP. */
};
#define NO_SKIP (-1e30)
extern struct vframe VF;

struct source {
    const char *name;       /* program name: messages, window class */
    const char *files;      /* for the usage line, e.g. "file.avi" */

    /* Open a file and fill in VI. Prints a line about the file, or why it
     * can't be played. 0 = playable. */
    int    (*open)(const char *path);
    void   (*close)(void);

    /* Decode the next frame into VF. *pts: its time. Returns 1 if VF holds
     * a new picture, 0 if not (the frame repeats the last picture, or no
     * picture yet), -1 at the end. */
    int    (*video)(double *pts);

    /* Position the video for time t; from: where playing is now (a jump
     * forward must not land before it). Returns the time of the first
     * frame to show; frames before it are decoded without being shown. */
    double (*seek)(double t, double from);

    /* Sound: start at time t, sample exact, then read stereo 16-bit frames
     * at VI.audio_rate, up to max at a time; 0 at the end. */
    void   (*audio_seek)(double t);
    int    (*audio_read)(int16_t *pcm, int max);

    /* How sure this player is that it plays the file, from its first bytes
     * (head, n of them) and its name: 2 = its format, 1 = its name's
     * extension, 0 = not. Used when one program has several players. */
    int    (*probe)(const uint8_t *head, int n, const char *path);
};

/* For the source */
void   vid_set_size(int w, int h);  /* the stream has another picture size */
void   vid_set_aspect(double a);    /* the stream has another display aspect */
double now_s(void);
void  *xrealloc(void *p, size_t n);
void   msg(const char *fmt, ...);   /* "<name>: ..." on stderr */

int    player_main(int argc, char **argv, const struct source *src);

/* Several players in one program (tinyvid): each file goes to the player
 * whose probe is surest. name is the program's name for messages. */
int    player_main_multi(int argc, char **argv, const char *name,
                         const struct source *const *srcs, int n);

/* For probes: does the file name end in one of the extensions in list
 * (e.g. ".mpg .mpeg"), case ignored? */
int    has_extension(const char *path, const char *list);

#endif
