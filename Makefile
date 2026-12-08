# xvidplay - small AVI player (Xvid/DivX 4/5 + MP3/PCM, X11)
#
#   make                      native build (dynamic, unless the toolchain is
#                             i386/uclibc, which links static by default)
#   make STATIC=1             static build
#   make CC=i386-linux-uclibc-gcc
#   make MJPEG=1              also play Motion-JPEG AVIs (stb_image, ~+30 KB)
#   make MP2=1                also play MPEG-1/2 Layer I/II audio
#   make AUDIO="oss"          audio backends: any of pulse oss tinyalsa
#   make DEBUG=1              debug output, no stripping
#
# Xvid is compiled from ./xvidcore (unpacked upstream 1.3.7, unmodified) with
# the same compiler and flags; no ./configure run is needed.

CC      ?= gcc
AR      ?= ar
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin

TARGET   = xvidplay
O        = build

MJPEG   ?= 0
MP2     ?= 0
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

SECTIONS = -ffunction-sections -fdata-sections
CFLAGS  ?= $(OPT)
CFLAGS  += $(SECTIONS)
WARN     = -Wall -Wextra -Wno-unused-parameter

CPPFLAGS += -I./xvidcore/src -I./audio
CPPFLAGS += $(foreach b,$(AUDIO),-DAUDIO_HAVE_$(shell echo $(b) | tr a-z A-Z))
CPPFLAGS += -DAUDIO_PULSE_APP_NAME='"xvidplay"' -DAUDIO_PULSE_LATENCY_MS=400 -DAUDIO_PULSE_PERIOD_MS=25
ifeq ($(MJPEG),1)
    CPPFLAGS += -DWITH_MJPEG
endif
ifeq ($(MP2),1)
    CPPFLAGS += -DWITH_MP2
endif

LDFLAGS += -Wl,--gc-sections $(STRIP_LD)
ifeq ($(STATIC),1)
    LDFLAGS += -static
    # static libX11 may need its xcb dependencies; pkg-config knows them
    X11_LIBS ?= $(shell pkg-config --static --libs x11 2>/dev/null || echo -lX11)
else
    X11_LIBS ?= -lX11
endif
LDLIBS += $(X11_LIBS) -lm -lrt

# ---------------------------------------------------------------- sources
include xvidcore/build/generic/sources.inc
XVID_OBJS = $(patsubst %.c,$(O)/xvid/%.o,$(SRC_GENERIC))
XVID_LIB  = $(O)/libxvidcore.a

AUDIO_SRCS = audio/audio.c
ifneq ($(filter tinyalsa,$(AUDIO)),)
    AUDIO_SRCS += audio/pcm.c
endif
APP_OBJS = $(O)/xvidplay.o $(patsubst audio/%.c,$(O)/audio/%.o,$(AUDIO_SRCS))

# ---------------------------------------------------------------- rules
.PHONY: all clean install uninstall size

all: $(TARGET)

$(TARGET): $(APP_OBJS) $(XVID_LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(APP_OBJS) $(XVID_LIB) $(LDLIBS)

$(O)/xvidplay.o: xvidplay.c minimp3.h stb_image.h audio/audio.h Makefile | $(O)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -std=c99 -c -o $@ $<

$(O)/audio/%.o: audio/%.c audio/audio.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-deprecated-declarations -c -o $@ $<

# Xvid's own code is compiled with its own (gnu89) defaults and no extra warnings.
$(O)/xvid/%.o: xvidcore/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(XVID_ARCH) -I./xvidcore/src -c -o $@ $<

$(XVID_LIB): $(XVID_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

$(O):
	mkdir -p $@

size: $(TARGET)
	@size $(TARGET) 2>/dev/null || true
	@ls -l $(TARGET)

clean:
	rm -rf $(O) $(TARGET) xvidplay-sim

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)

# Test build: simulated sound device + trace output (see test/run.sh).
xvidplay-sim: xvidplay.c test/audio_sim.c $(XVID_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -std=c99 -DXVIDPLAY_TRACE -o $@ \
		xvidplay.c test/audio_sim.c $(XVID_LIB) $(LDFLAGS) $(LDLIBS)
