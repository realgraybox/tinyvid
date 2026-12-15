/* msmpeg4.h: DivX 3 / MS-MPEG4 v3 video decoder (msmpeg4.c).
 * Copyright (C) 2026 M. Glargaard, aka graybox. LGPL-2.1-or-later, as
 * msmpeg4.c. */
#ifndef MSMPEG4_H
#define MSMPEG4_H

#include <stdint.h>

typedef struct ms_dec ms_dec;

/* A decoder for pictures of width x height. Needs xvid_global(XVID_GBL_INIT)
 * first: it uses Xvid's IDCT, motion compensation and colour conversion. */
ms_dec *ms_create(int width, int height);
void ms_destroy(ms_dec *d);

/* Decode one frame of len bytes; buf must have 64 readable bytes after it.
 * With out, the picture is written there in Xvid colour space csp
 * (XVID_CSP_BGRA, _RGB565, _RGB555, _I420 ...), stride bytes a row.
 * Returns 1 if there is a picture, 0 if not (a P-frame before the first
 * key frame), -1 if the frame is damaged (what could be decoded is kept). */
int ms_decode(ms_dec *d, const uint8_t *buf, int len, uint8_t *out, int stride, int csp);

#endif
