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
 * m12fuzz.c: feed damaged versions of files to the decoder. Build it with
 * -fsanitize=address,undefined. The runs first..first+count-1 depend on their
 * number only, so that each can be repeated alone.
 *
 *   m12fuzz first count file...
 *
 * Written by Claude (Anthropic). Same license as mpeg12dec.c.
 */
#define _XOPEN_SOURCE 500
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "mpeg12dec.h"

#define MAX_LEN 150000

static uint32_t state;
static unsigned long run_no;

static uint32_t rnd(uint32_t n)         /* 0..n-1; xorshift */
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return n ? state % n : 0;
}

static void hang(int s)
{
    char t[64];
    int n = sprintf(t, "run %lu hangs\n", run_no);
    (void)s;
    if (write(2, t, (size_t)n) < 0)
        _exit(4);
    _exit(3);
}

static int damage(uint8_t *b, int n)
{
    int k, i, len, at;
    switch (rnd(8)) {
    case 0:                             /* bits flipped, few or many */
    case 1:
        for (k = 1 << rnd(10); k > 0; k--)
            b[rnd((uint32_t)n)] ^= (uint8_t)(1 << rnd(8));
        break;
    case 2:                             /* bytes changed */
        for (k = 1 << rnd(8); k > 0; k--)
            b[rnd((uint32_t)n)] = (uint8_t)rnd(256);
        break;
    case 3:                             /* pieces cut out */
        for (k = 1 + (int)rnd(8); k > 0 && n > 100; k--) {
            len = 1 + (int)rnd((uint32_t)n / 8);
            at = (int)rnd((uint32_t)(n - len));
            memmove(b + at, b + at + len, (size_t)(n - at - len));
            n -= len;
        }
        break;
    case 4:                             /* cut short */
        n = 1 + (int)rnd((uint32_t)n);
        break;
    case 5:                             /* a stretch of noise */
        len = 1 + (int)rnd((uint32_t)n / 4);
        at = (int)rnd((uint32_t)(n - len));
        for (i = 0; i < len; i++)
            b[at + i] = (uint8_t)rnd(256);
        break;
    case 6:                             /* the bits after start codes: headers */
        for (i = 0; i + 16 < n; i++)
            if (!b[i] && !b[i + 1] && b[i + 2] == 1 && rnd(4) == 0 && (b[i + 3] == 0 || b[i + 3] > 0xAF))
                b[i + 3 + rnd(13)] ^= (uint8_t)(1 << rnd(8));
        break;
    default:                            /* start codes put anywhere, or noise only */
        if (rnd(4) == 0) {
            for (i = 0; i < n; i++)
                b[i] = (uint8_t)rnd(256);
        }
        for (k = 1 + (int)rnd(60); k > 0 && n > 8; k--) {
            static const uint8_t c[8] = { 0, 1, 2, 0xB3, 0xB5, 0xB5, 0xB8, 0xB7 };
            at = (int)rnd((uint32_t)n - 4);
            b[at] = b[at + 1] = 0;
            b[at + 2] = 1;
            b[at + 3] = c[rnd(8)];
        }
    }
    return n;
}

int main(int argc, char **argv)
{
    unsigned long first, count, frames = 0;
    uint8_t *b = malloc(MAX_LEN);
    int files = argc - 3;

    if (files < 1 || !b)
        return 2;
    first = strtoul(argv[1], NULL, 10);
    count = strtoul(argv[2], NULL, 10);
    signal(SIGALRM, hang);
    for (run_no = first; run_no < first + count; run_no++) {
        FILE *f;
        long size;
        int n, at, r, mode, sum = 0;
        m12_dec *d;

        state = (uint32_t)(run_no * 2654435761UL) ^ 0x5eed1234;
        if (!state)
            state = 1;
        for (r = 0; r < 8; r++)
            rnd(1);
        f = fopen(argv[3 + rnd((uint32_t)files)], "rb");
        if (!f)
            return 2;
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        n = 2000 + (int)rnd(MAX_LEN - 2000);
        fseek(f, rnd(4) == 0 && size > n ? (long)rnd((uint32_t)(size - n)) : 0, SEEK_SET);
        n = (int)fread(b, 1, (size_t)n, f);
        fclose(f);
        if (n < 16)
            continue;
        for (r = 1 + (int)rnd(3); r > 0 && n > 16; r--)
            n = damage(b, n);

        alarm(60);
        d = m12_create();
        mode = (int)rnd(3);
        for (at = 0, r = M12_MORE; r != M12_ERROR; ) {
            uint8_t *piece = NULL;      /* its own memory: reads past it show */
            int len = mode == 0 ? n : 1 + (int)rnd(mode == 1 ? 50 : 5000);
            if (len > n - at)
                len = n - at;
            if (len > 0) {
                piece = malloc((size_t)len);
                if (!piece)
                    return 2;
                memcpy(piece, b + at, (size_t)len);
                m12_feed(d, piece, len, rnd(2) ? at : M12_NO_PTS);
                at += len;
            } else {
                m12_flush(d);
            }
            while ((r = m12_next(d)) > M12_MORE && r != M12_END) {
                const m12_seq *s = m12_sequence(d);
                if (r == M12_PICTURE && rnd(8) == 0)
                    m12_skip(d);
                if (r == M12_FRAME) {
                    const m12_frame *g = m12_frame_get(d);
                    int p, y, x, fmt = (int)rnd(3);
                    frames++;
                    if (rnd(4) == 0) {
                        int st = s->width * (fmt ? 2 : 4);
                        uint8_t *rgb = malloc((size_t)st * s->height);
                        if (!rgb)
                            return 2;
                        m12_to_rgb(d, g, rgb, st, fmt);
                        sum += rgb[(size_t)st * s->height - 1];
                        free(rgb);
                    }
                    for (p = 0; p < 3; p++) {
                        int w = p ? s->coded_width / 2 : s->coded_width;
                        int h = p && s->chroma == 420 ? s->coded_height / 2 : s->coded_height;
                        for (y = 0; y < h; y += 7)
                            for (x = 0; x < w; x += 13)
                                sum += g->plane[p][(size_t)y * g->stride[p] + x];
                    }
                }
            }
            free(piece);
            if (r == M12_END)
                break;
            if (rnd(200) == 0)
                m12_reset(d, (int)rnd(2));
        }
        m12_destroy(d);
        if (sum == 123456789)           /* the sum has to be made */
            putchar(' ');
        if (r == M12_ERROR)
            printf("run %lu: out of memory\n", run_no);
        if (run_no % 1000 == 999)
            fprintf(stderr, "run %lu, %lu frames\n", run_no, frames);
    }
    printf("runs %lu to %lu: %lu frames, no fault\n", first, run_no - 1, frames);
    free(b);
    return 0;
}
