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
 * ac3sfuzz.c: gives damaged frames to ac3stereo.c. Meant for the sanitizers.
 *
 *   ac3sfuzz SEED COUNT FILE.ac3 ...
 *
 * Each case is a run of up to 8 frames of one file, damaged in one of six
 * ways; the same SEED gives the same cases. Every buffer has just the size
 * the decoder is told, so that a read beyond it is seen.
 *
 * gcc -g -O1 -std=c99 -I. -fsanitize=address,undefined [-DAC3S_NO_CRC]
 *     -o ac3sfuzz tests/ac3sfuzz.c ac3stereo.c -lm
 * With -DAC3S_NO_CRC the damage gets past the check words and into the decoder.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ac3stereo.h"

static uint32_t state;

static unsigned rnd(unsigned n)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state % n;
}

int main(int argc, char **argv)
{
    static int16_t pcm[2 * AC3S_SAMPLES];
    static uint8_t buf[AC3S_MAX_FRAME];
    long count, i, given = 0, refused = 0, sum = 0;
    int nfile = argc - 3, k;
    uint8_t **data;
    long *len;
    ac3s_dec *d = ac3s_create();

    if (nfile < 1 || !d)
        return 2;
    state = (uint32_t)strtoul(argv[1], NULL, 0) * 2654435761u + 1;
    count = atol(argv[2]);
    data = calloc((size_t)nfile, sizeof(*data));
    len = calloc((size_t)nfile, sizeof(*len));
    for (k = 0; k < nfile; k++) {
        FILE *f = fopen(argv[k + 3], "rb");
        if (!f)
            return 2;
        fseek(f, 0, SEEK_END);
        len[k] = ftell(f);
        rewind(f);
        data[k] = malloc((size_t)len[k]);
        if (fread(data[k], 1, (size_t)len[k], f) != (size_t)len[k])
            return 2;
        fclose(f);
    }
    for (i = 0; i < count; i++) {
        int file = (int)rnd((unsigned)nfile), way = (int)rnd(6), runs = 1 + (int)rnd(8);
        int whole = ac3s_sync(data[file], NULL, NULL);
        long pos = (long)rnd((unsigned)(len[file] / whole)) * whole;
        if (rnd(4) == 0)
            ac3s_reset(d);
        while (runs-- > 0) {
            /* at 44.1 kHz sizes differ, so look for the next frame */
            while (pos + AC3S_HEADER < len[file] && !ac3s_sync(data[file] + pos, NULL, NULL))
                pos++;
            if (pos + AC3S_HEADER >= len[file])
                break;
            whole = ac3s_sync(data[file] + pos, NULL, NULL);
            if (pos + whole > len[file])
                break;
            {
                int size = whole, n, j;
                uint8_t *p;
                memcpy(buf, data[file] + pos, (size_t)whole);
                pos += whole;
                switch (way) {
                case 0:                         /* a few bits */
                    for (n = 1 + (int)rnd(8); n > 0; n--)
                        buf[rnd((unsigned)size)] ^= (uint8_t)(1 << rnd(8));
                    break;
                case 1:                         /* bits of the first block */
                    for (n = 1 + (int)rnd(4); n > 0; n--)
                        buf[5 + rnd(60)] ^= (uint8_t)(1 << rnd(8));
                    break;
                case 2:                         /* a piece is missing */
                    j = 5 + (int)rnd((unsigned)size - 5);
                    n = 1 + (int)rnd((unsigned)(size - j));
                    memmove(buf + j, buf + j + n, (size_t)(size - j - n));
                    break;
                case 3:                         /* cut short */
                    size = (int)rnd((unsigned)size + 1);
                    break;
                case 4:                         /* noise after the header */
                    for (j = 5 + (int)rnd(100); j < size; j++)
                        buf[j] = (uint8_t)rnd(256);
                    buf[5] = (uint8_t)((buf[5] & 7) | rnd(9) << 3);
                    break;
                default:                        /* noise; another size */
                    for (j = 2; j < size; j++)
                        buf[j] = (uint8_t)rnd(256);
                    buf[4] = (uint8_t)(rnd(3) << 6 | rnd(38));
                    buf[5] = (uint8_t)(rnd(9) << 3 | rnd(8));
                }
                p = malloc((size_t)(size ? size : 1));
                memcpy(p, buf, (size_t)size);
                n = ac3s_decode(d, p, size, pcm);
                if (n != 0 && n != AC3S_SAMPLES) {
                    fprintf(stderr, "case %ld: returned %d\n", i, n);
                    return 1;
                }
                free(p);
                for (j = 0; j < 2 * n; j++)
                    if (pcm[j] > 100)           /* also for MemorySanitizer */
                        sum++;
                given += n != 0;
                refused += n == 0;
            }
        }
    }
    printf("%ld cases, %ld frames decoded, %ld refused (%ld)\n", count, given, refused, sum);
    for (k = 0; k < nfile; k++)
        free(data[k]);
    free(data);
    free(len);
    ac3s_destroy(d);
    return 0;
}
