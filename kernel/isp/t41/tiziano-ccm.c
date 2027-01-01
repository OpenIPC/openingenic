/*
 * Colour correction (ccm): the matrix from the sensor's colours to the display's,
 * by the colour temperature, with a saturation by the exposure.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define CCM_TRIG	0xb000
#define CCM_MATRIX	0xb004	/* two elements each, 14 bits with sign */
#define CCM_DP_THRES	0xb018	/* less correction in dark parts */
#define CCM_DP_SLOPE	0xb01c
#define CCM_DP_LEVEL	0xb020
#define CCM_REG_LAST	0xb020
#define CCM_VERSION	0x324

#define CCM_ELEMENTS	9
#define CCM_EV_POINTS	9
#define CCM_LIGHTS	4	/* by rising colour temperature */
#define CCM_MAX		0x1fff
#define CCM_MIN		(-0x2000)

/* The tuning parameters. Matrices have 10 fraction bits. */
struct ccm_tuning {
	/* light i's matrix holds from ct_list[2 * i - 1] to ct_list[2 * i] */
	u16 ct_list[2 * (CCM_LIGHTS - 1)];
	u16 dp_level[2];
	u8 dp_enable;
	u8 dp_high;
	u8 dp_low;
	u8 dp_slope;			/* computed */
	u32 ev_list[CCM_EV_POINTS];
	u16 sat_list[CCM_EV_POINTS];	/* 256: as it is */
	s16 matrix[CCM_LIGHTS][CCM_ELEMENTS];
	u16 reserved;
};

struct ccm_info {
	struct ccm_tuning *tuning;
	struct csc_info csc;
	struct ccm_attr attr;		/* the user's */
	u32 ev;
	u32 sat;
	int ct;
	u32 ct_thres;			/* smaller changes don't count */
	u32 ev_thres;
	s16 matrix[CCM_ELEMENTS];	/* for the colour temperature */
	s16 matrix_sat[CCM_ELEMENTS];	/* with the saturation: for the hardware */
	u8 manual;			/* attr.matrix is used */
	s8 part;			/* the place in ct_list */
};

/* what the interpolations found */
enum ccm_change {
	CCM_CHANGED,
	CCM_SAME,
	CCM_NOT_USED,
};

static struct ccm_info *ccm_info[COLOUR_DEV_NUM];

int tisp_ccm_pm_get_regsize(int dev, u32 *num)
{
	*num += (CCM_REG_LAST - CCM_MATRIX) / 4 + 1;

	return 0;
}

int tisp_ccm_pm_resume(int dev)
{
	system_reg_write(CCM_TRIG, 1);

	return 0;
}

int tisp_ccm_pm_suspend(int dev, u32 **buf)
{
	colour_pm_save(buf, CCM_MATRIX, CCM_REG_LAST);

	return 0;
}

/* a * b without some of the fraction bits, rounded; the product has 32 bits */
static int ccm_mul(int a, int b, int bits)
{
	return tisp_round_int64(a * b, bits);
}

static s16 ccm_clamp(int v)
{
	if (v > CCM_MAX)
		return CCM_MAX;

	return v < CCM_MIN ? CCM_MIN : v;
}

/*
 * matrix_sat = matrix * S, where S keeps the luma: a row of it has the weights of
 * R, G and B in the luma, times 1 - saturation, and the saturation is on its
 * diagonal.
 */
void tisp_ccm_matrix_trans_by_sat(int dev)
{
	/* the weights and what they lack to 1, 16 fraction bits, by csc version / 2 */
	static const struct {
		int weight[3];
		int rest[3];
	} luma[] = {
		{ { 19595, 38470, 7471 }, { 45941, 27066, 58065 } },
		{ { 13933, 46871, 4732 }, { 51603, 18665, 60804 } },
		{ { 17216, 44434, 3886 }, { 48320, 21103, 61650 } },
	};
	struct ccm_info *info = ccm_info[dev];
	int weight[3], rest[3], s[3][3], mixed[CCM_ELEMENTS] = { 0 };
	int row, col, i;

	if (info->manual == 1 && !info->attr.sat_en) {
		memcpy(info->matrix_sat, info->matrix, sizeof(info->matrix_sat));
		return;
	}

	for (i = 0; i < 3; i++) {
		if (info->csc.version < CSC_VERSION_USER) {
			weight[i] = luma[info->csc.version / 2].weight[i];
			rest[i] = luma[info->csc.version / 2].rest[i];
		} else {
			/* the sum of the other two */
			weight[i] = info->csc.rgb2yuv.coef[i];
			rest[i] = info->csc.rgb2yuv.coef[(i + 1) % 3] +
				  info->csc.rgb2yuv.coef[(i + 2) % 3];
		}
	}

	for (row = 0; row < 3; row++)
		for (col = 0; col < 3; col++)
			s[row][col] = row == col ?
				weight[col] + ccm_mul(rest[col], info->sat, 8) :
				weight[col] - ccm_mul(weight[col], info->sat, 8);

	for (row = 0; row < 3; row++)
		for (col = 0; col < 3; col++)
			for (i = 0; i < 3; i++)
				mixed[row * 3 + col] +=
					ccm_mul(info->matrix[row * 3 + i], s[i][col], 10);

	for (i = 0; i < CCM_ELEMENTS; i++)
		info->matrix_sat[i] = ccm_clamp(tisp_round_int64(mixed[i], 6));
}

/* the saturation for an exposure */
int tisp_ccm_interp_by_ev(int dev, u64 ev, u8 force)
{
	struct ccm_info *info = ccm_info[dev];
	const struct ccm_tuning *t = info->tuning;
	u32 diff = ev > info->ev ? ev - info->ev : info->ev - ev;
	u32 sat, dx, d;
	int i;

	if (diff < info->ev_thres && !force)
		return CCM_SAME;
	info->ev = ev;

	for (i = 0; i < CCM_EV_POINTS; i++)
		if (ev < t->ev_list[i])
			break;
	if (i == 0) {
		sat = t->sat_list[0];
	} else if (i == CCM_EV_POINTS) {
		sat = t->sat_list[CCM_EV_POINTS - 1];
	} else {
		dx = t->ev_list[i] - t->ev_list[i - 1];
		if (!dx)
			return CCM_NOT_USED;
		d = info->ev - t->ev_list[i - 1];
		sat = (u16)((t->sat_list[i] * d + t->sat_list[i - 1] * (dx - d) + dx / 2) / dx);
	}

	if (sat == info->sat && !force)
		return CCM_SAME;
	info->sat = sat;

	return CCM_CHANGED;
}

/*
 * The colour temperature's place in the list: 0, 2, 4 and 6 are where a light's
 * own matrix holds, 1, 3 and 5 between two lights.
 */
static int ccm_part(int ct, const u16 *list)
{
	int part;

	for (part = 0; part < 2 * (CCM_LIGHTS - 1); part += 2) {
		if (ct <= list[part])
			return part;
		if (ct < list[part + 1])
			return part + 1;
	}

	return part;
}

/* the matrix for a colour temperature, or the user's */
int tisp_ccm_interp_by_ct(int dev, int ct, int force)
{
	struct ccm_info *info = ccm_info[dev];
	const struct ccm_tuning *t = info->tuning;
	const s16 *from, *to;
	int part, dx, d, v, i;

	if (info->manual == 1) {
		for (i = 0; i < CCM_ELEMENTS; i++) {
			s16 m = tisp_round_int64(info->attr.matrix[i], 6);

			info->matrix[i] = ccm_clamp(m);
		}
		return CCM_NOT_USED;
	}

	part = ccm_part(ct, t->ct_list);
	if (!force) {
		if (info->part == part && !(part & 1))
			return CCM_SAME;
		if ((u32)abs(ct - info->ct) <= info->ct_thres)
			return CCM_SAME;
	}
	info->ct = ct;
	info->part = part;

	if (!(part & 1)) {
		memcpy(info->matrix, t->matrix[part / 2], sizeof(info->matrix));
		return CCM_CHANGED;
	}

	from = t->matrix[part / 2];
	to = t->matrix[part / 2 + 1];
	dx = t->ct_list[part] - t->ct_list[part - 1];
	d = ct - t->ct_list[part - 1];
	if (dx <= 0)
		return CCM_CHANGED;
	for (i = 0; i < CCM_ELEMENTS; i++) {
		v = to[i] * d + from[i] * (dx - d);
		v += v > 0 ? dx >> 1 : -(dx >> 1);
		info->matrix[i] = ccm_clamp(v / dx);
	}

	return CCM_CHANGED;
}

int tisp_ccm_write_reg(int dev)
{
	const struct ccm_info *info = ccm_info[dev];
	struct ccm_tuning *t = info->tuning;
	const s16 *m = info->matrix_sat;
	int high = t->dp_high, low = t->dp_low, slope = 0;
	int i;

	if (low != high)
		slope = ((abs(high - low) >> 1) + 32) / abs(high - low);
	t->dp_slope = slope;

	for (i = 0; i < CCM_ELEMENTS - 1; i += 2)
		system_reg_write(CCM_MATRIX + i * 2, (m[i + 1] & 0x3fff) << 16 | (m[i] & 0x3fff));
	system_reg_write(CCM_MATRIX + i * 2, m[i] & 0x3fff);
	system_reg_write(CCM_DP_THRES, (t->dp_enable & 1) << 12 | high << 16 | low);
	system_reg_write(CCM_DP_SLOPE, slope & 0x1f);
	system_reg_write(CCM_DP_LEVEL, (t->dp_level[1] & 0x1fff) << 16 | (t->dp_level[0] & 0x1ff));
	system_reg_write(CCM_TRIG, 1);

	return 0;
}

/* ev: exposure value with 10 fraction bits */
int tisp_ccm_ev_update(int dev, u64 ev)
{
	const struct ccm_info *info = ccm_info[dev];
	u32 value = ev >> 42 ? 0xffffffff : ev >> 10;
	int ret;

	if (info->manual == 1 && !info->attr.sat_en)
		return CCM_SAME;

	ret = tisp_ccm_interp_by_ev(dev, value, 0);
	if (ret == CCM_CHANGED) {
		tisp_ccm_matrix_trans_by_sat(dev);
		tisp_ccm_write_reg(dev);
	}

	return ret;
}

int tisp_ccm_ct_update(int dev, u64 ct)
{
	int ret;

	if (ccm_info[dev]->manual)
		return CCM_SAME;

	ret = tisp_ccm_interp_by_ct(dev, ct, 0);
	if (ret == CCM_CHANGED) {
		tisp_ccm_matrix_trans_by_sat(dev);
		tisp_ccm_write_reg(dev);
	}

	return ret;
}

/* everything anew after the parameters have changed */
static void ccm_update_all(int dev)
{
	const struct ccm_info *info = ccm_info[dev];

	tisp_ccm_interp_by_ct(dev, info->ct, 1);
	tisp_ccm_interp_by_ev(dev, info->ev, 1);
	tisp_ccm_matrix_trans_by_sat(dev);
	tisp_ccm_write_reg(dev);
}

int tisp_ccm_wdr_en(int dev, int enable)
{
	ccm_update_all(dev);

	return 0;
}

int tisp_ccm_dn_params_refresh(int dev)
{
	ccm_update_all(dev);

	return 0;
}

int tisp_ccm_init(int dev)
{
	struct ccm_info *info = private_kmalloc(sizeof(*info), GFP_KERNEL);

	BUILD_BUG_ON(sizeof(struct ccm_tuning) != TISP_CCM_PARAM_SIZE);

	ccm_info[dev] = info;
	if (!info) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d: out of memory\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(info, 0, sizeof(*info));

	info->tuning = (struct ccm_tuning *)tparamsP[dev]->ccm;
	tisp_csc_api_get(dev, &info->csc);
	info->attr.matrix[0] = 1 << 16;
	info->attr.matrix[4] = 1 << 16;
	info->attr.matrix[8] = 1 << 16;
	info->sat = 256;
	info->ct = 5000;
	info->part = -1;
	info->ct_thres = 64;
	info->ev_thres = 16;
	ccm_update_all(dev);
	system_reg_write(CCM_VERSION, 0x20220803);

	tpm_cb[TISP_PM_CCM].get_regsize = tisp_ccm_pm_get_regsize;
	tpm_cb[TISP_PM_CCM].suspend = tisp_ccm_pm_suspend;
	tpm_cb[TISP_PM_CCM].resume = tisp_ccm_pm_resume;

	return 0;
}

int tisp_ccm_deinit(int dev)
{
	if (ccm_info[dev]) {
		private_kfree(ccm_info[dev]);
		ccm_info[dev] = NULL;
	}
	colour_pm_clear(TISP_PM_CCM);

	return 0;
}

int tisp_ccm_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, ccm_info[dev]->tuning, sizeof(struct ccm_tuning));
	*size = sizeof(struct ccm_tuning);

	return 0;
}

int tisp_ccm_param_array_set(int dev, const void *buf)
{
	memcpy(ccm_info[dev]->tuning, buf, sizeof(struct ccm_tuning));
	ccm_update_all(dev);

	return 0;
}

int tisp_ccm_api_set(int dev, const struct ccm_attr *attr)
{
	struct ccm_info *info = ccm_info[dev];

	memcpy(&info->attr, attr, sizeof(info->attr));
	info->manual = attr->manual == 1;
	ccm_update_all(dev);

	return 0;
}

int tisp_ccm_api_get(int dev, struct ccm_attr *attr)
{
	memcpy(attr, &ccm_info[dev]->attr, sizeof(*attr));

	return 0;
}

/* the RGB to YUV conversion has changed, and so have the weights of the luma */
int tisp_ccm_refresh_by_csc(int dev)
{
	tisp_csc_api_get(dev, &ccm_info[dev]->csc);
	tisp_ccm_matrix_trans_by_sat(dev);
	tisp_ccm_write_reg(dev);

	return 0;
}
