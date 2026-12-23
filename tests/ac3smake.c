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
 * ac3smake.c: makes AC-3 test streams that encoders don't make, by rewriting
 * others. It includes the decoder, to know where the blocks begin.
 *
 *   ac3smake -b N IN OUT   the same stream with bsid N, check words renewed
 *   ac3smake -d IN OUT     a 2/0 stream as dual mono (1+1). IN must have no
 *                          coupling and no rematrixing. In block 0 dynrng is
 *                          set to a half (0xe0); dynrng2 is not sent in block
 *                          0 and is a quarter (0xc0) from block 3 on.
 *                          Every optional field of bsi is there.
 *
 *   ac3smake -z OUT        3/2 with LFE at 32 kHz, every SNR offset 0 and so
 *                          no mantissas (7.2.2.1.1), noise from 1 kHz up if
 *                          the dither flags work: they are on in blocks 0-2
 *
 *   ffmpeg -i x.wav -c:a ac3 -b:a 384k -channel_coupling 0 -stereo_rematrixing 0 IN
 *
 * gcc -std=c99 -I. -o ac3smake tests/ac3smake.c -lm
 */
#include "../ac3stereo.c"
#include <stdio.h>

static uint8_t out[AC3S_MAX_FRAME];
static int opos;

static void put(unsigned v, int n)
{
    while (n-- > 0) {
        if (v >> n & 1)
            out[opos >> 3] |= (uint8_t)(128 >> (opos & 7));
        opos++;
    }
}

static void copy(bits_t *b, int n)
{
    while (n-- > 0)
        put(get(b, 1), 1);
}

/* 7.10.1: both check words of a frame */
static void renew_crc(const ac3s_dec *d, uint8_t *p, int size)
{
    int part = ((size >> 2) + (size >> 4)) * 2, i, k;
    unsigned r;
    p[2] = p[3] = 0;
    for (r = 0, i = 2; i < part; i++)
        r = ((r << 8) & 0xffff) ^ d->crc[(r >> 8) ^ p[i]];
    /* crc1 = what the shift register must hold after 16 bits, so that the
     * rest brings it to 0: go back, bit by bit */
    for (k = (part - 4) * 8 + 16; k > 0; k--)
        r = (r & 1 ? r ^ 0x18005 : r) >> 1;
    p[2] = (uint8_t)(r >> 8);
    p[3] = (uint8_t)r;
    p[size - 2] = p[size - 1] = 0;
    for (r = 0, i = 2; i < size - 2; i++)
        r = ((r << 8) & 0xffff) ^ d->crc[(r >> 8) ^ p[i]];
    p[size - 2] = (uint8_t)(r >> 8);
    p[size - 1] = (uint8_t)r;
    if (!crc_ok(d, p + 2, part - 2) || !crc_ok(d, p + 2, size - 2)) {
        fprintf(stderr, "ac3smake: wrong check words\n");
        exit(1);
    }
}

static int dual_mono(ac3s_dec *d, const uint8_t *p, int size)
{
    bits_t b, e;
    int blk, i, n, nsize;
    uint8_t sw[5];

    memset(out, 0, sizeof(out));
    memset(&d->f, 0, sizeof(d->f));
    d->f.fscod = p[4] >> 6;
    b.p = e.p = p;
    b.pos = e.pos = 40;
    b.end = e.end = size * 8 - 18;
    b.bad = e.bad = 0;
    if (read_bsi(&d->f, &e) < 0 || d->f.acmod != 2)
        return -1;
    /* syncinfo, one bit rate up: more side information must fit in */
    memcpy(out, p, 5);
    out[4] += 2;
    opos = 40;
    copy(&b, 8);
    get(&b, 3);
    put(0, 3);                                  /* acmod */
    get(&b, 2);                                 /* no dsurmod */
    copy(&b, 1 + 5);
    for (i = 0; i < 3; i++) {
        static const int len[3] = { 8, 8, 7 };
        n = (int)get(&b, 1);
        put((unsigned)n, 1);
        if (n)
            copy(&b, len[i]);
    }
    put(27, 5);                                 /* dialnorm2 */
    put(1, 1); put(0x5a, 8);                    /* compr2 */
    put(1, 1); put(0xff, 8);                    /* langcod2 */
    put(1, 1); put(0x33, 7);                    /* mixlevel2, roomtyp2 */
    copy(&b, 2);                                /* copyrightb, origbs */
    if (get(&b, 3))                             /* no time codes, no addbsi */
        return -1;
    put(1, 1); put(0x1234, 14);                 /* timecod1 */
    put(1, 1); put(0x2bcd, 14);                 /* timecod2 */
    put(1, 1); put(2, 6);                       /* addbsi: 3 bytes */
    put(0xffff, 16); put(0x77, 8);
    for (blk = 0; blk < BLOCKS; blk++) {
        if (read_block(d, &e, blk, sw) < 0 || d->f.cplinu)
            return -1;
        copy(&b, 4);
        if (get(&b, 1))
            get(&b, 8);
        put(blk == 0, 1);
        if (blk == 0)
            put(0xe0, 8);
        put(blk == 3, 1);                       /* dynrng2e */
        if (blk == 3)
            put(0xc0, 8);
        n = (int)get(&b, 1);                    /* cplstre, cplinu */
        put((unsigned)n, 1);
        if (n)
            copy(&b, 1);
        if (get(&b, 1) && get(&b, 4))           /* no rematstr */
            return -1;
        copy(&b, e.pos - b.pos);
    }
    nsize = ac3s_sync(out, NULL, NULL);
    if (!nsize || opos > nsize * 8 - 18)
        return -1;
    renew_crc(d, out, nsize);
    return nsize;
}

/* A frame written from the syntax in 5.3 alone. dynrng is not sent. */
static int no_snr(const ac3s_dec *d, int count, FILE *fo)
{
    int blk, ch, i, size;
    memset(out, 0, sizeof(out));
    opos = 0;
    put(0x0b77, 16); put(0, 16); put(2, 2); put(20, 6);     /* 192 kbit/s */
    put(8, 5); put(0, 3); put(7, 3); put(0, 2); put(0, 2); put(1, 1);
    put(27, 5); put(0, 3 + 2 + 3);              /* no optional fields */
    for (blk = 0; blk < BLOCKS; blk++) {
        put(0, 5);                              /* blksw */
        put(blk < 3 ? 31 : 0, 5);               /* dithflag */
        put(0, 1);                              /* dynrnge */
        put(blk == 0, 1);                       /* cplstre, cplinu: off */
        if (blk == 0)
            put(0, 1);
        for (ch = 0; ch < 5; ch++)
            put(blk == 0 ? 3 : 0, 2);           /* D45 */
        put(blk == 0, 1);
        if (blk == 0) {
            for (ch = 0; ch < 5; ch++)
                put(0, 6);                      /* 73 bins */
            for (ch = 0; ch < 5; ch++) {
                put(6, 4);
                for (i = 0; i < 6; i++)         /* (73 - 1 + 9) / 12 */
                    put(62, 7);                 /* 2, 2, 2: no change */
                put(0, 2);
            }
            put(6, 4); put(62, 7); put(62, 7);
        }
        put(blk == 0, 1);                       /* baie */
        if (blk == 0)
            put(0, 11);
        put(blk == 0, 1);                       /* snroffste */
        if (blk == 0) {
            put(0, 6);
            for (ch = 0; ch < 6; ch++)
                put(0, 4 + 3);
        }
        put(0, 1);                              /* deltbaie */
        put(0, 1);                              /* skiple */
    }
    size = ac3s_sync(out, NULL, NULL);
    renew_crc(d, out, size);
    for (i = 0; i < count; i++)
        fwrite(out, 1, (size_t)size, fo);
    return count;
}

int main(int argc, char **argv)
{
    static uint8_t in[AC3S_MAX_FRAME];
    int dual = argc == 4 && !strcmp(argv[1], "-d"), size, n = 0;
    int bsid = argc == 5 && !strcmp(argv[1], "-b") ? atoi(argv[2]) : -1;
    ac3s_dec *d = ac3s_create();
    FILE *fi, *fo;

    if (d && argc == 3 && !strcmp(argv[1], "-z") && (fo = fopen(argv[2], "wb")) != NULL) {
        no_snr(d, 20, fo);
        ac3s_destroy(d);
        return fclose(fo) != 0;
    }
    if (!d || (!dual && bsid < 0)) {
        fprintf(stderr, "usage: ac3smake -b N IN OUT | -d IN OUT | -z OUT\n");
        return 2;
    }
    fi = fopen(argv[argc - 2], "rb");
    fo = fopen(argv[argc - 1], "wb");
    if (!fi || !fo)
        return 1;
    while (fread(in, 1, AC3S_HEADER, fi) == AC3S_HEADER) {
        size = ac3s_sync(in, NULL, NULL);
        if (!size || fread(in + AC3S_HEADER, 1, (size_t)(size - AC3S_HEADER), fi)
                     != (size_t)(size - AC3S_HEADER))
            break;
        if (dual) {
            size = dual_mono(d, in, size);
            if (size < 0) {
                fprintf(stderr, "ac3smake: frame %d can't be rewritten\n", n);
                return 1;
            }
            fwrite(out, 1, (size_t)size, fo);
        } else {
            in[5] = (uint8_t)((in[5] & 7) | bsid << 3);
            renew_crc(d, in, size);
            fwrite(in, 1, (size_t)size, fo);
        }
        n++;
    }
    fprintf(stderr, "%d frames\n", n);
    fclose(fi);
    ac3s_destroy(d);
    return fclose(fo) != 0;
}
