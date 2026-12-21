/* aacdump: decode an ADTS AAC file (.aac) with aacdec.c into raw 16-bit
 * stereo, to compare with ffmpeg's decoding (tests/run.sh).
 *   cc -o tests/aacdump tests/aacdump.c aacdec.c -lm
 *   tests/aacdump in.aac out.raw */
#include <stdio.h>
#include <stdlib.h>
#include "../aacdec.h"

int main(int argc, char **argv)
{
    FILE *f, *o;
    static unsigned char b[1 << 16];
    int16_t pcm[AAC_FRAMES * 2];
    aac_dec *d = NULL;
    long units = 0, bad = 0;

    if (argc < 3 || !(f = fopen(argv[1], "rb")) || !(o = fopen(argv[2], "wb"))) {
        fprintf(stderr, "usage: aacdump in.aac out.raw\n");
        return 1;
    }
    while (fread(b, 1, 7, f) == 7) {
        int len, hdr, prof, sri, chc;
        if (b[0] != 0xFF || (b[1] & 0xF6) != 0xF0) {
            fprintf(stderr, "lost ADTS sync\n");
            break;
        }
        hdr = (b[1] & 1) ? 7 : 9;
        prof = (b[2] >> 6) + 1;
        sri = (b[2] >> 2) & 15;
        chc = ((b[2] & 1) << 2) | (b[3] >> 6);
        len = ((b[3] & 3) << 11) | (b[4] << 3) | (b[5] >> 5);
        if (len < hdr || fread(b + 7, 1, (size_t)(len - 7), f) != (size_t)(len - 7))
            break;
        if (!d) {
            unsigned char asc[2];
            int rate, ch;
            asc[0] = (unsigned char)(prof << 3 | sri >> 1);
            asc[1] = (unsigned char)((sri & 1) << 7 | chc << 3);
            if (!(d = aac_create(asc, 2, &rate, &ch))) {
                fprintf(stderr, "not AAC-LC\n");
                return 1;
            }
            fprintf(stderr, "%d Hz, %d channels\n", rate, ch);
        }
        if (!aac_decode(d, b + hdr, len - hdr, pcm) && ++bad <= 5)
            fprintf(stderr, "unit %ld is damaged\n", units);
        fwrite(pcm, sizeof(pcm), 1, o);
        units++;
    }
    fprintf(stderr, "%ld units, %ld bad\n", units, bad);
    aac_destroy(d);
    fclose(o);
    return 0;
}
