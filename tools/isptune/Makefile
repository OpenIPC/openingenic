# SPDX-License-Identifier: GPL-2.0
#
# make CROSS_COMPILE=mipsel-openipc-linux-musl- LDFLAGS=-static
PREFIX	?= /usr
CC	:= $(CROSS_COMPILE)gcc
CFLAGS	?= -Os

override CFLAGS += -std=gnu11 -Wall -Wextra

isptune: isptune.c ../../kernel/isp/t31/tiziano-tparams.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

install: isptune
	install -D -m 755 isptune $(DESTDIR)$(PREFIX)/bin/isptune

clean:
	rm -f isptune

.PHONY: install clean
