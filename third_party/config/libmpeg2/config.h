/* config.h for libmpeg2 as built by tinyvid's Makefile, in place of the
 * one its configure script writes: plain C (no MMX/AltiVec/... code, as
 * for Xvid), the same for 32- and 64-bit and any C library. */
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_BUILTIN_EXPECT 1
#define ATTRIBUTE_ALIGNED_MAX 64
