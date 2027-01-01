/*
 * The layout of the T41 ISP firmware's tuning parameters.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TPARAMS_H__
#define __TIZIANO_TPARAMS_H__

#include <linux/types.h>

#define TISP_AE_PARAM_SIZE		0x0910
#define TISP_AWB_PARAM_SIZE		0x12e4
#define TISP_BLC_PARAM_SIZE		0x00b0
#define TISP_WDR_PARAM_SIZE		0x072c
#define TISP_TMO_PARAM_SIZE		0x179c
#define TISP_DPC_PARAM_SIZE		0x05a2
#define TISP_LSC_PARAM_SIZE		0xd880
#define TISP_GIB_PARAM_SIZE		0x032c
#define TISP_ADR_PARAM_SIZE		0x0a60
#define TISP_DMSC_PARAM_SIZE		0x1076
#define TISP_CCM_PARAM_SIZE		0x0094
#define TISP_GAMMA_PARAM_SIZE		0x0238
#define TISP_DEFOG_PARAM_SIZE		0x02d8
#define TISP_LCE_PARAM_SIZE		0x015c
#define TISP_MDNS_PARAM_SIZE		0x061a
#define TISP_YDNS_PARAM_SIZE		0x00f5
#define TISP_CDNS_PARAM_SIZE		0x0161
#define TISP_BCSH_PARAM_SIZE		0x0168
#define TISP_CLM_PARAM_SIZE		0x24f4
#define TISP_YSP_PARAM_SIZE		0x0a78
#define TISP_SDNS_PARAM_SIZE		0x0384
#define TISP_HLDC_PARAM_SIZE		0x0020
#define TISP_AF_PARAM_SIZE		0x02f4
#define TISP_MSCA_PARAM_SIZE		0x00e8
#define TISP_MSCA_ATTR_PARAM_SIZE	0x01c4

/* Which blocks run, and how: a byte for each bit of a register. */
struct tisp_top_param {
	u8 bypass[32];		/* ISP_TOP_BYPASS, a set bit turns the block off */
	u8 ctl2[32];		/* ISP_TOP_CTL2 */
	u8 ctl[32];		/* ISP_TOP_CTL */
} __packed;
/* these two bits of "bypass" choose how the scaler's output range is converted instead */
#define TISP_TOP_CSCCR_STRETCH	30
#define TISP_TOP_CSCCR_DEFAULT	31

/* The parameters in use. The modules know the layout of their blocks. */
struct tisp_tuning {
	u32 blocks;				/* 0x00000, a bit for each of the following */
	struct tisp_top_param top;		/* 0x00004 */
	u32 reserved0;
	u8 ae[TISP_AE_PARAM_SIZE];		/* 0x00068 */
	u8 awb[TISP_AWB_PARAM_SIZE];		/* 0x00978 */
	u8 blc[TISP_BLC_PARAM_SIZE];		/* 0x01c5c, black level */
	u8 wdr[TISP_WDR_PARAM_SIZE];		/* 0x01d0c */
	u8 tmo[TISP_TMO_PARAM_SIZE];		/* 0x02438, tone mapping of WDR */
	u8 dpc[TISP_DPC_PARAM_SIZE];		/* 0x03bd4, dead pixels */
	u8 reserved7[2];
	u8 lsc[TISP_LSC_PARAM_SIZE];		/* 0x04178, lens shading */
	u8 gib[TISP_GIB_PARAM_SIZE];		/* 0x119f8, green balance */
	u8 reserved9[4];
	u8 adr[TISP_ADR_PARAM_SIZE];		/* 0x11d28, tone mapping by blocks */
	u8 dmsc[TISP_DMSC_PARAM_SIZE];		/* 0x12788, demosaicing */
	u8 reserved11[2];
	u8 ccm[TISP_CCM_PARAM_SIZE];		/* 0x13800, colour matrix */
	u8 gamma[TISP_GAMMA_PARAM_SIZE];	/* 0x13894 */
	u8 defog[TISP_DEFOG_PARAM_SIZE];	/* 0x13acc */
	u8 lce[TISP_LCE_PARAM_SIZE];		/* 0x13da4, tone curve */
	u8 mdns[TISP_MDNS_PARAM_SIZE];		/* 0x13f00, temporal noise filter */
	u8 ydns[TISP_YDNS_PARAM_SIZE];		/* 0x1451a */
	u8 cdns[TISP_CDNS_PARAM_SIZE];		/* 0x1460f, colour noise filter */
	u8 bcsh[TISP_BCSH_PARAM_SIZE];		/* 0x14770, brightness, contrast, saturation, hue */
	u8 clm[TISP_CLM_PARAM_SIZE];		/* 0x148d8, hue and saturation tables */
	u8 ysp[TISP_YSP_PARAM_SIZE];		/* 0x16dcc, sharpening */
	u8 sdns[TISP_SDNS_PARAM_SIZE];		/* 0x17844, spatial noise filter */
	u8 hldc[TISP_HLDC_PARAM_SIZE];		/* 0x17bc8, lens distortion */
	u8 af[TISP_AF_PARAM_SIZE];		/* 0x17be8 */
	u8 msca[TISP_MSCA_PARAM_SIZE];		/* 0x17edc, scalers */
	u8 msca_attr[TISP_MSCA_ATTR_PARAM_SIZE];	/* 0x17fc4 */
} __aligned(4);

/*
 * A tuning file (/etc/sensor/<sensor>-t41.bin) has a header and two sets of
 * parameters, for the day and for the night. In a set each block has a second
 * copy, for WDR, of what differs there; so the offsets are not those above,
 * except for the first word. See tisp_params_copy().
 */
#define TISP_SET_TOP		0x00004
#define TISP_SET_MDNS		0x17188
#define TISP_SET_REGS		0x1ee40		/* struct tisp_set_regs */
#define TISP_SET_VERSION	0x1efc0		/* the user's, or a 0: in place of the registers */
#define TISP_SET_VERSION_LEN	64
#define TISP_SET_SIZE		0x1f008

#define TISP_SET_REG_NUM	8
struct tisp_set_regs {
	u8 reserved[0x180];
	struct {
		u32 addr;	/* where the CPU sees it */
		u32 value;
	} reg[TISP_SET_REG_NUM];		/* 0x180 */
	u32 num;				/* 0x1c0 */
	u32 reserved1;
};

#endif /* __TIZIANO_TPARAMS_H__ */
