# tinyvid - small video players for X11
#
#   aviplay   AVI: Xvid/DivX 4/5, MJPEG; MP3, MP2, PCM
#   mpegplay  MPEG-1/2 program streams (.mpg, .vob, VCD .dat); MP2, AC3, LPCM
#
#   make                      both players, native build (dynamic, unless the
#                             toolchain is i386/uclibc: static by default)
#   make aviplay | mpegplay   one of them
#   make multi                tinyvid: both players in one program, which
#                             picks the player per file (smaller in static
#                             builds: one copy of libc, Xlib, the player)
#   make install-multi        tinyvid, plus links aviplay and mpegplay
#                             (LINK="ln -f" for hard links)
#   make STATIC=1             static build
#   make CC=i386-linux-uclibc-gcc
#   make MJPEG=1              also play Motion-JPEG AVIs (stb_image, ~+30 KB)
#   make MP2=1                aviplay: also MPEG-1/2 Layer I/II sound
#                             (mpegplay always has it)
#   make SMALL_FONTS=1        on-screen text from the 6x13 font only (~17 KB
#                             smaller; large screens get it scaled up)
#   make XSHM=1               MIT-SHM pictures (needs libXext): pictures cost
#                             the X connection almost nothing
#   make AUDIO="oss"          audio backends: any of pulse oss tinyalsa
#   make DEBUG=1              debug output, no stripping
#   make sizes                what each part adds to each player
#
# The bundled libraries (third_party/: xvidcore 1.3.7, libmpeg2 0.5.1, liba52
# 0.8.0, unpacked and unmodified) are compiled by this Makefile with the same
# compiler and flags; their configure scripts are not used.

CC      ?= gcc
AR      ?= ar
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin
LINK    ?= ln -sf

PLAYERS  = aviplay mpegplay
O        = build

MJPEG   ?= 0
MP2     ?= 0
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
ifeq ($(MJPEG),1)
    CPPFLAGS += -DWITH_MJPEG
endif
ifeq ($(MP2),1)
    CPPFLAGS += -DWITH_MP2
endif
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

# ---------------------------------------------------------------- rules
.PHONY: all multi clean install install-multi uninstall size sizes

all: $(PLAYERS)

aviplay: $(O)/aviplay.o $(PLAYER_OBJS) $(XVID_LIB)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $^ $(LDLIBS)

mpegplay: $(O)/mpegplay.o $(PLAYER_OBJS) $(MPEG2_LIB) $(A52_LIB)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(O)/video/player.o: video/player.c video/player.h audio/audio.h third_party/xbmfont/xbmfont.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/aviplay.o: aviplay.c video/player.h third_party/minimp3.h third_party/stb_image.h Makefile | $(O)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/mpegplay.o: mpegplay.c video/player.h third_party/minimp3.h Makefile | $(O)
	$(CC) $(CPPFLAGS) $(MPEG_INC) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

# libmpeg2 and liba52 with their own defaults; config.h from third_party/config
$(O)/mpeg2/%.o: $(MPEG2_DIR)/libmpeg2/%.c
	@mkdir -p $(dir $@)
	$(CC) $(BASE) $(CFLAGS) -std=gnu99 -I./third_party/config/libmpeg2 \
		-I./$(MPEG2_DIR)/include -I./$(MPEG2_DIR)/libmpeg2 -c -o $@ $<

$(O)/a52/%.o: $(A52_DIR)/liba52/%.c
	@mkdir -p $(dir $@)
	$(CC) $(BASE) $(CFLAGS) -std=gnu99 -I./third_party/config/liba52 \
		-I./$(A52_DIR)/include -I./$(A52_DIR)/liba52 -c -o $@ $<

$(MPEG2_LIB): $(patsubst %,$(O)/mpeg2/%.o,$(MPEG2_SRCS))
	rm -f $@
	$(AR) rcs $@ $^

$(A52_LIB): $(patsubst %,$(O)/a52/%.o,$(A52_SRCS))
	rm -f $@
	$(AR) rcs $@ $^

# tinyvid: both players in one program; their main() is tinyvid.c's
multi: tinyvid

tinyvid: $(O)/tinyvid.o $(O)/multi/aviplay.o $(O)/multi/mpegplay.o $(PLAYER_OBJS) \
         $(XVID_LIB) $(MPEG2_LIB) $(A52_LIB)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(O)/tinyvid.o: tinyvid.c video/player.h Makefile | $(O)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/multi/aviplay.o: aviplay.c video/player.h third_party/minimp3.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DTINYVID_MULTI $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/multi/mpegplay.o: mpegplay.c video/player.h third_party/minimp3.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(MPEG_INC) -DTINYVID_MULTI $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/audio/%.o: audio/%.c audio/audio.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) -Wno-deprecated-declarations -c -o $@ $<

# Xvid's own code is compiled with its own (gnu89) defaults and no extra warnings.
$(O)/xvid/%.o: third_party/xvidcore/src/%.c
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
	rm -rf $(O) $(PLAYERS) tinyvid aviplay-sim mpegplay-sim

install: $(PLAYERS)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(PLAYERS) tinyvid.sh $(DESTDIR)$(BINDIR)/

install-multi: multi
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 tinyvid tinyvid.sh $(DESTDIR)$(BINDIR)/
	cd $(DESTDIR)$(BINDIR) && for p in $(PLAYERS); do \
	    rm -f $$p && $(LINK) tinyvid $$p; done

uninstall:
	cd $(DESTDIR)$(BINDIR) && rm -f $(PLAYERS) tinyvid tinyvid.sh

# Test build: simulated sound device + trace output (see tests/run.sh).
aviplay-sim: aviplay.c video/player.c video/player.h tests/audio_sim.c $(XVID_LIB)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -DTINYVID_TRACE -o $@ \
		aviplay.c video/player.c tests/audio_sim.c $(XVID_LIB) $(LDBASE) $(LDFLAGS) $(LDLIBS)

mpegplay-sim: mpegplay.c video/player.c video/player.h tests/audio_sim.c $(MPEG2_LIB) $(A52_LIB)
	$(CC) $(CPPFLAGS) $(MPEG_INC) $(BASE) $(CFLAGS) $(WARN) -std=c99 -DTINYVID_TRACE -o $@ \
		mpegplay.c video/player.c tests/audio_sim.c $(MPEG2_LIB) $(A52_LIB) $(LDBASE) $(LDFLAGS) $(LDLIBS)
