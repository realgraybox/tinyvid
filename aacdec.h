/* aacdec.h: AAC-LC decoder (aacdec.c).
 * Copyright (C) 2026 M. Glargaard, aka graybox. LGPL-2.1-or-later, as
 * aacdec.c. */
#ifndef AACDEC_H
#define AACDEC_H

#include <stdint.h>

typedef struct aac_dec aac_dec;

/* Sample frames one access unit gives */
#define AAC_FRAMES 1024

/* A decoder for the stream the AudioSpecificConfig asc (from the MP4
 * 'esds') describes. Sets its sample rate and channels; NULL if it is not
 * AAC-LC (HE-AAC streams are decoded without their SBR part, at the
 * core's rate, half the stream's). */
aac_dec *aac_create(const uint8_t *asc, int len, int *srate, int *channels);
void aac_destroy(aac_dec *d);

/* Decode one access unit into out: AAC_FRAMES stereo frames (mono is
 * doubled, more channels are mixed down). Returns AAC_FRAMES, or 0 if
 * the unit is damaged or uses what this decoder lacks (out is then
 * silence). */
int aac_decode(aac_dec *d, const uint8_t *au, int len, int16_t *out);

/* Forget the units before (after a jump) */
void aac_reset(aac_dec *d);

#endif
