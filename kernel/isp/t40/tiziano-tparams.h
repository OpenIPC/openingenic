/*
 * The layout of the T40 ISP firmware's tuning parameters.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TPARAMS_H__
#define __TIZIANO_TPARAMS_H__

#include <linux/types.h>

/* the blocks' sizes, the same as in the tuning tool's messages */
#define TISP_AE_PARAM_SIZE	0x1040
#define TISP_AWB_PARAM_SIZE	0x1290
#define TISP_BLC_PARAM_SIZE	0x00fc
#define TISP_WDR_PARAM_SIZE	0x0a6c
#define TISP_DPC_PARAM_SIZE	0x0432
#define TISP_LSC_HEAD_SIZE	0x0124
#define TISP_LSC_LUT_SIZE	0x3600	/* there are three */
#define TISP_LSC_PARAM_SIZE	(TISP_LSC_HEAD_SIZE + 3 * TISP_LSC_LUT_SIZE)
#define TISP_GIB_PARAM_SIZE	0x0368
#define TISP_ADR_PARAM_SIZE	0x13f4
#define TISP_DMSC_PARAM_SIZE	0x17ba
#define TISP_CCM_PARAM_SIZE	0x01c4
#define TISP_GAMMA_PARAM_SIZE	0x026c
#define TISP_DEFOG_PARAM_SIZE	0x032c
#define TISP_LCE_PARAM_SIZE	0x03d8
#define TISP_MDNS_PARAM_SIZE	0x095e
#define TISP_YDNS_PARAM_SIZE	0x01d1
#define TISP_CDNS_PARAM_SIZE	0x02ab
#define TISP_BCSH_PARAM_SIZE	0x0574
#define TISP_CLM_PARAM_SIZE	0x49ec
#define TISP_YSP_PARAM_SIZE	0x0d68
#define TISP_SDNS_PARAM_SIZE	0x0b54
#define TISP_HLDC_PARAM_SIZE	0x0020
#define TISP_AF_PARAM_SIZE	0x054c

/* A byte per block, in the order of the hardware's bits: see enum tisp_block. */
struct tisp_top_param {
	u8 bypass[32];
	u8 bypass_wdr[32];
	u8 ctl[32];		/* for ISP_TOP_CTL2_* */
	u8 ctl_wdr[32];
};

/* registers that the tuning file sets, whatever they are; by physical address */
#define TISP_FILE_REG_NUM	14
struct tisp_file_regs {
	struct {
		u32 addr;
		u32 value;
	} reg[TISP_FILE_REG_NUM];
	u32 num;
};

/*
 * One set of parameters: a sensor's tuning file (/etc/sensor/<sensor>-t40.bin)
 * has two, for the day and for the night.  What is in a module's block only
 * the module knows; some blocks don't begin at an aligned address.
 */
struct tisp_tuning {
	struct tisp_top_param top;		/* 0x00000 */
	u8 ae[TISP_AE_PARAM_SIZE];		/* 0x00080 */
	u8 awb[TISP_AWB_PARAM_SIZE];		/* 0x010c0 */
	u8 blc[TISP_BLC_PARAM_SIZE];		/* 0x02350 */
	u8 wdr[TISP_WDR_PARAM_SIZE];		/* 0x0244c */
	u8 dpc[TISP_DPC_PARAM_SIZE];		/* 0x02eb8 */
	u8 reserved0[2];
	u8 lsc[TISP_LSC_PARAM_SIZE];		/* 0x032ec */
	u8 gib[TISP_GIB_PARAM_SIZE];		/* 0x0d610 */
	u8 adr[TISP_ADR_PARAM_SIZE];		/* 0x0d978 */
	u8 dmsc[TISP_DMSC_PARAM_SIZE];		/* 0x0ed6c */
	u8 reserved1[2];
	u8 ccm[TISP_CCM_PARAM_SIZE];		/* 0x10528 */
	u8 gamma[TISP_GAMMA_PARAM_SIZE];	/* 0x106ec */
	u8 defog[TISP_DEFOG_PARAM_SIZE];	/* 0x10958 */
	u8 lce[TISP_LCE_PARAM_SIZE];		/* 0x10c84 */
	u8 mdns[TISP_MDNS_PARAM_SIZE];		/* 0x1105c */
	u8 ydns[TISP_YDNS_PARAM_SIZE];		/* 0x119ba */
	u8 cdns[TISP_CDNS_PARAM_SIZE];		/* 0x11b8b */
	u8 reserved2[2];
	u8 bcsh[TISP_BCSH_PARAM_SIZE];		/* 0x11e38 */
	u8 clm[TISP_CLM_PARAM_SIZE];		/* 0x123ac */
	u8 ysp[TISP_YSP_PARAM_SIZE];		/* 0x16d98 */
	u8 sdns[TISP_SDNS_PARAM_SIZE];		/* 0x17b00 */
	u8 hldc[TISP_HLDC_PARAM_SIZE];		/* 0x18654 */
	u8 af[TISP_AF_PARAM_SIZE];		/* 0x18674 */
	struct {
		u8 reserved[0x3c0];
		struct tisp_file_regs regs;	/* 0x18f80 */
	} other;				/* 0x18bc0 */
} __aligned(4);					/* 0x18ff4 bytes */

/* what the core itself needs of the modules' blocks */
#define TISP_AE_DEFLICKER	0x314	/* struct tisp_ae_deflicker */
struct tisp_ae_deflicker {
	u16 enable;
	u16 fixed;		/* 0: automatic */
	u32 reserved[2];
	u32 hz;			/* of the light */
	u32 fps;
	u32 total_height;
	u32 total_width;
};
#define TISP_MDNS_ENABLE	0x4	/* bit 0 the reference frame, bit 1 the background */
#define TISP_MDNS_ENABLE2	0x7

#endif /* __TIZIANO_TPARAMS_H__ */
