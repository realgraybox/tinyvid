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
 * audio_sim.c - a pretend sound device with the audio.h interface, for
 * testing A/V sync without a sound card. It "plays" in real time.
 *
 * Environment:
 *   SIM_MODE   exact (default) | oss | unknown
 *              oss: queued is reported rounded up to whole fragments,
 *              unknown: audio_queued_frames() returns -1
 *   SIM_FRAG   fragment size in frames for oss mode (default 1024)
 *   SIM_DRIFT  device clock error, e.g. 0.002 = plays 0.2 % fast
 *   SIM_BUF    device buffer in ms (default 500); writes block when full
 *   SIM_WHOLE  1: only whole fragments (SIM_FRAG) are played, a partly
 *              filled one waits, like some OSS drivers
 *   SIM_STALL  1: takes sound but never plays it (a sound server that can't
 *              open a busy card); a write that would wait fails after 2 s,
 *              like the Pulse backend
 *   SIM_DUMP   file: everything written, as raw stereo 16-bit samples
 *              (to compare a decoder's output with ffmpeg's)
 */
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include "audio.h"

static FILE *dump;

static int rate, open_, mode, frag = 1024, bufcap;
static double drift, last;
static int whole, stall;
static double written, played;      /* frames */
static int underruns, starving, peak, win_peak, last_peak, win_frames;
static int clicks, prev_l;  /* sample jumps far beyond the signal's own */

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void advance(void)
{
    double t = now();
    if (written > 0 && !stall)
        played += (t - last) * rate * (1.0 + drift);
    {
        double avail = whole ? (double)((long long)(written / frag) * frag) : written;
        if (played > avail && avail < written) {
            played = avail;         /* waits for a whole fragment */
            if (!starving)
                underruns++;
            starving = 1;
            last = t;
            return;
        }
    }
    if (played > written) {
        played = written;           /* underrun: device waits */
        if (!starving)
            underruns++;
        starving = 1;
    } else if (played < written) {
        starving = 0;
    }
    last = t;
}

int audio_init_backend(enum audio_backend b, int r, int ch)
{
    const char *m = getenv("SIM_MODE"), *e;
    (void)b; (void)ch;
    rate = r;
    mode = !m ? 0 : !strcmp(m, "oss") ? 1 : !strcmp(m, "unknown") ? 2 : 0;
    if ((e = getenv("SIM_FRAG"))) frag = atoi(e);
    drift = (e = getenv("SIM_DRIFT")) ? atof(e) : 0;
    whole = (e = getenv("SIM_WHOLE")) ? atoi(e) : 0;
    stall = (e = getenv("SIM_STALL")) ? atoi(e) : 0;
    bufcap = (int)((double)rate * ((e = getenv("SIM_BUF")) ? atof(e) : 500) / 1000);
    written = played = 0;
    underruns = starving = peak = win_peak = last_peak = win_frames = 0;
    clicks = prev_l = 0;
    if (!dump && (e = getenv("SIM_DUMP")))
        dump = fopen(e, "wb");
    last = now();
    open_ = 1;
    return 0;
}

int audio_init(int r, int ch) { return audio_init_backend(AUDIO_BACKEND_PULSE, r, ch); }

int audio_write(const int16_t *pcm, int frames)
{
    int k;
    if (!open_) return -1;
    for (k = 0; k < 2 * frames; k++) {
        if (pcm[k] > peak) peak = pcm[k];
        if (pcm[k] > win_peak) win_peak = pcm[k];
    }
    for (k = 0; k < frames; k++) {      /* left channel: a step > 3000 */
        int d = pcm[2 * k] - prev_l;
        if (d > 3000 || d < -3000) clicks++;
        prev_l = pcm[2 * k];
    }
    win_frames += frames;
    if (win_frames >= rate / 2) {       /* peak of the last half second */
        last_peak = win_peak;
        win_peak = win_frames = 0;
    }
    {
    double t0 = now();
    for (;;) {
        advance();
        if (written - played + frames <= bufcap) break;
        if (stall && now() - t0 > 2.0) return -1;
        struct timespec ts = { 0, 2000000 };
        nanosleep(&ts, NULL);
    }
    }
    if (written == 0) last = now();
    written += frames;
    if (dump)
        fwrite(pcm, sizeof(int16_t), (size_t)(2 * frames), dump);
    return frames;
}

int audio_sim_true_queued(void)
{
    advance();
    return (int)(written - played);
}

int audio_queued_frames(void)
{
    int q = audio_sim_true_queued();
    if (mode == 2) return -1;
    if (mode == 1) return (q + frag - 1) / frag * frag;
    return q;
}

int audio_fragment_frames(void) { return mode == 1 ? frag : 0; }
static void report(void)
{
    if (open_)
        fprintf(stderr, "SIM underruns=%d peak=%d last=%d clicks=%d\n",
                underruns, peak, last_peak, clicks);
    open_ = 0;
}
void audio_close(void) { report(); }
void audio_drop(void) { report(); }
enum audio_backend audio_get_backend(void)
{
    return mode == 1 ? AUDIO_BACKEND_OSS : AUDIO_BACKEND_PULSE;
}
