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
 * The matrices are for four lights, by rising colour temperature: a (incandescent),
 * t, d (daylight) and d2.  bcsh_ct_list has the temperatures.
 */
/* tuning parameters */
u32 tisp_BCSH_au32CCMMatrix_d2[9] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
};
u32 tisp_BCSH_au32CCMMatrix_d[9] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
};
u32 tisp_BCSH_au32CCMMatrix_t[9] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
};
u32 tisp_BCSH_au32CCMMatrix_a[9] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
};
u32 bcsh_ccm_en;		/* 0: no matrix */
u32 bcsh_ct_list[4] = { 2700, 3700, 4600, 6200 };
u32 tisp_BCSH_au32HDP[3] = { 0, 24, 88 };
u32 tisp_BCSH_au32HBP[3] = { 0, 800, 864 };
u32 tisp_BCSH_au32HLSP[3] = { 0, 8, 24 };
u32 tisp_BCSH_au32Sthres[3] = { 0, 10, 42 };
u32 tisp_BCSH_au32EvList[9] = { 50, 100, 500, 768, 2000, 3000, 4000, 5000, 7000 };
u32 tisp_BCSH_au32SminListS[9] = { [0 ... 8] = 768 };
u32 tisp_BCSH_au32SmaxListS[9] = { [0 ... 8] = 1280 };
u32 tisp_BCSH_au32SminListM[9] = { [0 ... 8] = 768 };
u32 tisp_BCSH_au32SmaxListM[9] = { [0 ... 8] = 1280 };
u32 tisp_BCSH_au32C[5] = { 0, 16, 836, 8, 844 };
u32 tisp_BCSH_au32Cxl[9] = { [0 ... 8] = 16 };
u32 tisp_BCSH_au32Cxh[9] = { [0 ... 8] = 836 };
u32 tisp_BCSH_au32Cyl[9] = { [0 ... 8] = 8 };
u32 tisp_BCSH_au32Cyh[9] = { [0 ... 8] = 844 };
u32 tisp_BCSH_u32B = 1024;
u32 tisp_BCSH_au32OffsetRGB[3] = { [0 ... 2] = 1024 };
u32 tisp_BCSH_au32OffsetYUVy[2] = { 960, 1088 };
u32 tisp_BCSH_au32clip0[4];
u32 tisp_BCSH_au32clip1[4] = { 0, 876, 64, 956 };
u32 tisp_BCSH_au32CCMMatrix_d_wdr[9] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
};
u32 tisp_BCSH_au32CCMMatrix_t_wdr[9] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
};
u32 tisp_BCSH_au32CCMMatrix_a_wdr[9] = {
	1024, 0, 0,
	0, 1024, 0,
	0, 0, 1024,
};
u32 tisp_BCSH_au32HDP_wdr[3] = { 0, 24, 88 };
u32 tisp_BCSH_au32HBP_wdr[3] = { 0, 800, 864 };
u32 tisp_BCSH_au32HLSP_wdr[3] = { 0, 8, 24 };
u32 tisp_BCSH_au32Sthres_wdr[3] = { 0, 10, 42 };
u32 tisp_BCSH_au32EvList_wdr[9] = { 50, 100, 500, 768, 2000, 3000, 4000, 5000, 7000 };
u32 tisp_BCSH_au32SminListS_wdr[9] = { [0 ... 8] = 768 };
u32 tisp_BCSH_au32SmaxListS_wdr[9] = { [0 ... 8] = 1280 };
u32 tisp_BCSH_au32SminListM_wdr[9] = { [0 ... 8] = 768 };
u32 tisp_BCSH_au32SmaxListM_wdr[9] = { [0 ... 8] = 1280 };
u32 tisp_BCSH_au32OffsetRGB_wdr[3] = { [0 ... 2] = 1024 };
s32 MMatrix[9] = {
	16843, 33030, 6423,
	-9699, -19071, 28770,
	28770, -24117, -4653,
};
s32 MinvMatrix[9] = {
	76290, 0, 104582,
	76290, -25651, -53314,
	76290, 132239, 0,
};
u32 tisp_BCSH_au32clip2[4] = { 64, 940, 64, 956 };

/* the tables in use */
u32 *tisp_BCSH_au32CCMMatrix_d2_now = tisp_BCSH_au32CCMMatrix_d2;
u32 *tisp_BCSH_au32CCMMatrix_d_now = tisp_BCSH_au32CCMMatrix_d;
u32 *tisp_BCSH_au32CCMMatrix_t_now = tisp_BCSH_au32CCMMatrix_t;
u32 *tisp_BCSH_au32CCMMatrix_a_now = tisp_BCSH_au32CCMMatrix_a;
u32 *tisp_BCSH_au32HDP_now = tisp_BCSH_au32HDP;
u32 *tisp_BCSH_au32HBP_now = tisp_BCSH_au32HBP;
u32 *tisp_BCSH_au32HLSP_now = tisp_BCSH_au32HLSP;
u32 *tisp_BCSH_au32Sthres_now = tisp_BCSH_au32Sthres;
u32 *tisp_BCSH_au32EvList_now = tisp_BCSH_au32EvList;
u32 *tisp_BCSH_au32SminListS_now = tisp_BCSH_au32SminListS;
u32 *tisp_BCSH_au32SmaxListS_now = tisp_BCSH_au32SmaxListS;
u32 *tisp_BCSH_au32SminListM_now = tisp_BCSH_au32SminListM;
u32 *tisp_BCSH_au32SmaxListM_now = tisp_BCSH_au32SmaxListM;
u32 *tisp_BCSH_au32OffsetRGB_now = tisp_BCSH_au32OffsetRGB;

u32 tisp_BCSH_au32clip[4] = { 0, 1023, 0, 1023 };

/* cosine and sine of the hue angle at three settings, 16 fraction bits */
u32 HueIndex[3] = { 0, 60, 120 };
u32 CosValue[3] = { 32768, 65536, 32768 };
u32 SinValue[3] = { 56756, 0, 56756 };
u8 bcsh_hue = 60;		/* 60: no rotation */

/* working values, partly derived from the parameters */
u32 tisp_BCSH_au32HMatrix[9] = {
	1025, 15876, 16115,
	16382, 2309, 351,
	16382, 753, 2715,
};
u32 tisp_BCSH_au32Svalue[4] = { 768, 1280, 768, 1280 };
u32 tisp_BCSH_u32OffsetRGB2yuv[3] = { [0 ... 2] = 1024 };
u32 tisp_BCSH_au32Offset0[3] = { [0 ... 2] = 1024 };
u32 tisp_BCSH_au32Offset1[3] = { [0 ... 2] = 1024 };
s32 tisp_BCSH_as32CCMMatrix_d2[9], tisp_BCSH_as32CCMMatrix_d[9];
s32 tisp_BCSH_as32CCMMatrix_t[9], tisp_BCSH_as32CCMMatrix_a[9];
s32 tisp_BCSH_as32CCMMatrix[9];
u32 tisp_BCSH_u32HDPslope, tisp_BCSH_u32HBPslope, tisp_BCSH_u32HLSPslope;
u32 tisp_BCSH_u32Cslope0, tisp_BCSH_u32Cslope1, tisp_BCSH_u32Cslope2;
u32 tisp_BCSH_u32Sstep[2];
struct tisp_bcsh_regs tisp_BCSH;

/* the user's settings: 128 is neutral, 0 and 255 are the ends */
static u8 bcsh_brightness = 128;
static u8 bcsh_contrast = 128;
static u8 bcsh_saturation = 128;
static u8 bcsh_hue_in = 128;

/* luma range for JPEG channels, in place of the contrast curve */
static u8 s_bcsh_mjpeg_mode;
static u8 s_bcsh_mjpeg_y_range_low;
static u8 s_bcsh_mjpeg_y_range_high = 255;

const u16 bcsh_fixed_delta_ct = CT_DELTA;
/* the place in bcsh_ct_list, see ct_list_part(): now and last */
int bcsh_ct_part_now;
int bcsh_ct_part_old = 255;
u32 bcsh_ct_value = 5000;		/* not used */

static u32 BCSH_ct = 6000;
static u32 BCSH_ev = 400 << 10;

static struct {
	u32 force;		/* recompute all, whatever changed */
	u32 ev;
	u32 ev_thres;		/* smaller changes don't count */
	u32 ct;
	u32 ct_thres;
} BCSH_real;

static struct tisp_matrix_attr bcsh_ctrl;

/* Svalue and C with the user's settings applied */
static u32 tisp_BCSH_ai32Svalue[4];
static u32 tisp_BCSH_ai32C[5];

static const struct tiz_param bcsh_param[] = {
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_d2),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_d),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_t),
	TIZ_PARAM_MATRIX(tisp_BCSH_au32CCMMatrix_a),
	TIZ_PARAM(bcsh_ccm_en),
	TIZ_PARAM(bcsh_ct_list),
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
	.offset = offsetof(struct tisp_tparams, cur.bcsh_ccmmatrix_d2),
	.param = bcsh_param,
	.param_num = ARRAY_SIZE(bcsh_param),
};

/*
 * The HLSP field for the case that the low or the high exposure end of clip0
 * says so: { low on, ev index, high on, ev index }.  The two values fade out
 * towards the exposure at the index.
 */
static u32 bcsh_hlsp_value(const u32 *hlsp)
{
	u8 low_on = tisp_BCSH_au32clip0[0], low = tisp_BCSH_au32clip0[1];
	u8 high_on = tisp_BCSH_au32clip0[2], high = tisp_BCSH_au32clip0[3];
	const u32 *ev_list = tisp_BCSH_au32EvList_now;
	const u32 *p = tisp_BCSH_au32HLSP_now;
	u32 ev = BCSH_ev >> 10;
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

int tisp_bcsh_sort_ct_list(u32 *list)
{
	return ct_list_sort(list);
}

int tiziano_bcsh_lut_parameter(struct tisp_bcsh_regs r)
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
		bcsh_hlsp_value(r.HLSP),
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

/* the register fields, one register per line, the upper half first */
void tiziano_bcsh_dump2(struct tisp_bcsh_regs r)
{
	const struct {
		u32 high;
		u32 low;
	} field[] = {
		{ r.clip[0], r.clip[1] },
		{ r.clip1[0], r.clip1[1] },
		{ r.clip2[0], r.clip2[1] },
		{ r.clip[2], r.clip[3] },
		{ r.clip1[2], r.clip1[3] },
		{ r.clip2[2], r.clip2[3] },
		{ r.offset1[0], r.offset0[0] },
		{ r.offset1[1], r.offset0[1] },
		{ r.offset1[2], r.offset0[2] },
	}, field2[] = {
		{ *r.HDPslope, r.HDP[0] },
		{ r.HDP[2], r.HDP[1] },
		{ *r.HBPslope, r.HBP[0] },
		{ r.HBP[2], r.HBP[1] },
		{ *r.HLSPslope, r.HLSP[0] },
		{ r.HLSP[2], r.HLSP[1] },
		{ *r.Cslope0, r.C[0] },
		{ *r.Cslope2, *r.Cslope1 },
		{ r.C[2], r.C[1] },
		{ r.C[4], r.C[3] },
	};
	const u32 *h = r.HMatrix;
	int i;

	isp_printf(2, "-----BCSH regs dump-----\n");
	for (i = 0; i < ARRAY_SIZE(field); i++)
		isp_printf(2, i ? "%d:   %d:\n" : "%d:  %d:\n", field[i].high, field[i].low);
	isp_printf(2, "%d:   %d:\n", h[1], h[0]);
	isp_printf(2, "%d:\n", h[2]);
	isp_printf(2, "%d:   %d:\n", h[4], h[3]);
	isp_printf(2, "%d\n", h[5]);
	isp_printf(2, "%d:   %d:\n", h[7], h[6]);
	isp_printf(2, "%d\n", h[8]);
	for (i = 0; i < ARRAY_SIZE(field2); i++)
		isp_printf(2, "%d:   %d:\n", field2[i].high, field2[i].low);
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

void tiziano_bcsh_Tccm_Comp2Orig(void)
{
	tiziano_bcsh_reg2para(tisp_BCSH_as32CCMMatrix_d2, tisp_BCSH_au32CCMMatrix_d2_now);
	tiziano_bcsh_reg2para(tisp_BCSH_as32CCMMatrix_d, tisp_BCSH_au32CCMMatrix_d_now);
	tiziano_bcsh_reg2para(tisp_BCSH_as32CCMMatrix_t, tisp_BCSH_au32CCMMatrix_t_now);
	tiziano_bcsh_reg2para(tisp_BCSH_as32CCMMatrix_a, tisp_BCSH_au32CCMMatrix_a_now);
}

/* the matrix for colour temperature ct */
void tiziano_ct_bcsh_interpolation(u32 ct)
{
	static s32 *const light[4] = {
		tisp_BCSH_as32CCMMatrix_a, tisp_BCSH_as32CCMMatrix_t,
		tisp_BCSH_as32CCMMatrix_d, tisp_BCSH_as32CCMMatrix_d2,
	};
	const u32 *list = bcsh_ct_list;
	u32 from, to;
	int i;

	bcsh_ct_part_now = ct_list_part(ct, list, 4, bcsh_ct_part_now);

	/* no change within the range of one light */
	if (!BCSH_real.force && bcsh_ct_part_now == bcsh_ct_part_old &&
	    !(bcsh_ct_part_now & 1))
		return;
	bcsh_ct_part_old = bcsh_ct_part_now;

	i = bcsh_ct_part_now / 2;
	if (bcsh_ct_part_now & 1) {
		from = list[i] + CT_DELTA;
		to = list[i + 1] - CT_DELTA;
		tiz_matrix_blend(tisp_BCSH_as32CCMMatrix, light[i], light[i + 1],
				 tiz_absdiff(ct, from), tiz_absdiff(to, from));
	} else {
		memcpy(tisp_BCSH_as32CCMMatrix, light[i], sizeof(tisp_BCSH_as32CCMMatrix));
	}

	if (!bcsh_ccm_en) {
		memset(tisp_BCSH_as32CCMMatrix, 0, sizeof(tisp_BCSH_as32CCMMatrix));
		for (i = 0; i < 9; i += 4)
			tisp_BCSH_as32CCMMatrix[i] = 1024;
	}
	memcpy(bcsh_ctrl.matrix, tisp_BCSH_as32CCMMatrix, sizeof(bcsh_ctrl.matrix));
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
static u32 bcsh_hue_line(u32 hue, const u32 *y, int i)
{
	return tiz_line(hue, HueIndex[i], HueIndex[i + 1], y[i], y[i + 1]);
}

/*
 * out = to_yuv * ccm * to_rgb, with the chroma rows turned by the hue angle.
 * ccm has 10 fraction bits, the other two 16.
 */
void tiziano_bcsh_Tccm_RGBYUV(s32 *out, const s32 *to_yuv, const s32 *ccm, const s32 *to_rgb)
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
	hue = ACCESS_ONCE(bcsh_hue);
	if (hue == 60) {
		cosv = CosValue[1];
		sinv = SinValue[1];
	} else {
		cosv = bcsh_hue_line(hue, CosValue, hue > 60);
		sinv = bcsh_hue_line(hue, SinValue, hue > 60);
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

void tiziano_bcsh_Tccm_RGB2YUV(u32 *out, const s32 *ccm)
{
	s32 m[9];

	tiziano_bcsh_Tccm_RGBYUV(m, MMatrix, ccm, MinvMatrix);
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
void tiziano_bcsh_Toffset_RGB2YUV(u32 *out, const u32 *rgb)
{
	s32 in[3], yuv[3];
	int i;

	for (i = 0; i < 3; i++)
		in[i] = rgb[i] - 1024;
	tiziano_bcsh_Toffset_RGBYUV(yuv, MMatrix, in);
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

static void bcsh_set_contrast(u32 *s, u32 *c)
{
	const u32 *in = tisp_BCSH_au32C;
	u32 ct = bcsh_contrast;
	u32 mid;
	int i;

	if (in[0] == 0 || ct == 128) {
		memcpy(c, in, sizeof(tisp_BCSH_au32C));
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

	if (s_bcsh_mjpeg_mode == 1) {
		c[0] = 1;
		c[1] = s_bcsh_mjpeg_y_range_low << 2;
		c[2] = (s_bcsh_mjpeg_y_range_high << 2) + 3;
		c[3] = 0;
		c[4] = 1023;
	}
}

/* from the parameters and the user's settings to register values */
void tiziano_bcsh_TransitParam(void)
{
	struct tisp_bcsh_regs *r = &tisp_BCSH;
	u32 *s = tisp_BCSH_ai32Svalue;
	u32 *c = tisp_BCSH_ai32C;
	u32 *clip1 = tisp_BCSH_au32clip1;
	u32 bright;
	u32 *thres;
	int i;

	r->clip = tisp_BCSH_au32clip;
	r->clip1 = tisp_BCSH_au32clip1;
	r->clip2 = tisp_BCSH_au32clip2;
	r->offset0 = tisp_BCSH_au32Offset0;
	r->offset1 = tisp_BCSH_au32Offset1;
	tisp_BCSH_au32Offset0[0] = tisp_BCSH_au32OffsetYUVy[0];
	tisp_BCSH_au32Offset0[1] = 1024;
	tisp_BCSH_au32Offset0[2] = 1024;

	/* saturation */
	for (i = 0; i < 4; i++) {
		if (bcsh_saturation == 128)
			s[i] = tisp_BCSH_au32Svalue[i];
		else if (bcsh_saturation < 128)
			s[i] = bcsh_rise(bcsh_saturation, 0, 128, 0, tisp_BCSH_au32Svalue[i]);
		else
			s[i] = bcsh_rise(bcsh_saturation, 128, 256, tisp_BCSH_au32Svalue[i], 6144);
	}

	/* brightness; a dark picture gets less saturation as well */
	bright = min_t(int, bcsh_brightness * tisp_BCSH_u32B >> 7, 1900);
	if (bcsh_brightness < 128)
		for (i = 0; i < 4; i++)
			s[i] = bcsh_rise(bcsh_brightness, 0, 128, 0, s[i]);
	tisp_BCSH_au32Offset1[0] = tisp_BCSH_au32OffsetYUVy[1] + tisp_BCSH_u32OffsetRGB2yuv[0] -
				   2048 + bright;
	tisp_BCSH_au32Offset1[1] = tisp_BCSH_u32OffsetRGB2yuv[1];
	tisp_BCSH_au32Offset1[2] = tisp_BCSH_u32OffsetRGB2yuv[2];

	/* contrast: three slopes, from 0 to x low, to x high, to the end */
	bcsh_set_contrast(s, c);
	r->C = c;
	r->Cslope0 = &tisp_BCSH_u32Cslope0;
	r->Cslope1 = &tisp_BCSH_u32Cslope1;
	r->Cslope2 = &tisp_BCSH_u32Cslope2;
	tisp_BCSH_u32Cslope0 = c[1] ? (c[3] << 10) / c[1] : 0;
	if (c[1] < c[2]) {
		tisp_BCSH_u32Cslope1 = (tiz_absdiff(c[3], c[4]) << 10) / (c[2] - c[1]);
	} else {
		c[1] = c[2];
		tisp_BCSH_u32Cslope1 = 0;
	}
	if (c[2] < clip1[1]) {
		tisp_BCSH_u32Cslope2 = (tiz_absdiff(c[4], clip1[1]) << 10) / (clip1[1] - c[2]);
	} else {
		c[2] = clip1[1];
		tisp_BCSH_u32Cslope2 = 0;
	}

	/* saturation over luma */
	thres = tisp_BCSH_au32Sthres_now;
	r->Sthres = thres;
	r->Svalue = s;
	r->Sstep = tisp_BCSH_u32Sstep;
	if (thres[1] < thres[2]) {
		tisp_BCSH_u32Sstep[0] = tiz_absdiff(s[0], s[1]) / (thres[2] - thres[1]);
		tisp_BCSH_u32Sstep[1] = tiz_absdiff(s[2], s[3]) / (thres[2] - thres[1]);
	} else {
		thres[1] = thres[2];
		tisp_BCSH_u32Sstep[0] = 0;
		tisp_BCSH_u32Sstep[1] = 0;
	}

	r->HMatrix = tisp_BCSH_au32HMatrix;
	r->HDP = tisp_BCSH_au32HDP_now;
	r->HDPslope = &tisp_BCSH_u32HDPslope;
	r->HBP = tisp_BCSH_au32HBP_now;
	r->HBPslope = &tisp_BCSH_u32HBPslope;
	r->HLSP = tisp_BCSH_au32HLSP_now;
	r->HLSPslope = &tisp_BCSH_u32HLSPslope;
	tisp_BCSH_u32HDPslope = bcsh_slope(r->HDP);
	tisp_BCSH_u32HBPslope = bcsh_slope(r->HBP);
	tisp_BCSH_u32HLSPslope = bcsh_slope(r->HLSP);
}

/* the lists over the exposure, and the values that they give */
static void bcsh_interpolate_ev(u32 ev)
{
	const struct {
		const u32 *list;
		u32 *out;
	} tab[] = {
		{ tisp_BCSH_au32SminListS_now, &tisp_BCSH_au32Svalue[0] },
		{ tisp_BCSH_au32SmaxListS_now, &tisp_BCSH_au32Svalue[1] },
		{ tisp_BCSH_au32SminListM_now, &tisp_BCSH_au32Svalue[2] },
		{ tisp_BCSH_au32SmaxListM_now, &tisp_BCSH_au32Svalue[3] },
		{ tisp_BCSH_au32Cxl, &tisp_BCSH_au32C[1] },
		{ tisp_BCSH_au32Cxh, &tisp_BCSH_au32C[2] },
		{ tisp_BCSH_au32Cyl, &tisp_BCSH_au32C[3] },
		{ tisp_BCSH_au32Cyh, &tisp_BCSH_au32C[4] },
	};
	const u32 *x = tisp_BCSH_au32EvList_now;
	const u32 *y;
	int i, j;

	if (ev > x[0] && ev < x[8]) {
		for (i = 0; ev > x[i + 1]; i++)
			;
		for (j = 0; j < ARRAY_SIZE(tab); j++) {
			y = tab[j].list;
			*tab[j].out = tiz_line(ev, x[i], x[i + 1], y[i], y[i + 1]);
		}
	} else {
		i = ev > x[0] ? 8 : 0;
		for (j = 0; j < ARRAY_SIZE(tab); j++)
			*tab[j].out = tab[j].list[i];
	}
}

int tiziano_bcsh_update(void)
{
	bcsh_interpolate_ev(BCSH_ev >> 10);
	tiziano_bcsh_Tccm_Comp2Orig();
	tiziano_ct_bcsh_interpolation(BCSH_ct);
	tiziano_bcsh_Tccm_RGB2YUV(tisp_BCSH_au32HMatrix, tisp_BCSH_as32CCMMatrix);
	tiziano_bcsh_Toffset_RGB2YUV(tisp_BCSH_u32OffsetRGB2yuv, tisp_BCSH_au32OffsetRGB_now);
	tiziano_bcsh_TransitParam();
	tiziano_bcsh_lut_parameter(tisp_BCSH);
	BCSH_real.force = 0;

	return 0;
}

/* ev: exposure value with 10 fraction bits */
int tisp_bcsh_ev_update(u32 ev)
{
	BCSH_ev = ev;
	ev >>= 10;
	if (BCSH_real.force == 1 || tiz_absdiff(ev, BCSH_real.ev) > BCSH_real.ev_thres) {
		tiziano_bcsh_update();
		BCSH_real.ev = ev;
		BCSH_real.force = 0;
	}

	return 0;
}

int tisp_bcsh_ct_update(u32 ct)
{
	BCSH_ct = ct;
	if (BCSH_real.force == 1 || tiz_absdiff(ct, BCSH_real.ct) > BCSH_real.ct_thres) {
		tiziano_bcsh_update();
		BCSH_real.ct = ct;
		BCSH_real.force = 0;
	}

	return 0;
}

/* there is no WDR mode */
int tisp_bcsh_wdr_en(int en)
{
	return 0;
}

int tiziano_bcsh_params_refresh(void)
{
	tiz_param_load(&bcsh_module, bcsh_ctrl.manual ? TIZ_LOAD_FIXED : TIZ_LOAD_ALL);
	tisp_bcsh_sort_ct_list(bcsh_ct_list);

	return 0;
}

int tiziano_bcsh_dn_params_refresh(void)
{
	tiziano_bcsh_params_refresh();
	BCSH_real.force = 1;
	tiziano_bcsh_update();

	return 0;
}

int tiziano_bcsh_init(void)
{
	tisp_BCSH_au32CCMMatrix_d2_now = tisp_BCSH_au32CCMMatrix_d2;
	tisp_BCSH_au32CCMMatrix_d_now = tisp_BCSH_au32CCMMatrix_d;
	tisp_BCSH_au32CCMMatrix_t_now = tisp_BCSH_au32CCMMatrix_t;
	tisp_BCSH_au32CCMMatrix_a_now = tisp_BCSH_au32CCMMatrix_a;
	tisp_BCSH_au32HDP_now = tisp_BCSH_au32HDP;
	tisp_BCSH_au32HBP_now = tisp_BCSH_au32HBP;
	tisp_BCSH_au32HLSP_now = tisp_BCSH_au32HLSP;
	tisp_BCSH_au32Sthres_now = tisp_BCSH_au32Sthres;
	tisp_BCSH_au32EvList_now = tisp_BCSH_au32EvList;
	tisp_BCSH_au32SminListS_now = tisp_BCSH_au32SminListS;
	tisp_BCSH_au32SmaxListS_now = tisp_BCSH_au32SmaxListS;
	tisp_BCSH_au32SminListM_now = tisp_BCSH_au32SminListM;
	tisp_BCSH_au32SmaxListM_now = tisp_BCSH_au32SmaxListM;
	tisp_BCSH_au32OffsetRGB_now = tisp_BCSH_au32OffsetRGB;
	memset(&bcsh_ctrl, 0, sizeof(bcsh_ctrl));
	memset(&BCSH_real, 0, sizeof(BCSH_real));
	BCSH_real.force = 1;
	BCSH_real.ev = BCSH_ev >> 10;
	BCSH_real.ev_thres = 40;
	BCSH_real.ct = BCSH_ct;
	BCSH_real.ct_thres = 32;
	tiziano_bcsh_params_refresh();
	memcpy(tisp_BCSH_as32CCMMatrix, tisp_BCSH_as32CCMMatrix_d, sizeof(tisp_BCSH_as32CCMMatrix));
	tiziano_bcsh_update();

	return 0;
}

int tisp_bcsh_set_mjpeg_contrast(int dev, u8 mode, u8 low, u8 high)
{
	s_bcsh_mjpeg_mode = mode;
	s_bcsh_mjpeg_y_range_low = low;
	s_bcsh_mjpeg_y_range_high = high;

	return tiziano_bcsh_update();
}

int tisp_bcsh_brightness(int dev, u8 val)
{
	bcsh_brightness = val;
	tiziano_bcsh_update();

	return 0;
}

int tisp_bcsh_contrast(int dev, u8 val)
{
	bcsh_contrast = val;
	tiziano_bcsh_update();

	return 0;
}

int tisp_bcsh_saturation(int dev, u8 val)
{
	bcsh_saturation = val;
	tiziano_bcsh_update();

	return 0;
}

/* 0..255 to the 0..120 of HueIndex, rounded up */
int tisp_bcsh_s_hue(int dev, u8 val)
{
	bcsh_hue = (val * 120 - 1) / 256 + 1;
	tiziano_bcsh_update();
	bcsh_hue_in = val;

	return 0;
}

int tisp_bcsh_g_brightness(int dev)
{
	return bcsh_brightness;
}

int tisp_bcsh_g_contrast(int dev)
{
	return bcsh_contrast;
}

int tisp_bcsh_g_saturation(int dev)
{
	return bcsh_saturation;
}

int tisp_bcsh_g_hue(int dev, u8 *val)
{
	*val = bcsh_hue_in;

	return bcsh_hue_in;
}

void tisp_bcsh_get_attr(int dev, struct tisp_matrix_attr *attr)
{
	memcpy(attr, &bcsh_ctrl, sizeof(bcsh_ctrl));
}

int tisp_bcsh_set_attr(int dev, const struct tisp_matrix_attr *attr)
{
	const s32 *m = bcsh_ctrl.matrix;
	const u32 size = sizeof(bcsh_ctrl.matrix);

	memcpy(&bcsh_ctrl, attr, sizeof(bcsh_ctrl));
	if (bcsh_ctrl.manual == 1) {
		memcpy(tisp_BCSH_au32CCMMatrix_d2, m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_d, m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_t, m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_a, m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_d_wdr, m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_t_wdr, m, size);
		memcpy(tisp_BCSH_au32CCMMatrix_a_wdr, m, size);
		if (!bcsh_ctrl.sat_en) {
			tisp_BCSH_au32Sthres[0] = 0;
			tisp_BCSH_au32Sthres_wdr[0] = 0;
		}
	} else {
		tiz_param_load(&bcsh_module, TIZ_LOAD_MATRIX);
	}
	BCSH_real.force = 1;

	return tiziano_bcsh_update();
}

/* offsets of R, G and B, biased by 1024 */
int tisp_bcsh_s_rgb_coefft(int dev, const u16 *offset)
{
	tisp_BCSH_au32OffsetRGB_now[0] = offset[0];
	tisp_BCSH_au32OffsetRGB_now[1] = offset[1];
	tisp_BCSH_au32OffsetRGB_now[2] = offset[2];

	return tiziano_bcsh_update();
}

int tisp_bcsh_g_rgb_coefft(int dev, u16 *offset)
{
	offset[0] = tisp_BCSH_au32OffsetRGB_now[0];
	offset[1] = tisp_BCSH_au32OffsetRGB_now[1];
	offset[2] = tisp_BCSH_au32OffsetRGB_now[2];

	return tisp_BCSH_au32OffsetRGB_now[2];
}

int tisp_bcsh_param_array_get(int dev, void *buf, int *size)
{
	return tiz_param_get(&bcsh_module, buf, size);
}

int tisp_bcsh_param_array_set(int dev, void *buf)
{
	tiz_param_set(&bcsh_module, buf);
	tisp_bcsh_sort_ct_list(bcsh_ct_list);
	BCSH_real.force = 1;

	return tiziano_bcsh_update();
}
