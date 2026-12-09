# aviplay - small AVI player (Xvid/DivX 4/5 + MP3/PCM, X11)
#
#   make                      native build (dynamic, unless the toolchain is
#                             i386/uclibc, which links static by default)
#   make STATIC=1             static build
#   make CC=i386-linux-uclibc-gcc
#   make MJPEG=1              also play Motion-JPEG AVIs (stb_image, ~+30 KB)
#   make MP2=1                also play MPEG-1/2 Layer I/II audio
#   make SMALL_FONTS=1        on-screen text from the 6x13 font only (~17 KB
#                             smaller; large screens get it scaled up)
#   make XSHM=1               MIT-SHM pictures (needs libXext): pictures cost
#                             the X connection almost nothing
#   make AUDIO="oss"          audio backends: any of pulse oss tinyalsa
#   make DEBUG=1              debug output, no stripping
#   make sizes                what each part adds to the program
#
# Xvid is compiled from third_party/xvidcore (unpacked upstream 1.3.7, unmodified) with
# the same compiler and flags; no ./configure run is needed.

CC      ?= gcc
AR      ?= ar
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin

TARGET   = aviplay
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
# About 500 ms of sound is kept queued (AUDIO_TARGET_MS in aviplay.c) so a
# busy desktop can't starve it; the device buffers must hold more than that:
# Pulse 750 ms, OSS 32 fragments of 4 KB (680 ms at 48 kHz stereo).
CPPFLAGS += -DAUDIO_PULSE_APP_NAME='"aviplay"' -DAUDIO_PULSE_LATENCY_MS=750 -DAUDIO_PULSE_PERIOD_MS=25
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
APP_OBJS = $(O)/aviplay.o $(PLAYER_OBJS)

# ---------------------------------------------------------------- rules
.PHONY: all clean install uninstall size sizes

all: $(TARGET)

$(TARGET): $(APP_OBJS) $(XVID_LIB)
	$(CC) $(BASE) $(CFLAGS) $(LDBASE) $(LDFLAGS) -o $@ $(APP_OBJS) $(XVID_LIB) $(LDLIBS)

$(O)/video/player.o: video/player.c video/player.h audio/audio.h third_party/xbmfont/xbmfont.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/aviplay.o: aviplay.c video/player.h third_party/minimp3.h third_party/stb_image.h Makefile | $(O)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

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
	rm -f $(TARGET)
	$(MAKE) MAP=$(O)/$(TARGET).map $(TARGET)
	awk -f tools/mapsize.awk $(O)/$(TARGET).map
	@ls -l $(TARGET)

size: $(TARGET)
	@size $(TARGET) 2>/dev/null || true
	@ls -l $(TARGET)

clean:
	rm -rf $(O) $(TARGET) aviplay-sim

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)

# Test build: simulated sound device + trace output (see tests/run.sh).
aviplay-sim: aviplay.c video/player.c video/player.h tests/audio_sim.c $(XVID_LIB)
	$(CC) $(CPPFLAGS) $(BASE) $(CFLAGS) $(WARN) -std=c99 -DTINYVID_TRACE -o $@ \
		aviplay.c video/player.c tests/audio_sim.c $(XVID_LIB) $(LDBASE) $(LDFLAGS) $(LDLIBS)
