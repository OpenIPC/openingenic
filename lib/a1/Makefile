# SPDX-License-Identifier: MIT
#
# make CROSS_COMPILE=mipsel-linux- ; make install DESTDIR=... ; make check
PREFIX	?= /usr
CC	:= $(CROSS_COMPILE)gcc
AR	:= $(CROSS_COMPILE)ar
CFLAGS	?= -O2
override CFLAGS += -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers \
	-D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -fPIC

OBJS := bits.o h264.o h265.o frame.o dec.o vc8000d.o dev.o v4l2.o display.o

all: liba1media.a liba1media.so

$(OBJS): $(wildcard *.h) ../../kernel/vdec/a1/hantrodec.h

liba1media.a: $(OBJS)
	$(AR) rcs $@ $^

liba1media.so: $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -Wl,-soname,liba1media.so.0 \
		-o $@ $^ -lpthread

test/fuzz: test/fuzz.c liba1media.a
	$(CC) $(CFLAGS) $(LDFLAGS) -I. -o $@ $^ -lpthread

# on the build host, against a stand-in for the kernel
SANITIZE := -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all

test/fuzz-host: test/fuzz.c test/mock.c $(filter-out dev.c v4l2.c display.c,\
		$(OBJS:.o=.c)) $(wildcard *.h)
	gcc $(CFLAGS) $(SANITIZE) -I. -o $@ $(filter %.c,$^) -lpthread

check: test/fuzz-host
	test/run-host.sh

install: all
	install -D -m 644 a1media.h $(DESTDIR)$(PREFIX)/include/a1media.h
	install -D -m 644 liba1media.a $(DESTDIR)$(PREFIX)/lib/liba1media.a
	install -D -m 755 liba1media.so $(DESTDIR)$(PREFIX)/lib/liba1media.so.0
	ln -sf liba1media.so.0 $(DESTDIR)$(PREFIX)/lib/liba1media.so

clean:
	rm -f $(OBJS) liba1media.a liba1media.so test/fuzz test/fuzz-host

.PHONY: all check install clean
