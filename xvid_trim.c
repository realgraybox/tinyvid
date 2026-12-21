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
 * What xvidcore's decoder is linked with in place of the parts tinyvid
 * never uses (see XVID_TRIM in the Makefile): xvid.c, image/image.c and
 * decoder.c are compiled with their names mapped to these, so the real
 * ones are not referenced and the linker leaves them out. xvidcore's
 * files themselves are unchanged.
 *
 * - colour conversions other than to BGRA, RGB565 and RGB555 (the X
 *   formats tinyvid draws in) and YV12/I420, and all conversions to YV12
 *   (the encoder's): one function that does nothing, one pointer
 * - postprocessing (deblocking, deringing, film effect, brightness):
 *   tinyvid asks for none, so xvid never calls it
 */
#include <stdint.h>
#include "portab.h"
#include "global.h"
#include "image/image.h"
#include "image/colorspace.h"
#include "image/postprocessing.h"

void tinyvid_xvid_unused(uint8_t *x_ptr, int x_stride, uint8_t *y_src, uint8_t *v_src,
                         uint8_t *u_src, int y_stride, int uv_stride, int width,
                         int height, int vflip)
{
    (void)x_ptr; (void)x_stride; (void)y_src; (void)v_src; (void)u_src;
    (void)y_stride; (void)uv_stride; (void)width; (void)height; (void)vflip;
}

packedFuncPtr tinyvid_xvid_unused_ptr;

void tinyvid_xvid_init_postproc(XVID_POSTPROC *tbls)
{
    (void)tbls;
}

void tinyvid_xvid_postproc(XVID_POSTPROC *tbls, IMAGE *img, int edged_width,
                           const MACROBLOCK *mbs, int mb_width, int mb_height, int mb_stride,
                           int flags, int brightness, int frame_num, int bvop, int threads)
{
    (void)tbls; (void)img; (void)edged_width; (void)mbs; (void)mb_width; (void)mb_height;
    (void)mb_stride; (void)flags; (void)brightness; (void)frame_num; (void)bvop; (void)threads;
}
