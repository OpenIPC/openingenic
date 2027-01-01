/* SPDX-License-Identifier: MIT */
/* What the base of libimp needs to know about the chip.  Build with -DCHIP_T31, _T23, _T21 _T30, _T40, _T41, _T10 or _T20. */
#ifndef BASE_CHIP_H
#define BASE_CHIP_H

#if defined CHIP_T31
#define IMP_VERSION "1.1.6"	/* the vendor's version whose behaviour we have */
#define HAVE_MEMPOOL 1
#define HAVE_ALLOC_TAG 1
#define ALLOC_UNIT 256
#define HAVE_DUMP_FILES 1	/* /tmp/alloc_manager_info, /tmp/continuous_mem_info */
#define HAVE_DECODER 0
#define VBM_POOLS 5
#define FLUSH_WAIT 10000		/* us between two looks at a frame */
#define SIMD_CHIPS 0xff87dd		/* by get_cpu_id() */
#elif defined CHIP_T23
#define OWN_CORE 1
#define MODULE_DONE 0
#define IMP_VERSION "1.1.0"
#define HAVE_MEMPOOL 1
#define HAVE_ALLOC_TAG 1
#define ALLOC_UNIT 256
#define HAVE_DUMP_FILES 1	/* /tmp/alloc_manager_info, /tmp/continuous_mem_info */
#define HAVE_DECODER 1
#define VBM_POOLS 6
#define FLUSH_WAIT 100
#define SIMD_CHIPS 0x0007dd
#elif defined CHIP_T21
#define OWN_CORE 1
#define MODULE_DONE 0
#define IMP_VERSION "1.0.33"
#define HAVE_MEMPOOL 0
#define HAVE_DUMP_FILES 0
#define ALLOC_UNIT 4096	/* sizes are rounded up to this */
#define HAVE_ALLOC_TAG 0	/* does IMP_Alloc() put the name into struct imp_alloc? */
#define HAVE_DECODER 1
#define VBM_POOLS 5
#define FLUSH_WAIT 10000
#define SIMD_CHIPS 0x0007dd
#elif defined CHIP_T30
#define OWN_CORE 1
#define MODULE_DONE 0
#define IMP_VERSION "1.0.5"
#define HAVE_MEMPOOL 0
#define HAVE_DUMP_FILES 0
#define ALLOC_UNIT 4096
#define HAVE_ALLOC_TAG 0
#define HAVE_DECODER 1
#define VBM_POOLS 6
#define FLUSH_WAIT 10000
#define PIX_FMT_4BYTES 0x11	/* the original tests this number in place of PIX_FMT_RGBA */
#define SIMD_CHIPS 0x000fdd
#define PARTS 0xfff		/* the chips on which IMP_System_Init() starts the parts, by get_cpu_id(); on others it starts none */
#define KEEP_REGS 1		/* the registers stay mapped until IMP_System_Exit() */
#elif defined CHIP_T40 || defined CHIP_T41
#define IMP_VERSION "1.2.0"
#define HAVE_MEMPOOL 1
#define HAVE_POOL_FREE 0	/* IMP_System_MemPoolFree() */
#define HAVE_ALLOC_TAG 1
#define ALLOC_UNIT 256
#define HAVE_DUMP_FILES 1
#define HAVE_DECODER 0
#define HAVE_SIMD 0		/* is_has_simd128() */
#define VBM_POOLS 7		/* and as many behind them for the 2D unit's turned pictures */
#define HAVE_I2D_POOLS 1
#define FLUSH_WAIT 10000
#define PIX_FMT_4BYTES 0xf
#define MODULE_GROUPS 7
#define OWN_CORE 1
#elif defined CHIP_T10 || defined CHIP_T20
#define MODULE_DONE 0
#define IMP_VERSION "3.12.0"
#define HAVE_MEMPOOL 0
#define HAVE_DUMP_FILES 0
#define ALLOC_UNIT 4096
#define HAVE_ALLOC_TAG 0
#define HAVE_ALLOC_OWNER 0	/* struct imp_alloc has no room for the name */
#define ALLOC_TAKES_NAME 0	/* IMP_Alloc() has two arguments, the third register holds anything */
#define HAVE_DECODER 1
#define VBM_POOLS 5
#define FLUSH_WAIT 10000
#define PIX_FMT_4BYTES 0x11
#define SIMD_CHIPS 0x1d
#define PARTS 0x3f
#define OWN_CORE 1
#else
#error "no CHIP_xxx given"
#endif
#ifndef HAVE_POOL_FREE
#define HAVE_POOL_FREE HAVE_MEMPOOL
#endif
#ifndef HAVE_ALLOC_OWNER
#define HAVE_ALLOC_OWNER 1
#endif
#ifndef ALLOC_TAKES_NAME
#define ALLOC_TAKES_NAME 1
#endif
#ifndef HAVE_SIMD
#define HAVE_SIMD 1
#endif
#ifndef HAVE_I2D_POOLS
#define HAVE_I2D_POOLS 0
#endif
#ifndef MODULE_GROUPS
#define MODULE_GROUPS 6		/* instances of one kind of block */
#endif
#ifndef MODULE_DONE
#define MODULE_DONE 1		/* struct module has the hook "done"; without it all behind it is 4 bytes earlier */
#endif
#ifndef OWN_CORE
#define OWN_CORE 0		/* core.h in place of imp_int.h */
#endif
#ifndef PIX_FMT_4BYTES
#define PIX_FMT_4BYTES PIX_FMT_RGBA
#endif
#ifndef PARTS
#define PARTS 0		/* no question about the chip */
#endif
#ifndef KEEP_REGS
#define KEEP_REGS 0
#endif
#endif
