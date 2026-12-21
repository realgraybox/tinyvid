# tinyvid - small video players for X11
#
#   aviplay   AVI (OpenDML too): Xvid/DivX 4/5, DivX 3, MJPEG; MP3, MP2,
#             AC3, WMA, PCM, u-law/A-law, IMA/MS ADPCM
#   mp4play   MP4 and QuickTime (.mp4, .m4v, .mov): H.264, Xvid/DivX, MJPEG;
#             AAC, MP3, MP2, AC3, PCM, u-law/A-law, IMA4
#   wmvplay   ASF (.wmv, .asf): WMV 7/8/9, VC-1, MS-MPEG4 v1-3, MPEG-4 ASP;
#             WMA v1/v2, WMA Pro, MP3, PCM
#   mpegplay  MPEG-1/2 program streams (.mpg, .vob, VCD .dat) and video
#             streams (.m1v, .m2v); MP2, AC3, LPCM
#
#   make                      the four players, native build (dynamic,
#                             unless the toolchain is i386/uclibc: static)
#   make aviplay | mp4play | wmvplay | mpegplay   one of them
#   make multi                tinyvid: all players in one program, which
#                             picks the player per file (smaller in static
#                             builds: one copy of libc, Xlib, the player and
#                             each decoder)
#   make install-multi        tinyvid, plus links aviplay, mp4play, wmvplay, mpegplay
#                             (LINK="ln -f" for hard links)
#   make STATIC=1             static build
#   make CC=i386-linux-uclibc-gcc
#
# What each player decodes (tinyvid: all that any of them has):
#   make MJPEG=1              aviplay, mp4play: Motion-JPEG (stb_image, ~+30 KB)
#   make DIVX3=0              aviplay, wmvplay: no DivX 3 / MS-MPEG4 v3 video
#                             (where VC1=1, FFmpeg's decoder plays it anyway)
#   make WMA=0                aviplay, wmvplay: no WMA (Windows Media Audio v1/v2) sound
#   make WMAPRO=0             wmvplay: no WMA Pro (Windows Media Audio 9 Professional)
#   make AVI_H264=1           aviplay: H.264 AVI files too (FFmpeg, ~200 KB)
#   make VC1=0                wmvplay: no WMV 7/8/9 or VC-1 (FFmpeg, ~230 KB
#                             less; ~200 KB where H.264 is in too): MS-MPEG4 v3
#                             and MPEG-4 ASP files only
#   make AVI_VC1=1            aviplay: WMV 7/8/9 and VC-1 AVI files too
#   make AVI_AAC=1            aviplay: AAC sound in AVI files too
#   make AVI_MOV=1            aviplay: MP4 and QuickTime files too, as mp4play
#                             (with its codecs that aviplay has; AVI_AAC=1 and
#                             AVI_H264=1 for AAC and H.264)
#   make MULTI_WMV=0          tinyvid: no wmvplay (ASF files), nor its codecs
#                             that only it has (WMA Pro; FFmpeg's WMV / VC-1
#                             unless AVI_VC1=1)
#   make MP2=1                aviplay, mp4play: also MPEG-1/2 Layer I/II sound
#                             (mpegplay always has it)
#   make AC3=0                aviplay, mp4play: no AC3 sound (liba52, ~25 KB
#                             less; mpegplay always has it)
#   make AAC=0                mp4play: no AAC sound, ~24 KB less
#   make H264=0               mp4play: no H.264 (~200 KB less): MP4 files
#                             with MPEG-4 ASP or Motion-JPEG only
#   make XVID_TRIM=0          all of xvidcore's decoder (by default without its
#                             colour conversions tinyvid doesn't use and its
#                             postprocessing, which it never asks for: ~68 KB)
#   make SMALL_FONTS=1        on-screen text from the 6x13 font only (~17 KB
#                             smaller; large screens get it scaled up)
#   make XSHM=1               MIT-SHM pictures (needs libXext): pictures cost
#                             the X connection almost nothing
#   make AUDIO="oss"          audio backends: any of pulse oss tinyalsa
#   make DEBUG=1              debug output, no stripping
#   make sizes                what each part adds to each player
#   make release              binary release of this build (the players,
#                             tinyvid, licenses, checksums); see RELEASING.md
#   make release UPX=1        the same with UPX-packed programs
#   make dist                 source archive of the checked-out tag/commit
#
# The bundled libraries (third_party/: xvidcore 1.3.7, libmpeg2 0.5.1, liba52
# 0.8.0, unpacked and unmodified) are compiled by this Makefile with the same
# compiler and flags; their configure scripts are not used.

CC      ?= gcc
AR      ?= ar
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin
LINK    ?= ln -sf

PLAYERS  = aviplay mpegplay mp4play wmvplay
O        = build
VERSION := $(shell cat VERSION)

MJPEG   ?= 0
DIVX3   ?= 1
WMA     ?= 1
WMAPRO  ?= 1
MP2     ?= 0
AC3     ?= 1
AAC     ?= 1
H264    ?= 1
AVI_H264 ?= 0
VC1     ?= 1
AVI_VC1 ?= 0
AVI_AAC ?= 0
AVI_MOV ?= 0
MULTI_WMV ?= 1
XVID_TRIM ?= 1
XSHM    ?= 0
SMALL_FONTS ?= 0
DEBUG   ?= 0
AUDIO   ?= pulse oss tinyalsa

# ---------------------------------------------------------------- toolchain
TARGET_MACHINE := $(shell $(CC) -dumpmachine)
ifneq ($(findstring uclibc,$(TARGET_MACHINE))$(findstring i386,$(TARGET_MACHINE)),)
    STATIC ?= 1
endif
STATIC  ?= 0

# Xvid needs to know the word size; ask the compiler (works with gcc 3.4+).
ifeq ($(shell echo __LP64__ | $(CC) -x c -E -P - 2>/dev/null | tr -d ' \n'),1)
    XVID_BUS ?= -DARCH_IS_64BIT
else
    XVID_BUS ?= -DARCH_IS_32BIT
endif
XVID_ARCH ?= -DARCH_IS_GENERIC -DARCH_IS_LITTLE_ENDIAN $(XVID_BUS)

# ---------------------------------------------------------------- flags
ifeq ($(DEBUG),1)
    OPT ?= -O1 -g
    CPPFLAGS += -DDEBUG
else
    OPT ?= -Os
    CPPFLAGS += -DNDEBUG
    STRIP_LD = -s
endif

# OPT and SECTIONS are always used; CFLAGS (yours) comes after them, so
# "make CFLAGS=-DFOO" adds to the build instead of replacing -Os and the
# sections that --gc-sections needs to drop unused code.
SECTIONS = -ffunction-sections -fdata-sections
BASE     = $(OPT) $(SECTIONS)
WARN     = -Wall -Wextra -Wno-unused-parameter

CPPFLAGS += -I./third_party/xvidcore/src -I./audio -I./video -I./third_party/xbmfont -I./third_party
CPPFLAGS += $(foreach b,$(AUDIO),-DAUDIO_HAVE_$(shell echo $(b) | tr a-z A-Z))
# About 500 ms of sound is kept queued (AUDIO_TARGET_MS in video/player.c) so a
# busy desktop can't starve it; the device buffers must hold more than that:
# Pulse 750 ms, OSS 32 fragments of 4 KB (680 ms at 48 kHz stereo).
CPPFLAGS += -DAUDIO_PULSE_APP_NAME='"tinyvid"' -DAUDIO_PULSE_LATENCY_MS=750 -DAUDIO_PULSE_PERIOD_MS=25
CPPFLAGS += -DAUDIO_OSS_FRAGMENT=0x0020000C
CPPFLAGS += -DTINYVID_VERSION='"$(VERSION)"'
ifeq ($(MJPEG),1)
    CPPFLAGS += -DWITH_MJPEG
endif
ifeq ($(MP2),1)
    CPPFLAGS += -DWITH_MP2
endif
ifneq ($(AC3),1)
    CPPFLAGS += -DNO_AC3
endif
# aviplay.c is aviplay (AVI files), mp4play (MP4, QuickTime) and wmvplay
# (ASF), each with its own codecs (_DEFS, _CODECS); tinyvid has all three,
# and all the codecs. The FFmpeg decoders each one plays (_FF: h for H.264,
# w for WMV / VC-1 / MS-MPEG4) choose its FFmpeg library, $(O)/libff-*.a.
AVI_DEFS   = $(if $(filter 1,$(AVI_MOV)),,-DNO_MOV) -DNO_ASF
MP4_DEFS   = -DNO_AVI -DNO_ASF
WMV_DEFS   = -DNO_AVI -DNO_MOV
AVI_FF     = $(if $(filter 1,$(AVI_H264)),h)$(if $(filter 1,$(AVI_VC1)),w)
MP4_FF     = $(if $(filter 1,$(H264)),h)
WMV_FF     = $(if $(filter 1,$(VC1)),w)
MULTI_WMV_FF = $(if $(filter 1,$(MULTI_WMV)),$(WMV_FF))
MULTI_FF   = $(if $(findstring h,$(AVI_FF)$(MP4_FF)),h)$(if $(findstring w,$(AVI_FF)$(MULTI_WMV_FF)),w)
FF_USE     = $(if $(1),$(O)/ffvdec.o $(O)/libm_compat.o $(O)/libff-$(1).a)
# DivX 3: tinyvid's msmpeg4.c, or FFmpeg's where the WMV decoders are in
ifeq ($(DIVX3),1)
    AVI_DEFS += -DWITH_DIVX3
    AVI_CODECS += $(if $(findstring w,$(AVI_FF)),,$(O)/msmpeg4.o)
    WMV_DEFS += -DWITH_DIVX3
    WMV_CODECS += $(if $(WMV_FF),,$(O)/msmpeg4.o)
endif
ifeq ($(WMA),1)
    AVI_DEFS += -DWITH_WMA
    AVI_CODECS += $(O)/wmadec.o $(O)/mdct.o
    WMV_DEFS += -DWITH_WMA
    WMV_CODECS += $(O)/wmadec.o $(O)/mdct.o
endif
ifeq ($(WMAPRO),1)
    WMV_DEFS += -DWITH_WMAPRO
    WMV_CODECS += $(O)/wmapro.o $(if $(filter 1,$(WMA)),,$(O)/mdct.o)
endif
ifeq ($(AVI_H264),1)
    AVI_DEFS += -DWITH_H264
endif
ifeq ($(AVI_VC1),1)
    AVI_DEFS += -DWITH_VC1
endif
ifeq ($(AVI_AAC),1)
    AVI_DEFS += -DWITH_AAC
    AVI_CODECS += $(O)/aacdec.o
endif
ifeq ($(VC1),1)
    WMV_DEFS += -DWITH_VC1
endif
ifeq ($(AAC),1)
    MP4_DEFS += -DWITH_AAC
    MP4_CODECS += $(O)/aacdec.o
endif
ifeq ($(H264),1)
    MP4_DEFS += -DWITH_H264
endif
# tinyvid: all players, or without wmvplay (MULTI_WMV=0: no ASF reader)
MULTI_PLAYERS = $(if $(filter 1,$(MULTI_WMV)),$(PLAYERS),$(filter-out wmvplay,$(PLAYERS)))
MULTI_NO     = $(if $(filter 1,$(MULTI_WMV)),,-DNO_ASF)
MULTI_DEFS   = $(sort $(filter -DWITH_%,$(AVI_DEFS) $(MP4_DEFS) $(if $(MULTI_NO),,$(WMV_DEFS)))) $(MULTI_NO)
# (each player's FFmpeg library left out: tinyvid has its own, MULTI_FF)
MULTI_CODECS = $(sort $(filter-out $(O)/libff-%.a $(if $(findstring w,$(MULTI_FF)),$(O)/msmpeg4.o), \
                   $(AVI_CODECS) $(if $(MULTI_NO),,$(WMV_CODECS)) $(MP4_CODECS))) $(call FF_USE,$(MULTI_FF))
AVI_CODECS  += $(call FF_USE,$(AVI_FF))
MP4_CODECS  += $(call FF_USE,$(MP4_FF))
WMV_CODECS  += $(call FF_USE,$(WMV_FF))
ifeq ($(SMALL_FONTS),1)
    CPPFLAGS += -DSMALL_FONTS
endif
ifeq ($(XSHM),1)
    CPPFLAGS += -DWITH_XSHM
    X11_EXT = -lXext
endif

LDBASE = -Wl,--gc-sections $(STRIP_LD)
ifneq ($(MAP),)
    LDBASE += -Wl,-Map,$(MAP)      # make MAP=aviplay.map; see tools/mapsize.awk
endif
ifeq ($(STATIC),1)
    LDBASE += -static
    # static libX11 may need its xcb dependencies; pkg-config knows them
    X11_LIBS ?= $(shell pkg-config --static --libs x11 2>/dev/null || echo -lX11)
else
    X11_LIBS ?= -lX11
endif
LDLIBS += $(X11_EXT) $(X11_LIBS) -lm

# The options of this build, kept in $(O)/config: when they change, every
# object is rebuilt (make STATIC=1 after make, or make release MJPEG=1 ...).
CONFIG := $(CC)|$(STATIC)|$(XSHM)|$(MJPEG)|$(DIVX3)|$(WMA)|$(WMAPRO)|$(MP2)|$(AC3)|$(AAC)|$(H264)|$(AVI_H264)|$(VC1)|$(AVI_VC1)|$(AVI_AAC)|$(AVI_MOV)|$(MULTI_WMV)|$(XVID_TRIM)|$(SMALL_FONTS)|$(DEBUG)|$(AUDIO)|$(OPT)|$(CFLAGS)|$(LDFLAGS)|$(VERSION)
CONFIG_STAMP = $(O)/config
$(shell mkdir -p $(O); echo '$(subst ','',$(CONFIG))' > $(O)/config.new; \
        if cmp -s $(O)/config.new $(O)/config; then rm -f $(O)/config.new; \
        else mv -f $(O)/config.new $(O)/config; fi)
LINKED = $(filter-out $(CONFIG_STAMP),$^)

# ---------------------------------------------------------------- sources
include third_party/xvidcore/build/generic/sources.inc
XVID_OBJS = $(patsubst %.c,$(O)/xvid/%.o,$(SRC_GENERIC))
XVID_LIB  = $(O)/libxvidcore.a

AUDIO_SRCS = audio/audio.c
ifneq ($(filter tinyalsa,$(AUDIO)),)
    AUDIO_SRCS += audio/pcm.c
endif
# the part all players share: window, on-screen text, keys, sound output
PLAYER_OBJS = $(O)/video/player.o $(patsubst audio/%.c,$(O)/audio/%.o,$(AUDIO_SRCS))

# libmpeg2 (video and its RGB conversion) and liba52, plain C
MPEG2_DIR  = third_party/libmpeg2-0.5.1
A52_DIR    = third_party/a52dec-0.8.0
MPEG2_SRCS = alloc cpu_accel cpu_state decode header idct motion_comp slice convert/rgb
A52_SRCS   = bit_allocate bitstream downmix imdct parse
MPEG2_LIB  = $(O)/libmpeg2.a
A52_LIB    = $(O)/liba52.a
MPEG_INC   = -I./$(MPEG2_DIR)/include -I./$(A52_DIR)/include
# aviplay: liba52 for AC3 sound, unless AC3=0
ifeq ($(AC3),1)
    AVI_A52 = $(A52_LIB)
endif
AVI_INC    = -I./$(A52_DIR)/include

# FFmpeg's decoders: H.264 (mp4play) from FFmpeg 0.6.7; WMV 7/8, MS-MPEG4
# v1-3 (wmvplay) from 0.6.7 and WMV 9 / VC-1 from 0.7.17; the files they
# need, plain C; config.h from third_party/config/ffmpeg. TINYVID_H264: only
# what they use is linked in (the changes are marked "tinyvid"). dsputil.c
# and error_resilience.c are built for each set of decoders (FF_VAR_h, _w,
# _hw), the rest once. No unwind tables.
FF_DIR     = third_party/ffmpeg
FF_AVCODEC = audioconvert avpacket bitstream cabac eval faanidct golomb h264 h264_cabac \
             h264_cavlc h264_direct h264_loopfilter h264_ps h264_refs h264_sei h264dsp \
             h264idct h264pred imgconvert jrevdct mpegvideo opt options simple_idct utils \
             h263 h263dec ituh263dec intrax8 intrax8dsp mpeg4video mpeg4videodec msmpeg4 \
             msmpeg4data vc1 vc1data vc1dec vc1dsp wmv2 wmv2dec
FF_AVUTIL  = avstring log mathematics mem pixdesc rational
FF_OBJS    = $(patsubst %,$(O)/ffmpeg/libavcodec/%.o,$(FF_AVCODEC)) \
             $(patsubst %,$(O)/ffmpeg/libavutil/%.o,$(FF_AVUTIL))
FF_VARIANT = dsputil error_resilience
FF_VAR_h   =
FF_VAR_w   = -DTINYVID_NO_H264
FF_VAR_hw  =
FF_FLAGS   = -std=c99 -DHAVE_AV_CONFIG_H -DTINYVID_H264 -DTINYVID_VC1 -D_ISOC99_SOURCE \
             -D_POSIX_C_SOURCE=200112 -D_XOPEN_SOURCE=600 -fno-math-errno \
             -fno-asynchronous-unwind-tables -fno-unwind-tables \
             -I./third_party/config/ffmpeg -I./$(FF_DIR)

# ---------------------------------------------------------------- rules
.PHONY: all multi clean install install-multi uninstall size sizes release dist

all: $(PLAYERS)

aviplay: $(O)/aviplay.o $(AVI_CODECS) $(PLAYER_OBJS) $(XVID_LIB) $(AVI_A52) $(CONFIG_STAMP)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $(LINKED) $(LDLIBS)

mpegplay: $(O)/mpegplay.o $(PLAYER_OBJS) $(MPEG2_LIB) $(A52_LIB) $(CONFIG_STAMP)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $(LINKED) $(LDLIBS)

# mp4play: aviplay.c for MP4 and QuickTime files
mp4play: $(O)/mp4play.o $(MP4_CODECS) $(PLAYER_OBJS) $(XVID_LIB) $(AVI_A52) $(CONFIG_STAMP)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $(LINKED) $(LDLIBS)

$(O)/mp4play.o: aviplay.c quicktime.c aacdec.h ffvdec.h video/player.h third_party/minimp3.h third_party/stb_image.h Makefile $(CONFIG_STAMP) | $(O)
	$(CC) $(CPPFLAGS) $(AVI_INC) $(MP4_DEFS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

# wmvplay: aviplay.c for ASF files
wmvplay: $(O)/wmvplay.o $(WMV_CODECS) $(PLAYER_OBJS) $(XVID_LIB) $(AVI_A52) $(CONFIG_STAMP)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $(LINKED) $(LDLIBS)

$(O)/wmvplay.o: aviplay.c asf.c msmpeg4.h wmadec.h wmapro.h ffvdec.h video/player.h third_party/minimp3.h third_party/stb_image.h Makefile $(CONFIG_STAMP) | $(O)
	$(CC) $(CPPFLAGS) $(AVI_INC) $(WMV_DEFS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

# (FFmpeg's public headers only: not its internal config)
$(O)/ffvdec.o: ffvdec.c ffvdec.h video/player.h $(CONFIG_STAMP) | $(O)
	$(CC) $(BASE) $(CFLAGS) $(WARN) -std=c99 -I./third_party/config/ffmpeg -I./$(FF_DIR) -I./video -c -o $@ $<

# FFmpeg's own code with its own flags (as its configure gave them); the
# variant files once for each set of decoders: H.264 (h), WMV (w), both (hw)
$(O)/ffmpeg/%.o: $(FF_DIR)/%.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(BASE) $(CFLAGS) $(FF_FLAGS) -c -o $@ $<

define FF_VARIANT_RULES
$(O)/ffmpeg-$(1)/%.o: $(FF_DIR)/libavcodec/%.c $(CONFIG_STAMP)
	@mkdir -p $$(dir $$@)
	$$(CC) $$(BASE) $$(CFLAGS) $$(FF_FLAGS) $$(FF_VAR_$(1)) $(if $(findstring w,$(1)),,-UTINYVID_VC1) -c -o $$@ $$<

$(O)/libff-$(1).a: $(FF_OBJS) $(patsubst %,$(O)/ffmpeg-$(1)/%.o,$(FF_VARIANT))
	rm -f $$@
	$$(AR) rcs $$@ $$^
endef
$(foreach v,h w hw,$(eval $(call FF_VARIANT_RULES,$(v))))

# lrintf and llrint for an older uClibc, which lacks them
$(O)/libm_compat.o: libm_compat.c $(CONFIG_STAMP) | $(O)
	$(CC) $(BASE) $(CFLAGS) -fno-builtin -c -o $@ $<

$(O)/video/player.o: video/player.c video/player.h audio/audio.h third_party/xbmfont/xbmfont.h Makefile VERSION $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/aviplay.o: aviplay.c quicktime.c msmpeg4.h wmadec.h ffvdec.h video/player.h third_party/minimp3.h third_party/stb_image.h Makefile $(CONFIG_STAMP) | $(O)
	$(CC) $(CPPFLAGS) $(AVI_INC) $(AVI_DEFS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/mpegplay.o: mpegplay.c video/player.h third_party/minimp3.h Makefile $(CONFIG_STAMP) | $(O)
	$(CC) $(CPPFLAGS) $(MPEG_INC) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

# libmpeg2 and liba52 with their own defaults; config.h from third_party/config
$(O)/mpeg2/%.o: $(MPEG2_DIR)/libmpeg2/%.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(BASE) $(CFLAGS) -std=gnu99 -I./third_party/config/libmpeg2 \
		-I./$(MPEG2_DIR)/include -I./$(MPEG2_DIR)/libmpeg2 -c -o $@ $<

$(O)/a52/%.o: $(A52_DIR)/liba52/%.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(BASE) $(CFLAGS) -std=gnu99 -I./third_party/config/liba52 \
		-I./$(A52_DIR)/include -I./$(A52_DIR)/liba52 -c -o $@ $<

$(MPEG2_LIB): $(patsubst %,$(O)/mpeg2/%.o,$(MPEG2_SRCS))
	rm -f $@
	$(AR) rcs $@ $^

$(A52_LIB): $(patsubst %,$(O)/a52/%.o,$(A52_SRCS))
	rm -f $@
	$(AR) rcs $@ $^

# tinyvid: all players in one program; their main() is tinyvid.c's
multi: tinyvid

tinyvid: $(O)/tinyvid.o $(O)/multi/aviplay.o $(MULTI_CODECS) $(O)/multi/mpegplay.o $(PLAYER_OBJS) \
         $(XVID_LIB) $(MPEG2_LIB) $(A52_LIB) $(CONFIG_STAMP)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $(LINKED) $(LDLIBS)

$(O)/tinyvid.o: tinyvid.c video/player.h Makefile $(CONFIG_STAMP) | $(O)
	$(CC) $(CPPFLAGS) $(MULTI_NO) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/multi/aviplay.o: aviplay.c quicktime.c asf.c msmpeg4.h wmadec.h wmapro.h aacdec.h ffvdec.h video/player.h third_party/minimp3.h Makefile $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(AVI_INC) -DTINYVID_MULTI $(MULTI_DEFS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/multi/mpegplay.o: mpegplay.c video/player.h third_party/minimp3.h Makefile $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(MPEG_INC) -DTINYVID_MULTI $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/audio/%.o: audio/%.c audio/audio.h Makefile $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) -Wno-deprecated-declarations -c -o $@ $<

# Xvid's own code is compiled with its own (gnu89) defaults and no extra warnings.
# DivX 3 decoder: uses Xvid's internals, so it is built like Xvid
$(O)/msmpeg4.o: msmpeg4.c msmpeg4.h msmpeg4tab.h vlc.h $(CONFIG_STAMP) | $(O)
	$(CC) $(BASE) $(CFLAGS) $(XVID_ARCH) -I./third_party/xvidcore/src -c -o $@ $<

# WMA decoder. -fno-builtin: only the C89 maths functions it names (cos,
# sin, sqrt, pow, floor); gcc would make some cosf, sqrtf or sincos, which
# an older uClibc has not
$(O)/wmadec.o: wmadec.c wmadec.h wmatab.h vlc.h mdct.h $(CONFIG_STAMP) | $(O)
	$(CC) $(BASE) $(CFLAGS) -fno-builtin -c -o $@ $<

# WMA Pro decoder, and the MDCT of both: the same
$(O)/wmapro.o: wmapro.c wmapro.h wmaprotab.h vlc.h mdct.h $(CONFIG_STAMP) | $(O)
	$(CC) $(BASE) $(CFLAGS) -fno-builtin -c -o $@ $<

$(O)/mdct.o: mdct.c mdct.h $(CONFIG_STAMP) | $(O)
	$(CC) $(BASE) $(CFLAGS) -fno-builtin -c -o $@ $<

# AAC decoder: the same (sin, cos, sqrt, pow, ldexp)
$(O)/aacdec.o: aacdec.c aacdec.h aactab.h vlc.h $(CONFIG_STAMP) | $(O)
	$(CC) $(BASE) $(CFLAGS) -fno-builtin -c -o $@ $<

# xvidcore's decoder without what tinyvid never uses (xvid_trim.c): xvid.c,
# image/image.c and decoder.c compiled with those names mapped to stubs,
# xvidcore's files unchanged. XVID_TRIM=0: all of xvidcore's decoder.
XVID_TRIM_OUT = yv12_to_rgb=tinyvid_xvid_unused_ptr yv12_to_rgb_c=tinyvid_xvid_unused \
    yv12_to_bgr=tinyvid_xvid_unused_ptr yv12_to_bgr_c=tinyvid_xvid_unused \
    yv12_to_abgr=tinyvid_xvid_unused_ptr yv12_to_abgr_c=tinyvid_xvid_unused \
    yv12_to_rgba=tinyvid_xvid_unused_ptr yv12_to_rgba_c=tinyvid_xvid_unused \
    yv12_to_argb=tinyvid_xvid_unused_ptr yv12_to_argb_c=tinyvid_xvid_unused \
    yv12_to_yuyv=tinyvid_xvid_unused_ptr yv12_to_yuyv_c=tinyvid_xvid_unused \
    yv12_to_uyvy=tinyvid_xvid_unused_ptr yv12_to_uyvy_c=tinyvid_xvid_unused \
    yv12_to_bgri=tinyvid_xvid_unused_ptr yv12_to_bgri_c=tinyvid_xvid_unused \
    yv12_to_abgri=tinyvid_xvid_unused_ptr yv12_to_abgri_c=tinyvid_xvid_unused \
    yv12_to_rgbai=tinyvid_xvid_unused_ptr yv12_to_rgbai_c=tinyvid_xvid_unused \
    yv12_to_argbi=tinyvid_xvid_unused_ptr yv12_to_argbi_c=tinyvid_xvid_unused \
    yv12_to_yuyvi=tinyvid_xvid_unused_ptr yv12_to_yuyvi_c=tinyvid_xvid_unused \
    yv12_to_uyvyi=tinyvid_xvid_unused_ptr yv12_to_uyvyi_c=tinyvid_xvid_unused
XVID_TRIM_IN  = rgb555_to_yv12=tinyvid_xvid_unused_ptr rgb555_to_yv12_c=tinyvid_xvid_unused \
    rgb565_to_yv12=tinyvid_xvid_unused_ptr rgb565_to_yv12_c=tinyvid_xvid_unused \
    rgb_to_yv12=tinyvid_xvid_unused_ptr rgb_to_yv12_c=tinyvid_xvid_unused \
    bgr_to_yv12=tinyvid_xvid_unused_ptr bgr_to_yv12_c=tinyvid_xvid_unused \
    bgra_to_yv12=tinyvid_xvid_unused_ptr bgra_to_yv12_c=tinyvid_xvid_unused \
    abgr_to_yv12=tinyvid_xvid_unused_ptr abgr_to_yv12_c=tinyvid_xvid_unused \
    rgba_to_yv12=tinyvid_xvid_unused_ptr rgba_to_yv12_c=tinyvid_xvid_unused \
    argb_to_yv12=tinyvid_xvid_unused_ptr argb_to_yv12_c=tinyvid_xvid_unused \
    yuyv_to_yv12=tinyvid_xvid_unused_ptr yuyv_to_yv12_c=tinyvid_xvid_unused \
    uyvy_to_yv12=tinyvid_xvid_unused_ptr uyvy_to_yv12_c=tinyvid_xvid_unused \
    rgb555i_to_yv12=tinyvid_xvid_unused_ptr rgb555i_to_yv12_c=tinyvid_xvid_unused \
    rgb565i_to_yv12=tinyvid_xvid_unused_ptr rgb565i_to_yv12_c=tinyvid_xvid_unused \
    rgbi_to_yv12=tinyvid_xvid_unused_ptr rgbi_to_yv12_c=tinyvid_xvid_unused \
    bgri_to_yv12=tinyvid_xvid_unused_ptr bgri_to_yv12_c=tinyvid_xvid_unused \
    bgrai_to_yv12=tinyvid_xvid_unused_ptr bgrai_to_yv12_c=tinyvid_xvid_unused \
    abgri_to_yv12=tinyvid_xvid_unused_ptr abgri_to_yv12_c=tinyvid_xvid_unused \
    rgbai_to_yv12=tinyvid_xvid_unused_ptr rgbai_to_yv12_c=tinyvid_xvid_unused \
    argbi_to_yv12=tinyvid_xvid_unused_ptr argbi_to_yv12_c=tinyvid_xvid_unused \
    yuyvi_to_yv12=tinyvid_xvid_unused_ptr yuyvi_to_yv12_c=tinyvid_xvid_unused \
    uyvyi_to_yv12=tinyvid_xvid_unused_ptr uyvyi_to_yv12_c=tinyvid_xvid_unused
XVID_TRIM_PP  = init_postproc=tinyvid_xvid_init_postproc image_postproc=tinyvid_xvid_postproc
ifeq ($(XVID_TRIM),1)
$(O)/xvid/xvid.o:        XVID_D = $(addprefix -D,$(XVID_TRIM_OUT) $(XVID_TRIM_IN))
$(O)/xvid/image/image.o: XVID_D = $(addprefix -D,$(XVID_TRIM_OUT))
$(O)/xvid/decoder.o:     XVID_D = $(addprefix -D,$(XVID_TRIM_PP))
XVID_OBJS += $(O)/xvid/xvid_trim.o
endif

$(O)/xvid/%.o: third_party/xvidcore/src/%.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(BASE) $(CFLAGS) $(XVID_ARCH) $(XVID_D) -I./third_party/xvidcore/src -c -o $@ $<

$(O)/xvid/xvid_trim.o: xvid_trim.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(BASE) $(CFLAGS) $(XVID_ARCH) -I./third_party/xvidcore/src -c -o $@ $<

$(XVID_LIB): $(XVID_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

$(O):
	mkdir -p $@

sizes:
	@for p in $(PLAYERS); do \
		rm -f $$p; $(MAKE) -s MAP=$(O)/$$p.map $$p; \
		echo "== $$p"; awk -f tools/mapsize.awk $(O)/$$p.map; ls -l $$p; \
	done

size: $(PLAYERS)
	@size $(PLAYERS) 2>/dev/null || true
	@ls -l $(PLAYERS)

clean:
	rm -rf $(O) $(PLAYERS) tinyvid aviplay-sim mpegplay-sim mp4play-sim wmvplay-sim

# Binary release of this build: tinyvid-VERSION-linux-ARCH-LIBC-LINKAGE.tar.gz
# and its .sha256, in the top directory. Build from a clean tree at the
# release tag (make clean first), with the options you want to ship.
UPX ?= 0
SHA256SUM ?= sha256sum
release: $(PLAYERS) tinyvid
	@VERSION="$(VERSION)" CC="$(CC)" O="$(O)" STATIC="$(STATIC)" UPX="$(UPX)" \
	 SHA256SUM="$(SHA256SUM)" CFLAGS="$(CFLAGS)" LDFLAGS="$(LDFLAGS)" \
	 OPTIONS="STATIC=$(STATIC) XSHM=$(XSHM) MJPEG=$(MJPEG) DIVX3=$(DIVX3) WMA=$(WMA) WMAPRO=$(WMAPRO) MP2=$(MP2) AC3=$(AC3) AAC=$(AAC) H264=$(H264) AVI_H264=$(AVI_H264) VC1=$(VC1) AVI_VC1=$(AVI_VC1) AVI_AAC=$(AVI_AAC) AVI_MOV=$(AVI_MOV) MULTI_WMV=$(MULTI_WMV) SMALL_FONTS=$(SMALL_FONTS) AUDIO=$(strip $(AUDIO))" \
	 sh tools/release.sh

# Source archive of what is checked in (git archive), with its .sha256.
dist:
	git archive --format=tar --prefix=tinyvid-$(VERSION)/ HEAD | gzip -9 > tinyvid-$(VERSION)-src.tar.gz
	$(SHA256SUM) tinyvid-$(VERSION)-src.tar.gz > tinyvid-$(VERSION)-src.tar.gz.sha256
	@cat tinyvid-$(VERSION)-src.tar.gz.sha256

install: $(PLAYERS)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(PLAYERS) tinyvid.sh $(DESTDIR)$(BINDIR)/

install-multi: multi
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 tinyvid tinyvid.sh $(DESTDIR)$(BINDIR)/
	cd $(DESTDIR)$(BINDIR) && for p in $(MULTI_PLAYERS); do \
	    rm -f $$p && $(LINK) tinyvid $$p; done

uninstall:
	cd $(DESTDIR)$(BINDIR) && rm -f $(PLAYERS) tinyvid tinyvid.sh

# Test build: simulated sound device + trace output (see tests/run.sh).
aviplay-sim: aviplay.c video/player.c video/player.h tests/audio_sim.c $(AVI_CODECS) $(XVID_LIB) $(AVI_A52)
	$(CC) $(CPPFLAGS) $(AVI_INC) $(AVI_DEFS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -DTINYVID_TRACE -o $@ \
		aviplay.c video/player.c tests/audio_sim.c $(AVI_CODECS) $(XVID_LIB) $(AVI_A52) $(LDBASE) $(LDFLAGS) $(LDLIBS)

mp4play-sim: aviplay.c quicktime.c ffvdec.h video/player.c video/player.h tests/audio_sim.c $(MP4_CODECS) $(XVID_LIB) $(AVI_A52)
	$(CC) $(CPPFLAGS) $(AVI_INC) $(MP4_DEFS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -DTINYVID_TRACE -o $@ \
		aviplay.c video/player.c tests/audio_sim.c $(MP4_CODECS) $(XVID_LIB) $(AVI_A52) $(LDBASE) $(LDFLAGS) $(LDLIBS)

wmvplay-sim: aviplay.c asf.c video/player.c video/player.h tests/audio_sim.c $(WMV_CODECS) $(XVID_LIB) $(AVI_A52)
	$(CC) $(CPPFLAGS) $(AVI_INC) $(WMV_DEFS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -DTINYVID_TRACE -o $@ \
		aviplay.c video/player.c tests/audio_sim.c $(WMV_CODECS) $(XVID_LIB) $(AVI_A52) $(LDBASE) $(LDFLAGS) $(LDLIBS)

mpegplay-sim: mpegplay.c video/player.c video/player.h tests/audio_sim.c $(MPEG2_LIB) $(A52_LIB)
	$(CC) $(CPPFLAGS) $(MPEG_INC) $(BASE) $(CFLAGS) $(WARN) -std=c99 -DTINYVID_TRACE -o $@ \
		mpegplay.c video/player.c tests/audio_sim.c $(MPEG2_LIB) $(A52_LIB) $(LDBASE) $(LDFLAGS) $(LDLIBS)
