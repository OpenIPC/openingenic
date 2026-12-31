# SPDX-License-Identifier: MIT
#
# make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl- [O=dir] [CFLAGS=...]
#
# SOC: t10 t20 t21 t23 t30 t31 t40 t41
# make SOC=t31 install DESTDIR=...
# Builds libimp.so, libalog.so and libsysutils.so in O, by default out/<soc>.  README.md has more.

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

LIBS := $(O)/libimp.so $(O)/libalog.so $(O)/libsysutils.so
all: $(LIBS)

# ---- libimp.so: the directories, in the order of the link
DIRS := base audio image isp framesource osd
ifneq ($(call is,t31 t40 t41),)
DIRS += avpu/api common avpu/front avpu/sched avpu/rc avpu/core
else
DIRS += helix/api helix/core helix/rc decoder
endif
DIRS += $(if $(call is,t10 t20 t30),ncu helix/t20)
DIRS += $(if $(call is,t30),helix/t30)
# a second core for JPEG
DIRS += $(if $(call is,t41),helix/t41 helix/core)

# files of a directory that the chip does not use
SKIP := $(if $(call is,t10 t20 t30),image/rotate.c)
SKIP += $(if $(call is,t40 t41),$(filter-out isp/isp_osd.c,$(wildcard isp/isp_*.c)),$(wildcard isp/isp4_*.c))
SKIP += $(if $(call is,t10 t20 t30),helix/core/h264_chip_t23.c)
SKIP += $(if $(call is,t30),helix/core/h264_list.c $(filter-out %/h264_list_t20.c,$(wildcard helix/t20/*.c)))

# directories of which the chip uses only these files
ONLY_helix/rc := $(if $(call is,t10 t20),t10/*.c t20/*.c)$(if $(call is,t30),t30/*.c rc_model.c)
ONLY_helix/core := $(if $(call is,t41),jpeg_hdr.c jpeg_quant.c jpeg_tab.c jpeg_list.c)

# sorted, so that the result does not depend on the language of the shell
files = $(foreach f,$(or $(strip $(ONLY_$1)),*.c),$(sort $(wildcard $1/$f)))
IMP_SRCS := $(filter-out $(SKIP),$(foreach d,$(DIRS),$(call files,$d)))
ALOG_SRCS := $(addprefix alog/,log_line.c log_write.c fake_dev.c event_tags.c logprint.c)
# T31's library has neither cipher nor LED
SYSUTILS_SRCS := $(addprefix sysutils/,base.c adc.c key.c $(if $(call is,t31),,cipher.c led.c) $(if $(call is,t10 t20 t30),efuse.c))

# Headers of other directories.  -iquote, because avpu/sched/sched.h must not take the place of <sched.h>.
AVPU := -iquote avpu/front -iquote avpu/core -iquote avpu/sched -iquote avpu/rc
HELIX := -iquote helix/core $(if $(call is,t30),-iquote helix/t30) $(if $(call is,t10 t20 t30),-iquote helix/t20) \
	-iquote helix/api -iquote helix/rc -iquote ncu
# only here the chip's plain name is a macro; elsewhere it is an ordinary name
FLAGS_image := -D$(CHIP)
# avpu/api has declarations of its own for the layers below
FLAGS_avpu = $(if $(filter avpu/api/%,$*),,$(AVPU))
# video_common.c; helix/api includes it
FLAGS_common := -iquote avpu/api
FLAGS_helix := $(if $(call is,t41),-iquote helix/core -iquote avpu/api -iquote helix/rc,$(HELIX))

WARN := -Wall
SECTIONS := -ffunction-sections -fdata-sections
# the kernel's number of a clock; uClibc 0.9.33 has no name for it
IMP_CFLAGS := -std=gnu11 $(WARN) -fPIC $(SECTIONS) -DCHIP_$(CHIP) -DSOC_$(CHIP) -D_GNU_SOURCE -DCLOCK_MONOTONIC_RAW=4 \
	$(or $(CFLAGS),-O2 -g)
SMALL_CFLAGS := -std=gnu11 $(WARN) -Wextra -fPIC -fvisibility=hidden $(SECTIONS) -DSOC_$(CHIP) -D_GNU_SOURCE \
	-Iinclude $(or $(CFLAGS),-Os)

ifneq ($(call is,t40 t41),)
# The programs of these chips use 64-bit FPU registers.  Without this option the results are wrong and nothing
# reports it.  For the same reason libgcc's helpers between 64-bit integers and floating point must not be linked:
# they are built for 32-bit registers.
IMP_CFLAGS += -mfpxx
FPU_CHECK = @! $(NM) $@ | grep -E ' __(fix|fixuns|float|floatun)(sf|df)?(di|disf|didf)$$' || \
	{ echo "$@: helper for the wrong FPU mode linked"; exit 1; }
endif

# A static or differently built C library or a program may bring its own mmap() and the like, with a 32-bit off_t.
OFF_T := (mmap|lseek|truncate|ftruncate|pread|pwrite|preadv|pwritev|readdir|sendfile|posix_fadvise|posix_fallocate|fseeko|ftello|lockf|sync_file_range)(64)?
OFF_T_CHECK = @! $(NM) -D --undefined-only $@ | grep -E ' $(OFF_T)$$' || \
	{ echo "$@: calls a function with an off_t"; exit 1; }

obj = $(patsubst %.c,$(O)/obj/%.o,$1)

# The two log functions come from the program or from libalog.so, which the program links with, as with the closed
# library.  So libalog.so is not named in the result; the first link only shows that nothing else is missing.
LINK_IMP = $(CC) -shared -Wl,-soname,libimp.so -Wl,--gc-sections -Wl,--version-script=imp.map $(or $(CFLAGS),-O2 -g) $(LDFLAGS)
$(O)/libimp.so: $(call obj,$(IMP_SRCS)) $(O)/libalog.so imp.map
	$(LINK_IMP) -Wl,-z,defs -o $@ $(filter %.o,$^) $(O)/libalog.so -lpthread -lm -ldl
	$(LINK_IMP) -o $@ $(filter %.o,$^) -lpthread -lm -ldl
	$(FPU_CHECK)
	$(OFF_T_CHECK)

$(O)/libalog.so: $(call obj,$(ALOG_SRCS))
$(O)/libsysutils.so: $(call obj,$(SYSUTILS_SRCS))
$(O)/libalog.so $(O)/libsysutils.so: small.map
	$(CC) -shared -Wl,-soname,$(@F) -Wl,--gc-sections -Wl,--version-script=small.map \
		$(or $(CFLAGS),-Os) $(LDFLAGS) -o $@ $(filter %.o,$^)

$(O)/obj/alog/%.o: alog/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(SMALL_CFLAGS) -MMD -MP -c -o $@ $<
$(O)/obj/sysutils/%.o: sysutils/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(SMALL_CFLAGS) -MMD -MP -c -o $@ $<
$(O)/obj/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(IMP_CFLAGS) $(FLAGS_$(firstword $(subst /, ,$*))) -iquote include -iquote common -MMD -MP -c -o $@ $<

-include $(patsubst %.o,%.d,$(call obj,$(IMP_SRCS) $(ALOG_SRCS) $(SYSUTILS_SRCS)))

install: $(LIBS)
	install -d $(DESTDIR)$(PREFIX)/lib
	install -m 755 $(LIBS) $(DESTDIR)$(PREFIX)/lib

strip: $(LIBS)
	$(STRIP) $(LIBS)

clean:
	rm -rf $(O)/obj $(LIBS)

.PHONY: all install strip clean
