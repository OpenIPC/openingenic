/*
 * Brightness, contrast, saturation and hue: the RGB to YUV conversion (bcsh).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "include/tx-isp-debug.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define BCSH_BASE	0x8000
#define BCSH_REG_NUM	29

/*
 * The matrices are for three lights: a (incandescent, 2800 K), t (3800 K) and
 * d (daylight, 5000 K).
 */
/* tuning parameters */
u32 tisp_BCSH_au32CCMMatrix_d[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
} };
u32 tisp_BCSH_au32CCMMatrix_t[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
} };
u32 tisp_BCSH_au32CCMMatrix_a[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
} };
u32 tisp_BCSH_au32HDP[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 24, 88 }
};
u32 tisp_BCSH_au32HBP[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 800, 864 }
};
u32 tisp_BCSH_au32HLSP[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 8, 24 }
};
u32 tisp_BCSH_au32Sthres[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 10, 42 }
};
u32 tisp_BCSH_au32EvList[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { 50, 100, 500, 768, 2000, 3000, 4000, 5000, 7000 }
};
u32 tisp_BCSH_au32SminListS[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 768 }
};
u32 tisp_BCSH_au32SmaxListS[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 1280 }
};
u32 tisp_BCSH_au32SminListM[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 768 }
};
u32 tisp_BCSH_au32SmaxListM[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 1280 }
};
u32 tisp_BCSH_au32C[TISP_SENSORS][5] = {
	[0 ... TISP_SENSORS - 1] = { 0, 16, 836, 8, 844 }
};
u32 tisp_BCSH_au32Cxl[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 16 }
};
u32 tisp_BCSH_au32Cxh[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 836 }
};
u32 tisp_BCSH_au32Cyl[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 8 }
};
u32 tisp_BCSH_au32Cyh[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 844 }
};
u32 tisp_BCSH_u32B[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 1024 };
u32 tisp_BCSH_au32OffsetRGB[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 2] = 1024 }
};
u32 tisp_BCSH_au32OffsetYUVy[TISP_SENSORS][2] = {
	[0 ... TISP_SENSORS - 1] = { 960, 1088 }
};
u32 tisp_BCSH_au32clip0[TISP_SENSORS][4];
u32 tisp_BCSH_au32clip1[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 0, 876, 64, 956 }
};
u32 tisp_BCSH_au32CCMMatrix_d_wdr[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
} };
u32 tisp_BCSH_au32CCMMatrix_t_wdr[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
} };
u32 tisp_BCSH_au32CCMMatrix_a_wdr[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
} };
u32 tisp_BCSH_au32HDP_wdr[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 24, 88 }
};
u32 tisp_BCSH_au32HBP_wdr[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 800, 864 }
};
u32 tisp_BCSH_au32HLSP_wdr[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 8, 24 }
};
u32 tisp_BCSH_au32Sthres_wdr[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 10, 42 }
};
u32 tisp_BCSH_au32EvList_wdr[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { 50, 100, 500, 768, 2000, 3000, 4000, 5000, 7000 }
};
u32 tisp_BCSH_au32SminListS_wdr[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 768 }
};
u32 tisp_BCSH_au32SmaxListS_wdr[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 1280 }
};
u32 tisp_BCSH_au32SminListM_wdr[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 768 }
};
u32 tisp_BCSH_au32SmaxListM_wdr[TISP_SENSORS][9] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 8] = 1280 }
};
u32 tisp_BCSH_au32OffsetRGB_wdr[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 2] = 1024 }
};
s32 MMatrix[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	16843, 33030, 6423,
	-9699, -19071, 28770,
	28770, -24117, -4653,
} };
s32 MinvMatrix[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	76290, 0, 104582,
	76290, -25651, -53314,
	76290, 132239, 0,
} };
u32 tisp_BCSH_au32clip2[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 64, 940, 64, 956 }
};

/* the tables in use: normal or WDR */
u32 *tisp_BCSH_au32CCMMatrix_d_now[TISP_SENSORS] = {
	tisp_BCSH_au32CCMMatrix_d[0], tisp_BCSH_au32CCMMatrix_d[1]
};
u32 *tisp_BCSH_au32CCMMatrix_t_now[TISP_SENSORS] = {
	tisp_BCSH_au32CCMMatrix_t[0], tisp_BCSH_au32CCMMatrix_t[1]
};
u32 *tisp_BCSH_au32CCMMatrix_a_now[TISP_SENSORS] = {
	tisp_BCSH_au32CCMMatrix_a[0], tisp_BCSH_au32CCMMatrix_a[1]
};
u32 *tisp_BCSH_au32HDP_now[TISP_SENSORS] = { tisp_BCSH_au32HDP[0], tisp_BCSH_au32HDP[1] };
u32 *tisp_BCSH_au32HBP_now[TISP_SENSORS] = { tisp_BCSH_au32HBP[0], tisp_BCSH_au32HBP[1] };
u32 *tisp_BCSH_au32HLSP_now[TISP_SENSORS] = { tisp_BCSH_au32HLSP[0], tisp_BCSH_au32HLSP[1] };
u32 *tisp_BCSH_au32Sthres_now[TISP_SENSORS] = { tisp_BCSH_au32Sthres[0], tisp_BCSH_au32Sthres[1] };
u32 *tisp_BCSH_au32EvList_now[TISP_SENSORS] = { tisp_BCSH_au32EvList[0], tisp_BCSH_au32EvList[1] };
u32 *tisp_BCSH_au32SminListS_now[TISP_SENSORS] = { tisp_BCSH_au32SminListS[0], tisp_BCSH_au32SminListS[1] };
u32 *tisp_BCSH_au32SmaxListS_now[TISP_SENSORS] = { tisp_BCSH_au32SmaxListS[0], tisp_BCSH_au32SmaxListS[1] };
u32 *tisp_BCSH_au32SminListM_now[TISP_SENSORS] = { tisp_BCSH_au32SminListM[0], tisp_BCSH_au32SminListM[1] };
u32 *tisp_BCSH_au32SmaxListM_now[TISP_SENSORS] = { tisp_BCSH_au32SmaxListM[0], tisp_BCSH_au32SmaxListM[1] };
u32 *tisp_BCSH_au32OffsetRGB_now[TISP_SENSORS] = { tisp_BCSH_au32OffsetRGB[0], tisp_BCSH_au32OffsetRGB[1] };

u32 tisp_BCSH_au32clip[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 0, 1023, 0, 1023 }
};

/* cosine and sine of the hue angle at three settings, 16 fraction bits */
u32 HueIndex[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 0, 60, 120 }
};
u32 CosValue[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 32768, 65536, 32768 }
};
u32 SinValue[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { 56756, 0, 56756 }
};
u8 bcsh_hue[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 60 };		/* 60: no rotation */

/* working values, partly derived from the parameters */
u32 tisp_BCSH_au32HMatrix[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1025, 15876, 16115,
	16382, 2309, 351,
	16382, 753, 2715,
} };
u32 tisp_BCSH_au32Svalue[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 768, 1280, 768, 1280 }
};
u32 tisp_BCSH_u32OffsetRGB2yuv[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 2] = 1024 }
};
u32 tisp_BCSH_au32Offset0[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 2] = 1024 }
};
u32 tisp_BCSH_au32Offset1[TISP_SENSORS][3] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 2] = 1024 }
};
s32 tisp_BCSH_as32CCMMatrix_d[TISP_SENSORS][9], tisp_BCSH_as32CCMMatrix_t[TISP_SENSORS][9];
s32 tisp_BCSH_as32CCMMatrix_a[TISP_SENSORS][9], tisp_BCSH_as32CCMMatrix[TISP_SENSORS][9];
u32 tisp_BCSH_u32HDPslope[TISP_SENSORS], tisp_BCSH_u32HBPslope[TISP_SENSORS];
u32 tisp_BCSH_u32HLSPslope[TISP_SENSORS];
u32 tisp_BCSH_u32Cslope0[TISP_SENSORS], tisp_BCSH_u32Cslope1[TISP_SENSORS];
u32 tisp_BCSH_u32Cslope2[TISP_SENSORS];
u32 tisp_BCSH_u32Sstep[TISP_SENSORS][2];
struct tisp_bcsh_regs tisp_BCSH[TISP_SENSORS];

/* the user's settings: 128 is neutral, 0 and 255 are the ends */
static u8 bcsh_brightness[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 128 };
static u8 bcsh_contrast[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 128 };
static u8 bcsh_saturation[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 128 };
static u8 bcsh_hue_in[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 128 };

/* luma range for JPEG channels, in place of the contrast curve */
static u8 s_bcsh_mjpeg_mode[TISP_SENSORS];
static u8 s_bcsh_mjpeg_y_range_low[TISP_SENSORS];
static u8 s_bcsh_mjpeg_y_range_high[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 255 };

static u32 BCSH_ct[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 6000 };
static u32 BCSH_ev[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 400000 };

static int bcsh_wdr_en;		/* one for all sensors */

static struct {
	u32 force;		/* recompute all, whatever changed */
	u32 ev;
	u32 ev_thres;		/* smaller changes don't count */
	u32 ct;
	u32 ct_thres;
} BCSH_real[TISP_SENSORS];

static struct tisp_matrix_attr bcsh_ctrl[TISP_SENSORS];

/* Svalue and C with the user's settings applied */
static u32 tisp_BCSH_ai32Svalue[TISP_SENSORS][4];
static u32 tisp_BCSH_ai32C[TISP_SENSORS][5];

static const struct tiz_param bcsh_param[] = {
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_d),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_t),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_a),
	TIZ_PARAM(tisp_BCSH_au32HDP),
	TIZ_PARAM(tisp_BCSH_au32HBP),
	TIZ_PARAM(tisp_BCSH_au32HLSP),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32Sthres),
	TIZ_PARAM(tisp_BCSH_au32EvList),
	TIZ_PARAM(tisp_BCSH_au32SminListS),
	TIZ_PARAM(tisp_BCSH_au32SmaxListS),
	TIZ_PARAM(tisp_BCSH_au32SminListM),
	TIZ_PARAM(tisp_BCSH_au32SmaxListM),
	TIZ_PARAM(tisp_BCSH_au32C),
	TIZ_PARAM(tisp_BCSH_au32Cxl),
	TIZ_PARAM(tisp_BCSH_au32Cxh),
	TIZ_PARAM(tisp_BCSH_au32Cyl),
	TIZ_PARAM(tisp_BCSH_au32Cyh),
	TIZ_PARAM(tisp_BCSH_u32B),
	TIZ_PARAM(tisp_BCSH_au32OffsetRGB),
	TIZ_PARAM(tisp_BCSH_au32OffsetYUVy),
	TIZ_PARAM(tisp_BCSH_au32clip0),
	TIZ_PARAM(tisp_BCSH_au32clip1),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_d_wdr),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_t_wdr),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_a_wdr),
	TIZ_PARAM(tisp_BCSH_au32HDP_wdr),
	TIZ_PARAM(tisp_BCSH_au32HBP_wdr),
	TIZ_PARAM(tisp_BCSH_au32HLSP_wdr),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32Sthres_wdr),
	TIZ_PARAM(tisp_BCSH_au32EvList_wdr),
	TIZ_PARAM(tisp_BCSH_au32SminListS_wdr),
	TIZ_PARAM(tisp_BCSH_au32SmaxListS_wdr),
	TIZ_PARAM(tisp_BCSH_au32SminListM_wdr),
	TIZ_PARAM(tisp_BCSH_au32SmaxListM_wdr),
	TIZ_PARAM(tisp_BCSH_au32OffsetRGB_wdr),
	TIZ_PARAM(MMatrix),
	TIZ_PARAM(MinvMatrix),
	TIZ_PARAM(tisp_BCSH_au32clip2),
};

static const struct tiz_module bcsh_module = {
	.offset = offsetof(struct tisp_tuning, bcsh_ccmmatrix_d),
	.param = bcsh_param,
	.param_num = ARRAY_SIZE(bcsh_param),
};

/*
 * The HLSP field for the case that the low or the high exposure end of clip0
 * says so: { low on, ev index, high on, ev index }.  The two values fade out
 * towards the exposure at the index.
 */
static u32 bcsh_hlsp_value(u8 vi, const u32 *hlsp)
{
	const u32 *clip0 = tisp_BCSH_au32clip0[vi];
	u8 low_on = clip0[0], low = clip0[1];
	u8 high_on = clip0[2], high = clip0[3];
	const u32 *ev_list = tisp_BCSH_au32EvList_now[vi];
	const u32 *p = tisp_BCSH_au32HLSP_now[vi];
	u32 ev = BCSH_ev[vi] >> 10;
	u32 a, b, ev0, ev1;

	low = clamp_t(u8, low, 1, 9);
	high = clamp_t(u8, high, 1, 9);

	if (low_on == 1) {
		ev1 = ev_list[low - 1];
		if (ev < ev1) {
			a = tiz_absdiff(ev, 1) * p[2] / (ev1 - 1);
			b = tiz_absdiff(ev, 1) * p[1] / (ev1 - 1);
			return a << 16 | b;
		}
	}

	if (high_on == 1) {
		ev1 = ev_list[8];
		if (ev >= ev1)
			return 0;
		ev0 = ev_list[high - 1];
		if (ev > ev0) {
			a = p[2] - (ev - ev0) * p[2] / (ev1 - ev0);
			b = p[1] - (ev - ev0) * p[1] / (ev1 - ev0);
			return a << 16 | b;
		}
	}

	return hlsp[2] << 16 | hlsp[1];
}

int tiziano_bcsh_lut_parameter(u8 vi, struct tisp_bcsh_regs r)
{
	const u32 *h = r.HMatrix;
	const u32 val[BCSH_REG_NUM] = {
		r.clip[0] << 16 | r.clip[1],
		r.clip1[0] << 16 | r.clip1[1],
		r.clip2[0] << 16 | r.clip2[1],
		r.clip[2] << 16 | r.clip[3],
		r.clip1[2] << 16 | r.clip1[3],
		r.clip2[2] << 16 | r.clip2[3],
		r.offset1[0] << 16 | r.offset0[0],
		r.offset1[1] << 16 | r.offset0[1],
		r.offset1[2] << 16 | r.offset0[2],
		h[1] << 16 | h[0],
		h[2],
		h[4] << 16 | h[3],
		h[5],
		h[7] << 16 | h[6],
		h[8],
		*r.HDPslope << 16 | r.HDP[0],
		r.HDP[2] << 16 | r.HDP[1],
		*r.HBPslope << 16 | r.HBP[0],
		r.HBP[2] << 16 | r.HBP[1],
		*r.HLSPslope << 16 | r.HLSP[0],
		bcsh_hlsp_value(vi, r.HLSP),
		*r.Cslope0 << 16 | r.C[0],
		*r.Cslope2 << 16 | *r.Cslope1,
		r.C[2] << 16 | r.C[1],
		r.C[4] << 16 | r.C[3],
		r.Sstep[1] << 16 | r.Sstep[0] << 3 | r.Sthres[0],
		r.Sthres[2] << 16 | r.Sthres[1],
		r.Svalue[0] << 16 | r.Svalue[1],
		r.Svalue[2] << 16 | r.Svalue[3],
	};
	int i;

	for (i = 0; i < BCSH_REG_NUM; i++)
		system_reg_write(BCSH_BASE + i * 4, val[i]);

	return 0;
}

static void bcsh_dump_pair(u32 high, u32 low)
{
	isp_printf(2, "%d:   %d:\n", high, low);
}

/* the register fields, one register per line, the upper half first */
void tiziano_bcsh_dump2(struct tisp_bcsh_regs r)
{
	const u32 *h = r.HMatrix;
	int i;

	isp_printf(2, "-----BCSH regs dump-----\n");
	isp_printf(2, "%d:  %d:\n", r.clip[0], r.clip[1]);
	bcsh_dump_pair(r.clip1[0], r.clip1[1]);
	bcsh_dump_pair(r.clip2[0], r.clip2[1]);
	bcsh_dump_pair(r.clip[2], r.clip[3]);
	bcsh_dump_pair(r.clip1[2], r.clip1[3]);
	bcsh_dump_pair(r.clip2[2], r.clip2[3]);
	for (i = 0; i < 3; i++)
		bcsh_dump_pair(r.offset1[i], r.offset0[i]);
	for (i = 0; i < 9; i += 3) {
		bcsh_dump_pair(h[i + 1], h[i]);
		isp_printf(2, i ? "%d\n" : "%d:\n", h[i + 2]);
	}
	bcsh_dump_pair(*r.HDPslope, r.HDP[0]);
	bcsh_dump_pair(r.HDP[2], r.HDP[1]);
	bcsh_dump_pair(*r.HBPslope, r.HBP[0]);
	bcsh_dump_pair(r.HBP[2], r.HBP[1]);
	bcsh_dump_pair(*r.HLSPslope, r.HLSP[0]);
	bcsh_dump_pair(r.HLSP[2], r.HLSP[1]);
	bcsh_dump_pair(*r.Cslope0, r.C[0]);
	bcsh_dump_pair(*r.Cslope2, *r.Cslope1);
	bcsh_dump_pair(r.C[2], r.C[1]);
	bcsh_dump_pair(r.C[4], r.C[3]);
	isp_printf(2, "%d    %d  %d\n", r.Sstep[1], r.Sstep[0], r.Sthres[0]);
	isp_printf(2, "%d    %d \n", r.Sthres[2], r.Sthres[1]);
	isp_printf(2, "%d    %d \n", r.Svalue[0], r.Svalue[1]);
	isp_printf(2, "%d    %d \n", r.Svalue[2], r.Svalue[3]);
}

void tiziano_bcsh_dump(void)
{
	u32 reg;

	isp_printf(2, "-----BCSH regs dump-----\n");
	for (reg = BCSH_BASE; reg < BCSH_BASE + BCSH_REG_NUM * 4; reg += 4)
		isp_printf(2, "0x%x: 0x%x\n", reg, system_reg_read(reg));
}

void tiziano_bcsh_reg2para(s32 *par, const u32 *reg)
{
	tiz_matrix_from_reg(par, reg);
}

void tiziano_bcsh_para2reg(u32 *reg, const s32 *par)
{
	tiz_matrix_to_reg(reg, par);
}

void tiziano_bcsh_Tccm_Comp2Orig(u8 vi)
{
	tiziano_bcsh_reg2para(tisp_BCSH_as32CCMMatrix_d[vi], tisp_BCSH_au32CCMMatrix_d_now[vi]);
	tiziano_bcsh_reg2para(tisp_BCSH_as32CCMMatrix_t[vi], tisp_BCSH_au32CCMMatrix_t_now[vi]);
	tiziano_bcsh_reg2para(tisp_BCSH_as32CCMMatrix_a[vi], tisp_BCSH_au32CCMMatrix_a_now[vi]);
}

/* the matrix for colour temperature ct, like tiziano_ct_ccm_interpolation() */
void tiziano_ct_bcsh_interpolation(u8 vi, u32 ct)
{
	enum { LIGHT_D, LIGHT_D_T, LIGHT_T, LIGHT_T_A, LIGHT_A };
	static int light, light_last;	/* as there, for both sensors together */
	s32 *m = tisp_BCSH_as32CCMMatrix[vi];

	if (ct > 4950)
		light = LIGHT_D;
	else if (ct > 3850)
		light = LIGHT_D_T;
	else if (ct > 3750)
		light = LIGHT_T;
	else if (ct > 2850)
		light = LIGHT_T_A;
	else
		light = LIGHT_A;

	/* no change within the range of one light */
	if (!BCSH_real[vi].force && light == light_last &&
	    light != LIGHT_D_T && light != LIGHT_T_A)
		return;
	light_last = light;

	switch (light) {
	case LIGHT_D:
		memcpy(m, tisp_BCSH_as32CCMMatrix_d[vi], sizeof(tisp_BCSH_as32CCMMatrix[vi]));
		break;
	case LIGHT_D_T:
		tiz_matrix_blend(m, tisp_BCSH_as32CCMMatrix_t[vi], tisp_BCSH_as32CCMMatrix_d[vi],
				 ct - 3850, 4950 - 3850);
		break;
	case LIGHT_T:
		memcpy(m, tisp_BCSH_as32CCMMatrix_t[vi], sizeof(tisp_BCSH_as32CCMMatrix[vi]));
		break;
	case LIGHT_T_A:
		tiz_matrix_blend(m, tisp_BCSH_as32CCMMatrix_a[vi], tisp_BCSH_as32CCMMatrix_t[vi],
				 ct - 2850, 3750 - 2850);
		break;
	case LIGHT_A:
		memcpy(m, tisp_BCSH_as32CCMMatrix_a[vi], sizeof(tisp_BCSH_as32CCMMatrix[vi]));
		break;
	}
	memcpy(bcsh_ctrl[vi].matrix, m, sizeof(bcsh_ctrl[vi].matrix));
}

/* writes the sensor's values, before each of its pictures */
int tisp_bcsh_all_reg_cfg(u8 vi)
{
	return tiziano_bcsh_lut_parameter(vi, tisp_BCSH[vi]);
}

/* a * b with 16 fraction bits, the magnitude rounded; b is shifted left first */
static s32 bcsh_mul(s32 a, s32 b, int shift)
{
	u32 v = fix_point_mult2_32(16, abs(a), (u32)abs(b) << shift);

	return (a < 0) != (b < 0) ? -v : v;
}

/* v / 64, rounded towards 0 */
static s32 bcsh_drop_fraction(s32 v)
{
	return v < 0 ? -(-v >> 6) : v >> 6;
}

/* a function of the hue, given by two of the three points of table y */
static u32 bcsh_hue_line(u8 vi, u32 hue, const u32 *y, int i)
{
	const u32 *x = HueIndex[vi];

	return tiz_line(hue, x[i], x[i + 1], y[i], y[i + 1]);
}

/*
 * out = to_yuv * ccm * to_rgb, with the chroma rows turned by the hue angle.
 * ccm has 10 fraction bits, the other two 16.
 */
void tiziano_bcsh_Tccm_RGBYUV(u8 vi, s32 *out, const s32 *to_yuv, const s32 *ccm, const s32 *to_rgb)
{
	s32 row[3], u, v;
	u32 hue, cosv, sinv;
	int i, j, k;

	for (i = 0; i < 3; i++) {
		for (j = 0; j < 3; j++) {
			row[j] = 0;
			for (k = 0; k < 3; k++)
				row[j] += bcsh_mul(to_yuv[3 * i + k], ccm[3 * k + j], 6);
		}
		for (j = 0; j < 3; j++) {
			out[3 * i + j] = 0;
			for (k = 0; k < 3; k++)
				out[3 * i + j] += bcsh_mul(row[k], to_rgb[3 * k + j], 0);
		}
	}

	/* the user may change it at any moment */
	hue = ACCESS_ONCE(bcsh_hue[vi]);
	if (hue == 60) {
		cosv = CosValue[vi][1];
		sinv = SinValue[vi][1];
	} else {
		cosv = bcsh_hue_line(vi, hue, CosValue[vi], hue > 60);
		sinv = bcsh_hue_line(vi, hue, SinValue[vi], hue > 60);
	}

	for (j = 0; j < 3; j++) {
		s32 us, vs;

		u = out[3 + j];
		v = out[6 + j];
		us = bcsh_mul(sinv, u, 0);
		vs = bcsh_mul(sinv, v, 0);
		if (hue < 60) {
			us = -us;
			vs = -vs;
		}
		out[3 + j] = bcsh_mul(cosv, u, 0) + vs;
		out[6 + j] = bcsh_mul(cosv, v, 0) - us;
	}

	for (i = 0; i < 9; i++)
		out[i] = bcsh_drop_fraction(out[i]);
}

void tiziano_bcsh_Tccm_RGB2YUV(u8 vi, u32 *out, const s32 *ccm)
{
	s32 m[9];

	tiziano_bcsh_Tccm_RGBYUV(vi, m, MMatrix[vi], ccm, MinvMatrix[vi]);
	tiziano_bcsh_para2reg(out, m);
}

void tiziano_bcsh_Toffset_RGBYUV(s32 *out, const s32 *m, const s32 *in)
{
	int i, k;

	for (i = 0; i < 3; i++) {
		out[i] = 0;
		for (k = 0; k < 3; k++)
			out[i] += bcsh_mul(m[3 * i + k], in[k], 6);
	}
	for (i = 0; i < 3; i++)
		out[i] = bcsh_drop_fraction(out[i]);
}

/* offsets are biased by 1024 */
void tiziano_bcsh_Toffset_RGB2YUV(u8 vi, u32 *out, const u32 *rgb)
{
	s32 in[3], yuv[3];
	int i;

	for (i = 0; i < 3; i++)
		in[i] = rgb[i] - 1024;
	tiziano_bcsh_Toffset_RGBYUV(yuv, MMatrix[vi], in);
	for (i = 0; i < 3; i++)
		out[i] = yuv[i] + 1024;
}

/*
 * The line from (x0, y0) to (x1, y1) at x.  It always rises (or, with falling
 * set, always falls to y1), whatever the order of y0 and y1.
 */
u32 tiziano_bcsh_StrenCal(u32 x, u32 x0, u32 x1, u32 y0, u32 y1, int falling)
{
	u32 dx = tiz_absdiff(x1, x0), dy = tiz_absdiff(y1, y0);

	if (falling)
		return (tiz_absdiff(x1, x) * dy + dx * y1) / dx;

	return (tiz_absdiff(x, x0) * dy + dx * y0) / dx;
}

static u32 bcsh_rise(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	return tiziano_bcsh_StrenCal(x, x0, x1, y0, y1, 0);
}

static u32 bcsh_fall(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	return tiziano_bcsh_StrenCal(x, x0, x1, y0, y1, 1);
}

/* the distance p[1]..p[2] of a threshold pair as a slope; an empty one is closed */
static u32 bcsh_slope(u32 *p)
{
	if (p[1] < p[2])
		return 1024 / (p[2] - p[1]);
	p[1] = p[2];

	return 0;
}

static void bcsh_set_contrast(u8 vi, u32 *s, u32 *c)
{
	const u32 *in = tisp_BCSH_au32C[vi];
	u32 ct = bcsh_contrast[vi];
	u32 mid;
	int i;

	if (in[0] == 0 || ct == 128) {
		memcpy(c, in, sizeof(tisp_BCSH_au32C[vi]));
	} else if (ct < 128) {
		mid = in[3] + (tiz_absdiff(in[3], in[4]) >> 1);
		c[0] = in[0];
		c[1] = bcsh_rise(ct, 0, 128, 0, in[1]);
		c[2] = bcsh_fall(ct, 0, 128, 1023, in[2]);
		c[3] = bcsh_fall(ct, 0, 128, mid, in[3]);
		c[4] = bcsh_rise(ct, 0, 128, mid, in[4]);
		for (i = 0; i < 4; i++)
			s[i] = bcsh_rise(ct, 0, 128, 0, s[i]);
	} else {
		mid = in[1] + (tiz_absdiff(in[1], in[2]) >> 1);
		c[0] = in[0];
		c[1] = bcsh_rise(ct, 128, 255, in[1], mid);
		c[2] = bcsh_fall(ct, 128, 255, in[2], mid);
		c[3] = bcsh_fall(ct, 128, 255, in[3], 0);
		c[4] = bcsh_rise(ct, 128, 255, in[4], 1023);
	}

	if (s_bcsh_mjpeg_mode[vi] == 1) {
		c[0] = 1;
		c[1] = s_bcsh_mjpeg_y_range_low[vi] << 2;
		c[2] = (s_bcsh_mjpeg_y_range_high[vi] << 2) + 3;
		c[3] = 0;
		c[4] = 1023;
	}
}

/* from the parameters and the user's settings to register values */
void tiziano_bcsh_TransitParam(u8 vi)
{
	struct tisp_bcsh_regs *r = &tisp_BCSH[vi];
	u32 *s = tisp_BCSH_ai32Svalue[vi];
	u32 *c = tisp_BCSH_ai32C[vi];
	u32 *clip1 = tisp_BCSH_au32clip1[vi];
	u32 bright;
	u32 *thres;
	int i;

	r->clip = tisp_BCSH_au32clip[vi];
	r->clip1 = tisp_BCSH_au32clip1[vi];
	r->clip2 = tisp_BCSH_au32clip2[vi];
	r->offset0 = tisp_BCSH_au32Offset0[vi];
	r->offset1 = tisp_BCSH_au32Offset1[vi];
	tisp_BCSH_au32Offset0[vi][0] = tisp_BCSH_au32OffsetYUVy[vi][0];
	tisp_BCSH_au32Offset0[vi][1] = 1024;
	tisp_BCSH_au32Offset0[vi][2] = 1024;

	/* saturation */
	for (i = 0; i < 4; i++) {
		if (bcsh_saturation[vi] == 128)
			s[i] = tisp_BCSH_au32Svalue[vi][i];
		else if (bcsh_saturation[vi] < 128)
			s[i] = bcsh_rise(bcsh_saturation[vi], 0, 128, 0, tisp_BCSH_au32Svalue[vi][i]);
		else
			s[i] = bcsh_rise(bcsh_saturation[vi], 128, 256, tisp_BCSH_au32Svalue[vi][i], 6144);
	}

	/* brightness; a dark picture gets less saturation as well */
	bright = min_t(int, bcsh_brightness[vi] * tisp_BCSH_u32B[vi] >> 7, 1900);
	if (bcsh_brightness[vi] < 128)
		for (i = 0; i < 4; i++)
			s[i] = bcsh_rise(bcsh_brightness[vi], 0, 128, 0, s[i]);
	tisp_BCSH_au32Offset1[vi][0] = tisp_BCSH_au32OffsetYUVy[vi][1] + tisp_BCSH_u32OffsetRGB2yuv[vi][0] -
				   2048 + bright;
	tisp_BCSH_au32Offset1[vi][1] = tisp_BCSH_u32OffsetRGB2yuv[vi][1];
	tisp_BCSH_au32Offset1[vi][2] = tisp_BCSH_u32OffsetRGB2yuv[vi][2];

	/* contrast: three slopes, from 0 to x low, to x high, to the end */
	bcsh_set_contrast(vi, s, c);
	r->C = c;
	r->Cslope0 = &tisp_BCSH_u32Cslope0[vi];
	r->Cslope1 = &tisp_BCSH_u32Cslope1[vi];
	r->Cslope2 = &tisp_BCSH_u32Cslope2[vi];
	tisp_BCSH_u32Cslope0[vi] = c[1] ? (c[3] << 10) / c[1] : 0;
	if (c[1] < c[2]) {
		tisp_BCSH_u32Cslope1[vi] = (tiz_absdiff(c[3], c[4]) << 10) / (c[2] - c[1]);
	} else {
		c[1] = c[2];
		tisp_BCSH_u32Cslope1[vi] = 0;
	}
	if (c[2] < clip1[1]) {
		tisp_BCSH_u32Cslope2[vi] = (tiz_absdiff(c[4], clip1[1]) << 10) / (clip1[1] - c[2]);
	} else {
		c[2] = clip1[1];
		tisp_BCSH_u32Cslope2[vi] = 0;
	}

	/* saturation over luma */
	thres = tisp_BCSH_au32Sthres_now[vi];
	r->Sthres = thres;
	r->Svalue = s;
	r->Sstep = tisp_BCSH_u32Sstep[vi];
	if (thres[1] < thres[2]) {
		tisp_BCSH_u32Sstep[vi][0] = tiz_absdiff(s[0], s[1]) / (thres[2] - thres[1]);
		tisp_BCSH_u32Sstep[vi][1] = tiz_absdiff(s[2], s[3]) / (thres[2] - thres[1]);
	} else {
		thres[1] = thres[2];
		tisp_BCSH_u32Sstep[vi][0] = 0;
		tisp_BCSH_u32Sstep[vi][1] = 0;
	}

	r->HMatrix = tisp_BCSH_au32HMatrix[vi];
	r->HDP = tisp_BCSH_au32HDP_now[vi];
	r->HDPslope = &tisp_BCSH_u32HDPslope[vi];
	r->HBP = tisp_BCSH_au32HBP_now[vi];
	r->HBPslope = &tisp_BCSH_u32HBPslope[vi];
	r->HLSP = tisp_BCSH_au32HLSP_now[vi];
	r->HLSPslope = &tisp_BCSH_u32HLSPslope[vi];
	tisp_BCSH_u32HDPslope[vi] = bcsh_slope(r->HDP);
	tisp_BCSH_u32HBPslope[vi] = bcsh_slope(r->HBP);
	tisp_BCSH_u32HLSPslope[vi] = bcsh_slope(r->HLSP);
}

/* the value of a list over the exposure */
static u32 bcsh_over_ev(const u32 *x, const u32 *y, u32 ev)
{
	int i;

	if (ev <= x[0])
		return y[0];
	if (ev >= x[8])
		return y[8];
	for (i = 0; ev > x[i + 1]; i++)
		;
	return tiz_line(ev, x[i], x[i + 1], y[i], y[i + 1]);
}

static void bcsh_interpolate_ev(u8 vi, u32 ev)
{
	const u32 *x = tisp_BCSH_au32EvList_now[vi];
	u32 *s = tisp_BCSH_au32Svalue[vi], *c = tisp_BCSH_au32C[vi];

	s[0] = bcsh_over_ev(x, tisp_BCSH_au32SminListS_now[vi], ev);
	s[1] = bcsh_over_ev(x, tisp_BCSH_au32SmaxListS_now[vi], ev);
	s[2] = bcsh_over_ev(x, tisp_BCSH_au32SminListM_now[vi], ev);
	s[3] = bcsh_over_ev(x, tisp_BCSH_au32SmaxListM_now[vi], ev);
	c[1] = bcsh_over_ev(x, tisp_BCSH_au32Cxl[vi], ev);
	c[2] = bcsh_over_ev(x, tisp_BCSH_au32Cxh[vi], ev);
	c[3] = bcsh_over_ev(x, tisp_BCSH_au32Cyl[vi], ev);
	c[4] = bcsh_over_ev(x, tisp_BCSH_au32Cyh[vi], ev);
}

/* brings tisp_BCSH up to date; the registers follow with tisp_bcsh_all_reg_cfg() */
int tiziano_bcsh_update(u8 vi)
{
	bcsh_interpolate_ev(vi, BCSH_ev[vi] >> 10);
	tiziano_bcsh_Tccm_Comp2Orig(vi);
	tiziano_ct_bcsh_interpolation(vi, BCSH_ct[vi]);
	tiziano_bcsh_Tccm_RGB2YUV(vi, tisp_BCSH_au32HMatrix[vi], tisp_BCSH_as32CCMMatrix[vi]);
	tiziano_bcsh_Toffset_RGB2YUV(vi, tisp_BCSH_u32OffsetRGB2yuv[vi], tisp_BCSH_au32OffsetRGB_now[vi]);
	tiziano_bcsh_TransitParam(vi);
	BCSH_real[vi].force = 0;

	return 0;
}

/* ev: exposure value with 10 fraction bits */
int tisp_bcsh_ev_update(u8 vi, u64 val)
{
	u32 ev = val;

	BCSH_ev[vi] = ev;
	ev >>= 10;
	if (BCSH_real[vi].force == 1 || tiz_absdiff(ev, BCSH_real[vi].ev) > BCSH_real[vi].ev_thres) {
		tiziano_bcsh_update(vi);
		BCSH_real[vi].ev = ev;
		BCSH_real[vi].force = 0;
	}

	return 0;
}

int tisp_bcsh_ct_update(u8 vi, u64 val)
{
	u32 ct = val;

	BCSH_ct[vi] = ct;
	if (BCSH_real[vi].force == 1 || tiz_absdiff(ct, BCSH_real[vi].ct) > BCSH_real[vi].ct_thres) {
		tiziano_bcsh_update(vi);
		BCSH_real[vi].ct = ct;
		BCSH_real[vi].force = 0;
	}

	return 0;
}

/* the normal tables, or those for WDR */
static void bcsh_select_tables(u8 vi, int wdr)
{
	tisp_BCSH_au32CCMMatrix_d_now[vi] = wdr ? tisp_BCSH_au32CCMMatrix_d_wdr[vi] : tisp_BCSH_au32CCMMatrix_d[vi];
	tisp_BCSH_au32CCMMatrix_t_now[vi] = wdr ? tisp_BCSH_au32CCMMatrix_t_wdr[vi] : tisp_BCSH_au32CCMMatrix_t[vi];
	tisp_BCSH_au32CCMMatrix_a_now[vi] = wdr ? tisp_BCSH_au32CCMMatrix_a_wdr[vi] : tisp_BCSH_au32CCMMatrix_a[vi];
	tisp_BCSH_au32HDP_now[vi] = wdr ? tisp_BCSH_au32HDP_wdr[vi] : tisp_BCSH_au32HDP[vi];
	tisp_BCSH_au32HBP_now[vi] = wdr ? tisp_BCSH_au32HBP_wdr[vi] : tisp_BCSH_au32HBP[vi];
	tisp_BCSH_au32HLSP_now[vi] = wdr ? tisp_BCSH_au32HLSP_wdr[vi] : tisp_BCSH_au32HLSP[vi];
	tisp_BCSH_au32Sthres_now[vi] = wdr ? tisp_BCSH_au32Sthres_wdr[vi] : tisp_BCSH_au32Sthres[vi];
	tisp_BCSH_au32EvList_now[vi] = wdr ? tisp_BCSH_au32EvList_wdr[vi] : tisp_BCSH_au32EvList[vi];
	tisp_BCSH_au32SminListS_now[vi] = wdr ? tisp_BCSH_au32SminListS_wdr[vi] : tisp_BCSH_au32SminListS[vi];
	tisp_BCSH_au32SmaxListS_now[vi] = wdr ? tisp_BCSH_au32SmaxListS_wdr[vi] : tisp_BCSH_au32SmaxListS[vi];
	tisp_BCSH_au32SminListM_now[vi] = wdr ? tisp_BCSH_au32SminListM_wdr[vi] : tisp_BCSH_au32SminListM[vi];
	tisp_BCSH_au32SmaxListM_now[vi] = wdr ? tisp_BCSH_au32SmaxListM_wdr[vi] : tisp_BCSH_au32SmaxListM[vi];
	tisp_BCSH_au32OffsetRGB_now[vi] = wdr ? tisp_BCSH_au32OffsetRGB_wdr[vi] : tisp_BCSH_au32OffsetRGB[vi];
}

int tisp_bcsh_wdr_en(u8 vi, int en)
{
	bcsh_wdr_en = en;
	bcsh_select_tables(vi, en);
	BCSH_real[vi].force = 1;
	tiziano_bcsh_update(vi);

	return 0;
}

int tiziano_bcsh_params_refresh(u8 vi)
{
	tiz_param_load(&bcsh_module, vi, bcsh_ctrl[vi].manual ? TIZ_LOAD_FIXED : TIZ_LOAD_ALL);

	return 0;
}

int tiziano_bcsh_dn_params_refresh(u8 vi)
{
	tiziano_bcsh_params_refresh(vi);
	BCSH_real[vi].force = 1;
	tiziano_bcsh_update(vi);

	return 0;
}

int tisp_bcsh_init(u8 vi)
{
	bcsh_select_tables(vi, bcsh_wdr_en);
	memset(&bcsh_ctrl[vi], 0, sizeof(bcsh_ctrl[vi]));
	memset(&BCSH_real[vi], 0, sizeof(BCSH_real[vi]));
	BCSH_real[vi].force = 1;
	BCSH_real[vi].ev = BCSH_ev[vi] >> 10;
	BCSH_real[vi].ev_thres = 40;
	BCSH_real[vi].ct = BCSH_ct[vi];
	BCSH_real[vi].ct_thres = 100;
	tiziano_bcsh_params_refresh(vi);
	/* both sensors' */
	memcpy(tisp_BCSH_as32CCMMatrix, tisp_BCSH_as32CCMMatrix_d, sizeof(tisp_BCSH_as32CCMMatrix));
	tiziano_bcsh_update(vi);

	return 0;
}

int tisp_bcsh_set_mjpeg_contrast(u8 vi, u8 mode, u8 low, u8 high)
{
	s_bcsh_mjpeg_mode[vi] = mode;
	s_bcsh_mjpeg_y_range_low[vi] = low;
	s_bcsh_mjpeg_y_range_high[vi] = high;

	return tiziano_bcsh_update(vi);
}

int tisp_bcsh_brightness(u8 vi, u8 val)
{
	bcsh_brightness[vi] = val;
	tiziano_bcsh_update(vi);

	return 0;
}

int tisp_bcsh_contrast(u8 vi, u8 val)
{
	bcsh_contrast[vi] = val;
	tiziano_bcsh_update(vi);

	return 0;
}

int tisp_bcsh_saturation(u8 vi, u8 val)
{
	bcsh_saturation[vi] = val;
	tiziano_bcsh_update(vi);

	return 0;
}

/* 0..255 to the 0..120 of HueIndex, rounded up */
int tisp_bcsh_s_hue(u8 vi, u8 val)
{
	bcsh_hue[vi] = (val * 120 - 1) / 256 + 1;
	tiziano_bcsh_update(vi);
	bcsh_hue_in[vi] = val;

	return 0;
}

int tisp_bcsh_g_brightness(u8 vi)
{
	return bcsh_brightness[vi];
}

int tisp_bcsh_g_contrast(u8 vi)
{
	return bcsh_contrast[vi];
}

int tisp_bcsh_g_saturation(u8 vi)
{
	return bcsh_saturation[vi];
}

int tisp_bcsh_g_hue(u8 vi, u8 *val)
{
	*val = bcsh_hue_in[vi];

	return bcsh_hue_in[vi];
}

void tisp_bcsh_get_attr(u8 vi, struct tisp_matrix_attr *attr)
{
	memcpy(attr, &bcsh_ctrl[vi], sizeof(bcsh_ctrl[vi]));
}

int tisp_bcsh_set_attr(u8 vi, const struct tisp_matrix_attr *attr)
{
	const s32 *m = bcsh_ctrl[vi].matrix;
	const u32 size = sizeof(bcsh_ctrl[vi].matrix);

	memcpy(&bcsh_ctrl[vi], attr, sizeof(bcsh_ctrl[vi]));
	if (bcsh_ctrl[vi].manual == 1) {
		memcpy(tisp_BCSH_au32CCMMatrix_d[vi], m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_t[vi], m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_a[vi], m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_d_wdr[vi], m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_t_wdr[vi], m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_a_wdr[vi], m, size);
		if (!bcsh_ctrl[vi].sat_en) {
			tisp_BCSH_au32Sthres[vi][0] = 0;
			tisp_BCSH_au32Sthres_wdr[vi][0] = 0;
		}
	} else {
		tiz_param_load(&bcsh_module, vi, TIZ_LOAD_MATRIX);
	}
	BCSH_real[vi].force = 1;

	return tiziano_bcsh_update(vi);
}

/* offsets of R, G and B, biased by 1024 */
int tisp_bcsh_s_rgb_coefft(u8 vi, const u16 *offset)
{
	tisp_BCSH_au32OffsetRGB_now[vi][0] = offset[0];
	tisp_BCSH_au32OffsetRGB_now[vi][1] = offset[1];
	tisp_BCSH_au32OffsetRGB_now[vi][2] = offset[2];

	return tiziano_bcsh_update(vi);
}

int tisp_bcsh_g_rgb_coefft(u8 vi, u16 *offset)
{
	offset[0] = tisp_BCSH_au32OffsetRGB_now[vi][0];
	offset[1] = tisp_BCSH_au32OffsetRGB_now[vi][1];
	offset[2] = tisp_BCSH_au32OffsetRGB_now[vi][2];

	return tisp_BCSH_au32OffsetRGB_now[vi][2];
}

int tisp_bcsh_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&bcsh_module, vi, buf, size);
}

int tisp_bcsh_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&bcsh_module, vi, buf);
	BCSH_real[vi].force = 1;

	return tiziano_bcsh_update(vi);
}
