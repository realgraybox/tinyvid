/* wmadec.h: WMA (Windows Media Audio v1/v2) decoder (wmadec.c).
 * Copyright (C) 2026 M. Glargaard, aka graybox. LGPL-2.1-or-later, as
 * wmadec.c. */
#ifndef WMADEC_H
#define WMADEC_H

#include <stdint.h>

typedef struct wma_dec wma_dec;

/* The most sample frames one packet gives */
#define WMA_MAX_FRAMES (15 * 2048)

/* A decoder for version 1 (format 0x160) or 2 (0x161), from the
 * WAVEFORMATEX: channels (1, 2), sample rate, average bytes a second,
 * block align (the packet size) and the extra bytes after it. */
wma_dec *wma_create(int version, int channels, int srate, int avgbytes,
                    int block_align, const uint8_t *extra, int extra_len);
void wma_destroy(wma_dec *d);

/* Samples at the start that come before the sound (the codec's delay) */
int wma_delay(const wma_dec *d);

/* Decode one packet of block_align bytes into out: stereo (mono is
 * doubled), up to WMA_MAX_FRAMES frames. Returns the frames; 0 if the
 * packet is damaged. */
int wma_decode(wma_dec *d, const uint8_t *packet, int16_t *out);

/* At the end of the stream: the last frame_len frames, once (else 0) */
int wma_flush(wma_dec *d, int16_t *out);

/* Forget the packets before (after a jump) */
void wma_reset(wma_dec *d);

#endif
