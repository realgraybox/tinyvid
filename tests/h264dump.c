/* h264dump: decode H.264 samples with ffvdec.c into raw 4:2:0 pictures,
 * to compare with ffmpeg's decoding (tests/run.sh).
 *   h264dump avcc.bin samples.bin out.yuv
 * samples.bin: each sample after its length (4 bytes, little-endian), as
 * tests/mp4samples.py writes them. */
#include <stdio.h>
#include <stdlib.h>
#include "../ffvdec.h"

extern char h264_decoder[];         /* FFmpeg's AVCodec */

static void put(FILE *o, const ffv_pic *p)
{
    int y;
    for (y = 0; y < p->height; y++)
        fwrite(p->y + (size_t)y * p->ystride, 1, (size_t)p->width, o);
    for (y = 0; y < (p->height + 1) / 2; y++)
        fwrite(p->u + (size_t)y * p->cstride, 1, (size_t)(p->width + 1) / 2, o);
    for (y = 0; y < (p->height + 1) / 2; y++)
        fwrite(p->v + (size_t)y * p->cstride, 1, (size_t)(p->width + 1) / 2, o);
}

int main(int argc, char **argv)
{
    static unsigned char cfg[4096];
    FILE *a, *s, *o;
    unsigned char l[4], *b = NULL;
    int n, cap = 0, k, pics = 0, samples = 0, w = 0, h = 0;
    ffv_dec *d;
    ffv_pic p;

    if (argc < 4 || !(a = fopen(argv[1], "rb")) || !(s = fopen(argv[2], "rb")) ||
        !(o = fopen(argv[3], "wb"))) {
        fprintf(stderr, "usage: h264dump avcc.bin samples.bin out.yuv\n");
        return 1;
    }
    n = (int)fread(cfg, 1, sizeof(cfg), a);
    if (!(d = ffv_create(h264_decoder, 0, 0, 0, cfg, n, 0))) {
        fprintf(stderr, "cannot start the decoder\n");
        return 1;
    }
    while (fread(l, 1, 4, s) == 4) {
        n = l[0] | l[1] << 8 | l[2] << 16 | l[3] << 24;
        if (n > cap && !(b = realloc(b, (size_t)(cap = n))))
            return 1;
        if (fread(b, 1, (size_t)n, s) != (size_t)n)
            break;
        samples++;
        if (ffv_decode(d, b, n, samples - 1, &p)) {
            put(o, &p);
            pics++;
            w = p.width;
            h = p.height;
        }
    }
    for (k = 0; k < 16 && ffv_decode(d, NULL, 0, -1, &p); k++, pics++)
        put(o, &p);                 /* the delayed pictures */
    printf("%d samples, %d pictures %dx%d, delay %d\n", samples, pics, w, h, ffv_delay(d));
    ffv_destroy(d);
    fclose(o);
    return 0;
}
