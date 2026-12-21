/* mdct.h: the inverse MDCT of the WMA decoders (mdct.c).
 * Copyright (c) 2002 The FFmpeg Project; (C) 2026 M. Glargaard, aka
 * graybox (this version). LGPL-2.1-or-later, as FFmpeg's. */
#ifndef MDCT_H
#define MDCT_H

#include <stdint.h>

/* inverse MDCT of 2^nbits samples (an FFT of a quarter of that) */
typedef struct {
    int nbits;
    float *tcos, *tsin;
    float (*w)[2];              /* FFT twiddles: e^(2 pi i k / n4) */
    uint16_t *rev;              /* bit reversal */
} mdct_t;

/* scale: the output's, as FFmpeg's ff_mdct_init() gives it. 0, -1 (memory) */
int mdct_init(mdct_t *m, int nbits, double scale);
void mdct_end(mdct_t *m);

/* n/2 coefficients in, n samples out */
void imdct(const mdct_t *m, float *output, const float *input);

/* n/2 coefficients in, the middle n/2 of the n samples out (FFmpeg's
 * imdct_half: the rest follows from them by symmetry) */
void imdct_half(const mdct_t *m, float *output, const float *input);

#endif
