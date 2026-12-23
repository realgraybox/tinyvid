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
 * idcttest.c: the inverse DCT of mpeg12dec.c against the limits of IEEE
 * 1180-1990 and the requirements of H.262 annex A.
 *
 *   gcc -O2 -I.. -o idcttest idcttest.c -lm && ./idcttest
 *
 * IEEE 1180 wasn't at hand. The procedure and limits are those commonly
 * quoted for it: 10000 blocks of random samples in -256..255, -5..5 and
 * -300..300, and the same with the sign turned; transformed forward in
 * double, rounded and clipped to 12 bits; then the inverse under test
 * against a double one, both rounded and clipped to -256..255:
 *   peak error of a sample 1; mean square error of a place 0.06, overall
 *   0.02; mean error of a place 0.015, overall 0.0015; zero in, zero out.
 * The random numbers are this program's own, not those of the standard.
 *
 * Written by Claude (Anthropic). Same license as mpeg12dec.c.
 */
#include <math.h>
#include <stdio.h>
#include "mpeg12dec.c"

static double K[8][8];              /* C(u) / 2 * cos((2x + 1) u pi / 16) */

static void ref_idct(const int16_t *F, double *f)
{
    double t[64];
    int x, y, u;
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++)
            for (t[8 * y + x] = 0, u = 0; u < 8; u++)
                t[8 * y + x] += K[u][x] * F[8 * y + u];
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++)
            for (f[8 * y + x] = 0, u = 0; u < 8; u++)
                f[8 * y + x] += K[u][y] * t[8 * u + x];
}

static void fdct(const int *f, int16_t *F)
{
    double t[64], s;
    int x, v, u;
    for (v = 0; v < 8; v++)
        for (u = 0; u < 8; u++)
            for (t[8 * v + u] = 0, x = 0; x < 8; x++)
                t[8 * v + u] += K[u][x] * f[8 * v + x];
    for (v = 0; v < 8; v++)
        for (u = 0; u < 8; u++) {
            for (s = 0, x = 0; x < 8; x++)
                s += K[v][x] * t[8 * x + u];
            s = floor(s + 0.5);
            F[8 * v + u] = (int16_t)(s < -2048 ? -2048 : s > 2047 ? 2047 : s);
        }
}

static int lim(double v)            /* rounded away from zero, saturated */
{
    v = v < 0 ? -floor(-v + 0.5) : floor(v + 0.5);
    return (int)(v < -256 ? -256 : v > 255 ? 255 : v);
}

/* The decoder adds its result to samples of 0..255: two calls, onto 0 and
 * onto 255, show the values from -255 to 255. -256 can't be told from -255
 * in a picture. */
static void test_idct(const int16_t *F, int *f, int n)
{
    int16_t a[64], b[64];
    uint8_t p[64], q[64];
    int i, total = 0;
    for (i = 0; i < 64; i++)
        total += abs(F[i]);
    memcpy(a, F, sizeof(a));
    memcpy(b, F, sizeof(b));
    memset(p, 0, 64);
    memset(q, 255, 64);
    if (flat(a, n)) {
        add_flat(a, p, 8, 0);
        add_flat(b, q, 8, 0);
    } else {
        idct(a, p, 8, 0, total);
        idct(b, q, 8, 0, total);
    }
    for (i = 0; i < 64; i++)
        f[i] = p[i] ? p[i] : q[i] - 255;
}

static unsigned long seed = 1;
static int rnd(int lo, int hi)
{
    seed = (seed * 1103515245UL + 12345UL) & 0xffffffffUL;
    return lo + (int)((double)(seed >> 4) / (1UL << 28) * (hi - lo + 1));
}

int main(void)
{
    static const int range[3][2] = { { -256, 255 }, { -5, 5 }, { -300, 300 } };
    int r, sign, n, i, u, x, bad = 0, f[64];
    int16_t F[64];
    double g[64];

    for (u = 0; u < 8; u++)
        for (x = 0; x < 8; x++)
            K[u][x] = (u ? 0.5 : 0.5 * sqrt(0.5)) * cos((2 * x + 1) * u * 3.14159265358979323846 / 16);

    printf("%-16s peak  worst mse  mse       worst mean  mean\n", "range");
    for (r = 0; r < 3; r++)
        for (sign = 1; sign >= -1; sign -= 2) {
            double se[64] = { 0 }, me[64] = { 0 }, s = 0, m = 0, ws = 0, wm = 0;
            int peak = 0, ok;
            seed = 1;
            for (n = 0; n < 10000; n++) {
                int b[64];
                for (i = 0; i < 64; i++)
                    b[i] = sign * rnd(range[r][0], range[r][1]);
                fdct(b, F);
                ref_idct(F, g);
                test_idct(F, f, 64);
                for (i = 0; i < 64; i++) {
                    int want = lim(g[i]), e;
                    e = f[i] - (want < -255 ? -255 : want);
                    if (abs(e) > peak)
                        peak = abs(e);
                    se[i] += e * e;
                    me[i] += e;
                }
            }
            for (i = 0; i < 64; i++) {
                s += se[i] / 64e4;
                m += me[i] / 64e4;
                if (se[i] / 1e4 > ws)
                    ws = se[i] / 1e4;
                if (fabs(me[i]) / 1e4 > wm)
                    wm = fabs(me[i]) / 1e4;
            }
            ok = peak <= 1 && ws <= 0.06 && s <= 0.02 && wm <= 0.015 && fabs(m) <= 0.0015;
            bad |= !ok;
            printf("%c(%4d..%3d)     %d     %.5f    %.6f  %.5f     %+.7f  %s\n",
                   sign > 0 ? '+' : '-', range[r][0], range[r][1], peak, ws, s, wm, m, ok ? "ok" : "FAILED");
        }

    memset(F, 0, sizeof(F));
    idct(F, (uint8_t *)f, 8, 1, 0);
    for (i = 0; i < 64; i++)
        if (((uint8_t *)f)[i])
            bad = 1, printf("zero in, not zero out\n");

    /* annex A, 4): F(0,0) alone, with mismatch control; both ways to do it */
    for (r = 0; r < 2; r++) {
        int peak = 0;
        for (n = -2048; n < 2048; n++) {
            memset(F, 0, sizeof(F));
            F[0] = (int16_t)n;
            F[63] = (int16_t)!(n & 1);
            ref_idct(F, g);
            test_idct(F, f, r ? 1 : 64);
            for (i = 0; i < 64; i++) {
                int want = lim(g[i]), e = abs(f[i] - (want < -255 ? -255 : want));
                if (e > peak)
                    peak = e;
            }
        }
        printf("annex A, 4), %s: peak %d %s\n", r ? "short cut" : "full     ", peak, peak <= 1 ? "ok" : "FAILED");
        bad |= peak > 1;
    }

    /* annex A, 3): blocks whose samples reach -384..383 */
    {
        int peak = 0;
        for (n = 0; n < 200000; n++) {
            int b[64], in = 1, amp = rnd(1, 384);
            for (i = 0; i < 64; i++)
                b[i] = rnd(0, 1) ? rnd(-amp, amp - 1) : rnd(0, 1) ? amp - 1 : -amp;
            fdct(b, F);
            ref_idct(F, g);
            for (i = 0; i < 64; i++)
                in &= g[i] >= -384.5 && g[i] < 383.5;
            if (!in)
                continue;
            test_idct(F, f, 64);
            for (i = 0; i < 64; i++) {
                int want = lim(g[i]), e = abs(f[i] - (want < -255 ? -255 : want));
                if (e > peak)
                    peak = e;
            }
        }
        printf("annex A, 3): peak %d %s\n", peak, peak <= 2 ? "ok" : "FAILED");
        bad |= peak > 2;
    }
    puts(bad ? "FAILED" : "all ok");
    return bad;
}
