export DESTDIR ?=
export PREFIX ?= /usr/local
export CROSS_COMPILE =

export INCDIR ?= $(PREFIX)/include/tinyalsa
export LIBDIR ?= $(PREFIX)/lib
export BINDIR ?= $(PREFIX)/bin
export MANDIR ?= $(PREFIX)/share/man

.PHONY: all
all:
	$(MAKE) -C src
	$(MAKE) -C miniplay


.PHONY: clean
clean:
	$(MAKE) -C src clean
	$(MAKE) -C miniplay clean



