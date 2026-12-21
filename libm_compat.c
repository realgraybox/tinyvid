/*
 * libm_compat.c: C99 maths functions FFmpeg's H.264 decoder uses that an
 * older uClibc's libm lacks (it has rint, but not lrint): lrintf
 * (libavcodec/faanidct.c) and llrint (libavutil/opt.c).
 *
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
 *
 * Built only for uClibc (which its own headers say: __UCLIBC__ comes from
 * its features.h, so math.h is read first), and weak. Linked into the
 * programs as an object, not from the library. Both from rint alone,
 * exact: a float is a double without loss, rint rounds to a whole number
 * in the same rounding mode as lrintf and llrint would, and the whole
 * number converts exactly. Compiled with -fno-builtin, else gcc may make
 * (long)rint(x) a call of lrint, which this libm hasn't either.
 */
#include <math.h>

#ifdef __UCLIBC__

__attribute__((weak)) long lrintf(float x)
{
    return (long)rint((double)x);
}

__attribute__((weak)) long long llrint(double x)
{
    return (long long)rint(x);
}
#else
typedef int libm_compat_unused;     /* (ISO C: no empty file) */
#endif
