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
 *
 * ac3sdump.c: an .ac3 file to raw sound (16-bit stereo, the machine's byte
 * order), by ac3stereo.c.
 *
 *   ac3sdump IN OUT        OUT may be - for standard output
 *   ac3sdump -t N IN       decode N times, write nothing (to measure time)
 *
 * gcc -Os -std=c99 -I. [-DAC3S_NO_DITHER] -o ac3sdump tests/ac3sdump.c ac3stereo.c -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ac3stereo.h"

int main(int argc, char **argv)
{
    static int16_t pcm[2 * AC3S_SAMPLES];
    int times = 0, rate = 0, bitrate = 0, r;
    long len, pos, frames = 0, lost = 0;
    uint8_t *data;
    FILE *in, *out = NULL;
    ac3s_dec *d;

    if (argc == 4 && !strcmp(argv[1], "-t"))
        times = atoi(argv[2]);
    else if (argc != 3) {
        fprintf(stderr, "usage: ac3sdump IN OUT | ac3sdump -t N IN\n");
        return 2;
    }
    in = fopen(times ? argv[3] : argv[1], "rb");
    if (!in || fseek(in, 0, SEEK_END) || (len = ftell(in)) < 0 || fseek(in, 0, SEEK_SET)) {
        fprintf(stderr, "ac3sdump: can't read the file\n");
        return 1;
    }
    data = malloc((size_t)len + 1);
    d = ac3s_create();
    if (!data || !d || fread(data, 1, (size_t)len, in) != (size_t)len) {
        fprintf(stderr, "ac3sdump: can't load the file\n");
        return 1;
    }
    fclose(in);
    if (!times) {
        out = strcmp(argv[2], "-") ? fopen(argv[2], "wb") : stdout;
        if (!out) {
            fprintf(stderr, "ac3sdump: can't write %s\n", argv[2]);
            return 1;
        }
    }
    for (r = 0; r < (times ? times : 1); r++) {
        ac3s_reset(d);
        for (pos = 0; len - pos >= AC3S_HEADER; ) {
            int size = ac3s_sync(data + pos, &rate, &bitrate);
            int have = size < len - pos ? size : (int)(len - pos);
            int n = size ? ac3s_decode(d, data + pos, have, pcm) : 0;
            if (!n) {
                pos++;
                lost++;
                continue;
            }
            pos += have;
            frames++;
            if (out && fwrite(pcm, 4, (size_t)n, out) != (size_t)n) {
                fprintf(stderr, "ac3sdump: write error\n");
                return 1;
            }
        }
    }
    fprintf(stderr, "%ld frames, %d Hz, %d bit/s, %ld bytes skipped\n",
            frames, rate, bitrate, lost);
    if (out && fclose(out)) {
        fprintf(stderr, "ac3sdump: write error\n");
        return 1;
    }
    ac3s_destroy(d);
    free(data);
    return 0;
}
