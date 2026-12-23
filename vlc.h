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
 * vlc.h: a bit reader and variable-length code tables, for the decoders
 * that come with aviplay (wmadec.c, wmapro.c, aacdec.c); included by them.
 *
 * A code table is given in the order of its codes, which must be a
 * complete prefix code: then each code follows from the one before and
 * the lengths, so only the lengths and the symbols are stored (see
 * tools/gen_msmpeg4tab.py). A lookup takes the next 9 bits, and further
 * tables the codes that are longer.
 */
#ifndef VLC_H
#define VLC_H

#include <stdint.h>
#include <stdlib.h>

#define VLC_NONE 0xFFFE             /* a hole in a table: no such code */

/* Reading bits, most significant first. Up to 25 at once; the buffer must
 * have 4 bytes to read after where reading stops (callers check end). */
typedef struct {
    const uint8_t *buf;
    int pos, end;                   /* in bits */
} bits_t;

static inline uint32_t bits_show(const bits_t *b, int n)
{
    const uint8_t *p = b->buf + (b->pos >> 3);
    uint32_t w = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    return (w << (b->pos & 7)) >> (32 - n);
}

static inline uint32_t bits_get(bits_t *b, int n)
{
    uint32_t v = bits_show(b, n);
    b->pos += n;
    return v;
}

typedef struct { uint16_t sym; int16_t len; } vlc_e;
typedef struct { vlc_e *t; int bits, n, cap; } vlc_t;

/* The symbol of the next code (VLC_NONE if there is none) */
static inline int vlc_get(bits_t *b, const vlc_t *v)
{
    int n = v->bits;
    const vlc_e *e = &v->t[bits_show(b, n)];
    while (e->len < 0) {
        b->pos += n;
        n = -e->len;
        e = &v->t[e->sym + bits_show(b, n)];
    }
    b->pos += e->len;
    return e->sym;
}

static int vlc_alloc(vlc_t *v, int bits)
{
    int at = v->n, k;
    if (v->n + (1 << bits) > v->cap) {
        vlc_e *t;
        v->cap = (v->n + (1 << bits)) * 2;
        if (!(t = realloc(v->t, (size_t)v->cap * sizeof(*t))))
            return -1;
        v->t = t;
    }
    v->n += 1 << bits;
    for (k = at; k < v->n; k++)
        v->t[k].sym = VLC_NONE, v->t[k].len = 0;
    return at;
}

/* Fill the table at base (bits wide) with codes i..j-1, whose first plen
 * bits are dealt with already. */
static int vlc_fill(vlc_t *v, int base, int bits, int plen, const uint32_t *c,
                    const uint8_t *l, const uint16_t *s, int i, int j)
{
    while (i < j) {
        int rem = l[i] - plen;
        uint32_t sub = c[i] & ((1u << rem) - 1);
        if (rem <= bits) {
            int at = base + (int)(sub << (bits - rem)), k;
            for (k = 0; k < 1 << (bits - rem); k++)
                v->t[at + k].sym = s[i], v->t[at + k].len = (int16_t)rem;
            i++;
        } else {
            uint32_t top = sub >> (rem - bits);
            int k = i, more = 0, sb, nb;
            while (k < j && l[k] - plen > bits &&
                   ((c[k] >> (l[k] - plen - bits)) & ((1u << bits) - 1)) == top) {
                if (l[k] - plen - bits > more)
                    more = l[k] - plen - bits;
                k++;
            }
            sb = more > 9 ? 9 : more;
            if ((nb = vlc_alloc(v, sb)) < 0 ||
                vlc_fill(v, nb, sb, plen + bits, c, l, s, i, k) < 0)
                return -1;
            v->t[base + (int)top].sym = (uint16_t)nb;
            v->t[base + (int)top].len = (int16_t)-sb;
            i = k;
        }
    }
    return 0;
}

/* A table from n lengths and symbols in code order. 0, or -1 (no memory) */
static int vlc_init(vlc_t *v, const uint8_t *len, const uint16_t *sym, int n)
{
    uint32_t *c = malloc((size_t)n * sizeof(*c)), code = 0;
    int k, r;

    if (!c)
        return -1;
    for (k = 0; k < n; k++) {
        if (k) {
            code++;
            code = len[k] >= len[k - 1] ? code << (len[k] - len[k - 1])
                                        : code >> (len[k - 1] - len[k]);
        }
        c[k] = code;
    }
    v->bits = 9;
    r = vlc_alloc(v, 9) < 0 ? -1 : vlc_fill(v, 0, 9, 0, c, len, sym, 0, n);
    free(c);
    return r;
}

/* The same with 8-bit symbols */
static int vlc_init8(vlc_t *v, const uint8_t *len, const uint8_t *sym, int n)
{
    uint16_t *s = malloc((size_t)n * sizeof(*s));
    int k, r;

    if (!s)
        return -1;
    for (k = 0; k < n; k++)
        s[k] = sym[k];
    r = vlc_init(v, len, s, n);
    free(s);
    return r;
}

static void vlc_free(vlc_t *v)
{
    free(v->t);
    v->t = NULL;
    v->n = v->cap = 0;
}

#endif
