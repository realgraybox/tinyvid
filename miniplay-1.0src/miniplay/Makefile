DESTDIR ?=
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/man

CROSS_COMPILE ?=
CC = $(CROSS_COMPILE)gcc

CFLAGS += -Wall 
CFLAGS += -I ../include
CFLAGS += -L ../src
CFLAGS += -Wall -Os -ffunction-sections -fdata-sections -Wno-deprecated-declarations -std=c99 -Wunused

VPATH = ../src:../include/tinyalsa

.PHONY: all
all: -ltinyalsa miniplay

miniplay: miniplay.c pcm.h mixer.h asoundlib.h -ltinyalsa
	$(CC) $(CFLAGS) -Wl,--gc-sections,--sort-common,-s -static $< -o $@ -ltinyalsa

.PHONY: clean
clean:
	rm -f miniplay

.PHONY: install
install: tinyplay
	install -d $(DESTDIR)$(BINDIR)
	install tinyplay $(DESTDIR)$(BINDIR)/
	install -d $(DESTDIR)$(MANDIR)/man1
	install tinyplay.1 $(DESTDIR)$(MANDIR)/man1/


