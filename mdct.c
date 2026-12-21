/*
 * mdct.c: the inverse MDCT of the WMA decoders (wmadec.c, wmapro.c).
 *
 * Copyright (c) 2002 The FFmpeg Project
 * Copyright (C) 2026 M. Glargaard, aka graybox (this version for tinyvid)
 *
 * This file is a port of FFmpeg's MDCT (libavcodec/mdct.c, with a plain
 * radix-2 FFT), and like it is free software; you can redistribute it
 * and/or modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either version
 * 2.1 of the License, or (at your option) any later version. It is
 * distributed in the hope that it will be useful, but WITHOUT ANY
 * WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public
 * License (dist/licenses/LGPL-2.1.txt).
 */
#include <math.h>
#include <stdlib.h>

#include "mdct.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

int mdct_init(mdct_t *m, int nbits, double scale)
{
    int n = 1 << nbits, n4 = n >> 2, fb = nbits - 2, i, j;
    double s = sqrt(fabs(scale));

    m->nbits = nbits;
    m->tcos = malloc(n4 * sizeof(float));
    m->tsin = malloc(n4 * sizeof(float));
    m->w = malloc((n4 / 2 + 1) * sizeof(*m->w));
    m->rev = malloc(n4 * sizeof(uint16_t));
    if (!m->tcos || !m->tsin || !m->w || !m->rev)
        return -1;
    for (i = 0; i < n4; i++) {
        double alpha = 2 * M_PI * (i + 1.0 / 8.0) / n;
        m->tcos[i] = (float)(-cos(alpha) * s);
        m->tsin[i] = (float)(-sin(alpha) * s);
    }
    for (i = 0; i <= n4 / 2; i++) {
        double alpha = 2 * M_PI * i / n4;
        m->w[i][0] = (float)cos(alpha);
        m->w[i][1] = (float)sin(alpha);
    }
    for (i = 0; i < n4; i++) {
        int r = 0;
        for (j = 0; j < fb; j++)
            if (i & (1 << j))
                r |= 1 << (fb - 1 - j);
        m->rev[i] = (uint16_t)r;
    }
    return 0;
}

void mdct_end(mdct_t *m)
{
    free(m->tcos);
    free(m->tsin);
    free(m->w);
    free(m->rev);
    m->tcos = m->tsin = NULL;
    m->w = NULL;
    m->rev = NULL;
}

/* in-place inverse FFT of n complex numbers in bit-reversed order */
static void fft(const mdct_t *m, float (*z)[2], int n)
{
    int half, i, j;
    for (half = 1; half < n; half <<= 1) {
        int step = n / (2 * half);
        for (i = 0; i < n; i += 2 * half)
            for (j = 0; j < half; j++) {
                float *a = z[i + j], *b = z[i + j + half];
                float wr = m->w[j * step][0], wi = m->w[j * step][1];
                float tr = b[0] * wr - b[1] * wi, ti = b[0] * wi + b[1] * wr;
                b[0] = a[0] - tr;
                b[1] = a[1] - ti;
                a[0] += tr;
                a[1] += ti;
            }
    }
}

void imdct_half(const mdct_t *m, float *output, const float *input)
{
    int n = 1 << m->nbits, n2 = n >> 1, n4 = n >> 2, n8 = n >> 3, k;
    float (*z)[2] = (float (*)[2])output;
    const float *in1 = input, *in2 = input + n2 - 1;

    for (k = 0; k < n4; k++, in1 += 2, in2 -= 2) {   /* pre-rotation */
        float *d = z[m->rev[k]];
        d[0] = *in2 * m->tcos[k] - *in1 * m->tsin[k];
        d[1] = *in2 * m->tsin[k] + *in1 * m->tcos[k];
    }
    fft(m, z, n4);
    for (k = 0; k < n8; k++) {                      /* post-rotation */
        int a = n8 - k - 1, b = n8 + k;
        float r0 = z[a][1] * m->tsin[a] - z[a][0] * m->tcos[a];
        float i1 = z[a][1] * m->tcos[a] + z[a][0] * m->tsin[a];
        float r1 = z[b][1] * m->tsin[b] - z[b][0] * m->tcos[b];
        float i0 = z[b][1] * m->tcos[b] + z[b][0] * m->tsin[b];
        z[a][0] = r0;
        z[a][1] = i0;
        z[b][0] = r1;
        z[b][1] = i1;
    }
}

void imdct(const mdct_t *m, float *output, const float *input)
{
    int n = 1 << m->nbits, n2 = n >> 1, n4 = n >> 2, k;

    imdct_half(m, output + n4, input);
    for (k = 0; k < n4; k++) {
        output[k] = -output[n2 - k - 1];
        output[n - k - 1] = output[n2 + k];
    }
}
