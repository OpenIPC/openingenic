# SPDX-License-Identifier: MIT
#
# make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl- [O=dir] [CFLAGS=...]
#
# SOC: t10 t20 t21 t23 t30 t31 t40 t41
# make SOC=t31 install DESTDIR=...
# Builds libaudioProcess.so in O, by default out/<soc>.  README.md has more.

SOC ?= t31
O ?= out/$(SOC)
PREFIX ?= /usr

SOCS := t10 t20 t21 t23 t30 t31 t40 t41
ifeq ($(filter $(SOC),$(SOCS)),)
$(error SOC=$(SOC) is not one of: $(SOCS))
endif
# is <chips>: not empty if SOC is one of them
is = $(filter $1,$(SOC))

CC := $(CROSS_COMPILE)gcc
NM := $(CROSS_COMPILE)nm
STRIP := $(CROSS_COMPILE)strip
CHIP := $(shell echo $(SOC) | tr a-z A-Z)

# a library that fails one of the checks below must not stay
.DELETE_ON_ERROR:

LIB := $(O)/libaudioProcess.so
all: $(LIB)

SRCS := audio_process.c aec.c profile.c $(sort $(wildcard apm/*.c))
SRCS += $(sort $(wildcard webrtc/common_audio/*.c webrtc/common_audio/*/*.c webrtc/modules/*/*/*.c webrtc/modules/*/*/*/*.c))
# suppression of howling
SRCS += $(if $(call is,t23 t41),howling.c ne10/modules/dsp/NE10_fft.c ne10/modules/dsp/NE10_rfft_float32.c)

# No madd.s: whether it rounds once or twice depends on the FPU, and the results are to be the same on all.
# gcc 7 and later uses it even with -ffp-contract=off, unless told not to.
NO_MADD := -ffp-contract=off $(shell $(CC) -mno-madd4 -E -x c /dev/null > /dev/null 2>&1 && echo -mno-madd4)
FLAGS := -std=gnu11 -Wall -fPIC -ffunction-sections -fdata-sections $(NO_MADD) \
	-DSOC_$(CHIP) -D_GNU_SOURCE -I. $(or $(CFLAGS),-O2 -g)
FLAGS_webrtc := -DWEBRTC_POSIX -DWEBRTC_NS_FLOAT -DWEBRTC_AUDIO_PROCESSING_ONLY_BUILD -DNDEBUG
NE10 := -DNE10_UNROLL_LEVEL=1 -Ine10/inc -Ine10/modules/dsp
FLAGS_ne10 := $(NE10) -Wno-unused-function -Wno-unused-variable
FLAGS_howling := $(NE10)
FLAGS_apm := $(FLAGS_webrtc)

ifneq ($(call is,t40 t41),)
# The programs of these chips use 64-bit FPU registers.  Without this option the results are wrong and nothing
# reports it.  For the same reason libgcc's helpers between 64-bit integers and floating point must not be linked:
# they are built for 32-bit registers.
FLAGS += -mfpxx
FPU_CHECK = @! $(NM) $@ | grep -E ' __(fix|fixuns|float|floatun)(sf|df)?(di|disf|didf)$$' || \
	{ echo "$@: helper for the wrong FPU mode linked"; exit 1; }
endif

OBJS := $(patsubst %.c,$(O)/obj/%.o,$(SRCS))

$(LIB): $(OBJS) audioprocess.map
	$(CC) -shared -Wl,-soname,$(@F) -Wl,--gc-sections -Wl,--version-script=audioprocess.map -Wl,-z,defs \
		$(or $(CFLAGS),-O2 -g) $(LDFLAGS) -o $@ $(OBJS) -lm -lpthread
	$(FPU_CHECK)

$(O)/obj/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) $(FLAGS_$(firstword $(subst /, ,$*))) -MMD -MP -c -o $@ $<

-include $(OBJS:.o=.d)

install: $(LIB)
	install -d $(DESTDIR)$(PREFIX)/lib
	install -m 755 $(LIB) $(DESTDIR)$(PREFIX)/lib

strip: $(LIB)
	$(STRIP) $(LIB)

clean:
	rm -rf $(O)/obj $(LIB)

.PHONY: all install strip clean
