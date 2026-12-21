/* wmapro.h: WMA 9 Professional decoder (wmapro.c), a port of FFmpeg's.
 * Copyright (c) 2007 Baptiste Coudurier, Benjamin Larsson, Ulion;
 * (c) 2008 - 2011 Sascha Sommer, Benjamin Larsson; (C) 2026 M. Glargaard,
 * aka graybox (this version). LGPL-2.1-or-later, as FFmpeg's. */
#ifndef WMAPRO_H
#define WMAPRO_H

#include <stdint.h>

typedef struct wmapro_dec wmapro_dec;

/* The most stereo frames one packet gives (more are dropped) */
#define WMAPRO_MAX_FRAMES (32 * 2048)

/* A decoder for packets of block_align bytes; extra: the 18 bytes after
 * the WAVEFORMATEX. NULL if the stream is not one it decodes. */
wmapro_dec *wmapro_create(int channels, int srate, int block_align,
                          const uint8_t *extra, int extra_len);
void wmapro_destroy(wmapro_dec *d);

/* Decode one packet into out (stereo, interleaved). Returns frames. */
int wmapro_decode(wmapro_dec *d, const uint8_t *packet, int16_t *out);

/* Forget the packets before (a jump): the next frame begins anew */
void wmapro_reset(wmapro_dec *d);

#endif
