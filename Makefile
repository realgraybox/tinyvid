CC      ?= gcc

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

TARGET  = xvidplay
SRCS    = xvidplay.c
OBJS    = $(SRCS:.c=.o)

# Keep the previous behaviour: i386 toolchains link statically unless told otherwise.
TARGET_MACHINE := $(shell $(CC) -dumpmachine)
ifneq ($(findstring i386,$(TARGET_MACHINE)),)
    STATIC ?= 1
endif

CFLAGS  ?= -Os
CFLAGS  += -Wall -Wextra -Wunused -std=c99 -D_POSIX_C_SOURCE=200809L \
			-I./xvidcore/src -I./miniplay-1.0src/include/tinyalsa -std=c99 -Wno-deprecated-declarations \
			-ffunction-sections -fdata-sections

LDFLAGS +=  -Wl,--gc-sections,--sort-common,-s -static
		
LDLIBS  ?= ./xvidcore/build/generic/=build/libxvidcore.a ./miniplay-1.0src/src/libtinyalsa.a -lX11 -lm

ifeq ($(STATIC),1)
    LDFLAGS += -static
endif

.PHONY: all clean install uninstall

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)
