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
 * msdump: decode the video of a DivX 3 AVI with msmpeg4.c into raw I420
 * pictures, to compare with FFmpeg's (tests/run.sh).
 *   msdump FRAMES OUT.yuv WIDTH HEIGHT
 * FRAMES: the frames one after another, each as a 4-byte little-endian
 * length and the data (a size 0 frame repeats the last picture).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xvid.h"
#include "msmpeg4.h"

int main(int argc, char **argv)
{
    FILE *f, *o;
    int w, h, n = 0, bad = 0;
    unsigned char l[4];
    uint8_t *buf, *pic;
    ms_dec *d;
    xvid_gbl_init_t gi;

    if (argc != 5 || !(f = fopen(argv[1], "rb")) || !(o = fopen(argv[2], "wb")))
        return 2;
    w = atoi(argv[3]);
    h = atoi(argv[4]);
    memset(&gi, 0, sizeof(gi));
    gi.version = XVID_VERSION;
    xvid_global(NULL, XVID_GBL_INIT, &gi, NULL);
    if (!(d = ms_create(w, h)) || !(buf = malloc(1 << 22)) || !(pic = calloc(1, (size_t)w * h * 2)))
        return 2;
    while (fread(l, 1, 4, f) == 4) {
        int len = l[0] | l[1] << 8 | l[2] << 16 | l[3] << 24, r = 1;
        if (len < 0 || len > (1 << 22) - 64 || fread(buf, 1, len, f) != (size_t)len)
            break;
        memset(buf + len, 0, 64);
        if (len)
            r = ms_decode(d, buf, len, pic, w, XVID_CSP_I420);
        if (r < 0)
            bad++;
        if (r)
            fwrite(pic, 1, (size_t)w * h * 3 / 2, o);
        n++;
    }
    printf("%d frames, %d damaged\n", n, bad);
    ms_destroy(d);
    free(buf);
    free(pic);
    fclose(o);
    fclose(f);
    return 0;
}
