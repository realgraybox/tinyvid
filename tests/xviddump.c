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
 * Test: decode an MPEG-4 stream (.m4v) with xvidcore into one picture
 * format, and print a checksum of all the pictures; tests/run.sh compares
 * that of xvidcore as tinyvid builds it (XVID_TRIM=1) with that of all of
 * its decoder (XVID_TRIM=0).
 *
 *   tests/xviddump file.m4v csp      (csp: xvid.h's XVID_CSP_BGRA, ...)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "xvid.h"

#define STRIDE (1920 * 4)
static uint8_t out[STRIDE * 1088];
static uint32_t tab[256];

static uint32_t crc32(uint32_t c, const uint8_t *p, size_t n)  /* (zlib's) */
{
    if (!tab[1]) {
        uint32_t i, k, v;
        for (i = 0; i < 256; i++) {
            for (v = i, k = 0; k < 8; k++)
                v = v & 1 ? (v >> 1) ^ 0xedb88320u : v >> 1;
            tab[i] = v;
        }
    }
    c = ~c;
    while (n--)
        c = tab[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}

int main(int argc, char **argv)
{
    xvid_gbl_init_t gi;
    xvid_dec_create_t dc;
    xvid_dec_frame_t fr;
    xvid_dec_stats_t st;
    FILE *f;
    uint8_t *buf, *p;
    long n, left;
    uint32_t crc = 0;
    int csp, bpp, pictures = 0, w = 0, h = 0, y, guard;

    if (argc != 3 || !(f = fopen(argv[1], "rb"))) {
        fprintf(stderr, "usage: xviddump file.m4v csp\n");
        return 2;
    }
    csp = atoi(argv[2]);
    bpp = csp == XVID_CSP_BGRA ? 4 : csp == XVID_CSP_I420 ? 1 : 2;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    rewind(f);
    buf = calloc(1, (size_t)n + 64);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n)
        return 1;
    fclose(f);

    memset(&gi, 0, sizeof(gi));
    gi.version = XVID_VERSION;
    xvid_global(NULL, XVID_GBL_INIT, &gi, NULL);
    memset(&dc, 0, sizeof(dc));
    dc.version = XVID_VERSION;
    if (xvid_decore(NULL, XVID_DEC_CREATE, &dc, NULL) < 0)
        return 1;

    for (p = buf, left = n, guard = 0; guard < 1000000; guard++) {
        int used;
        memset(&fr, 0, sizeof(fr));
        memset(&st, 0, sizeof(st));
        fr.version = XVID_VERSION;
        st.version = XVID_VERSION;
        fr.general = XVID_LOWDELAY;
        fr.bitstream = left > 0 ? p : NULL;
        fr.length = left > 0 ? (int)left : -1;     /* -1: the last pictures */
        fr.output.csp = csp;
        fr.output.plane[0] = out;
        fr.output.stride[0] = STRIDE;
        used = xvid_decore(dc.handle, XVID_DEC_DECODE, &fr, &st);
        if (st.type == XVID_TYPE_VOL) {
            w = st.data.vol.width;
            h = st.data.vol.height;
        }
        if (st.type > 0) {      /* the picture's rows (I420: and its chroma) */
            pictures++;
            for (y = 0; y < (bpp == 1 ? h * 3 / 2 : h) && y < 1088; y++)
                crc = crc32(crc, out + (size_t)y * STRIDE, (size_t)w * (size_t)bpp);
        }
        if (left <= 0) {
            if (st.type <= 0)
                break;
            continue;
        }
        if (used <= 0)
            break;
        p += used;
        left -= used;
    }
    printf("%d pictures, crc %08x\n", pictures, (unsigned)crc);
    xvid_decore(dc.handle, XVID_DEC_DESTROY, NULL, NULL);
    free(buf);
    return 0;
}
