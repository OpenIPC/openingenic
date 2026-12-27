# SPDX-License-Identifier: MIT
#
# make CROSS_COMPILE=mipsel-linux- ; make install DESTDIR=...
PREFIX	?= /usr
CC	:= $(CROSS_COMPILE)gcc
CFLAGS	?= -O2
LIB	:= ../../lib/a1

override CFLAGS += -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers \
	-D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -I$(LIB)

TOOLS := a1-play a1-decode

all: $(TOOLS)

$(LIB)/liba1media.a: FORCE
	$(MAKE) -C $(LIB) liba1media.a

$(TOOLS): %: %.c stream.c stream.h $(LIB)/liba1media.a
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< stream.c $(LIB)/liba1media.a \
		-lpthread

install: all
	for t in $(TOOLS); do \
		install -D -m 755 $$t $(DESTDIR)$(PREFIX)/bin/$$t || exit 1; \
	done

clean:
	rm -f $(TOOLS)

FORCE:

.PHONY: all install clean FORCE
