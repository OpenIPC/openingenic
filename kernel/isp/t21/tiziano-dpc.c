/*
 * Dead pixel correction (dpc), crosstalk removal (ctr) and noise reduction of
 * the raw data (rdns).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/stddef.h>
#include "tiziano-filters.h"
#include "tiziano-math.h"
#include "tiziano-table.h"
#include "tiziano-tparams.h"

#define DPC_BASE	0x200
#define DPC_UPDATE	DPC_BASE
#define DPC_CTRL	(DPC_BASE + 0x4)
#define DPC_CTRL_STATIC	BIT(27)	/* the static correction is on */

/* tuning parameters */
u32 ctr_md_np_array[16], rdns_uu_np_array[16], rdns_g_lum_np_array[16],
	rdns_g_std_np_array[16], rdns_rb_lum_np_array[16],
	rdns_rb_std_np_array[16], dpc_s_text_thres_array[9],
	dpc_s_con_par_array[5], dpc_d_m1_level_array[9],
	dpc_d_m1_l0_fthres_array[9], dpc_d_m1_l0_dthres_array[9],
	dpc_d_m1_l1_hthres_array[9], dpc_d_m1_l1_lthres_array[9],
	dpc_d_m1_l1_d1_thres_array[9], dpc_d_m1_l1_d2_thres_array[9],
	dpc_d_m1_con_par_array[14], dpc_d_m2_level_array[9],
	dpc_d_m2_l0_thres_array[9], dpc_d_m2_l1_ldthres_array[9],
	dpc_d_m2_l1_pdthres_array[9], dpc_d_m2_con_par_array[6],
	ctr_stren_array[9], ctr_md_thres_array[9], ctr_el_thres_array[9],
	ctr_eh_thres_array[9], ctr_con_par_array[5], rdns_stren_array[9],
	rdns_std_thres_array[9], rdns_y_fthres_array[9], rdns_y_tthres_array[9],
	rdns_uv_fthres_array[9], rdns_uv_tthres_array[9],
	rdns_con_par_array[10];

/* the interpolated ones at the current gain */
u32 dpc_s_text_thres_intp, dpc_d_m1_level_intp, dpc_d_m1_l0_fthres_intp,
	dpc_d_m1_l0_dthres_intp, dpc_d_m1_l1_hthres_intp,
	dpc_d_m1_l1_lthres_intp, dpc_d_m1_l1_d1_thres_intp,
	dpc_d_m1_l1_d2_thres_intp, dpc_d_m2_level_intp, dpc_d_m2_l0_thres_intp,
	dpc_d_m2_l1_ldthres_intp, dpc_d_m2_l1_pdthres_intp, ctr_stren_intp,
	ctr_md_thres_intp, ctr_el_thres_intp, ctr_eh_thres_intp,
	rdns_stren_intp, rdns_std_thres_intp, rdns_y_fthres_intp,
	rdns_y_tthres_intp, rdns_uv_fthres_intp, rdns_uv_tthres_intp;

static u32 gain_old = TIZ_GAIN_NONE;

static const struct tiz_param dpc_param[] = {
	TIZ_PARAM(ctr_md_np_array),
	TIZ_PARAM(rdns_uu_np_array),
	TIZ_PARAM(rdns_g_lum_np_array),
	TIZ_PARAM(rdns_g_std_np_array),
	TIZ_PARAM(rdns_rb_lum_np_array),
	TIZ_PARAM(rdns_rb_std_np_array),
	TIZ_PARAM(dpc_s_text_thres_array),
	TIZ_PARAM(dpc_s_con_par_array),
	TIZ_PARAM(dpc_d_m1_level_array),
	TIZ_PARAM(dpc_d_m1_l0_fthres_array),
	TIZ_PARAM(dpc_d_m1_l0_dthres_array),
	TIZ_PARAM(dpc_d_m1_l1_hthres_array),
	TIZ_PARAM(dpc_d_m1_l1_lthres_array),
	TIZ_PARAM(dpc_d_m1_l1_d1_thres_array),
	TIZ_PARAM(dpc_d_m1_l1_d2_thres_array),
	TIZ_PARAM(dpc_d_m1_con_par_array),
	TIZ_PARAM(dpc_d_m2_level_array),
	TIZ_PARAM(dpc_d_m2_l0_thres_array),
	TIZ_PARAM(dpc_d_m2_l1_ldthres_array),
	TIZ_PARAM(dpc_d_m2_l1_pdthres_array),
	TIZ_PARAM(dpc_d_m2_con_par_array),
	TIZ_PARAM(ctr_stren_array),
	TIZ_PARAM(ctr_md_thres_array),
	TIZ_PARAM(ctr_el_thres_array),
	TIZ_PARAM(ctr_eh_thres_array),
	TIZ_PARAM(ctr_con_par_array),
	TIZ_PARAM(rdns_stren_array),
	TIZ_PARAM(rdns_std_thres_array),
	TIZ_PARAM(rdns_y_fthres_array),
	TIZ_PARAM(rdns_y_tthres_array),
	TIZ_PARAM(rdns_uv_fthres_array),
	TIZ_PARAM(rdns_uv_tthres_array),
	TIZ_PARAM_APPLY(rdns_con_par_array),
};

static const struct tiz_intp dpc_intp[] = {
	TIZ_INTP(dpc_s_text_thres),
	TIZ_INTP(dpc_d_m1_level),
	TIZ_INTP(dpc_d_m1_l0_fthres),
	TIZ_INTP(dpc_d_m1_l0_dthres),
	TIZ_INTP(dpc_d_m1_l1_hthres),
	TIZ_INTP(dpc_d_m1_l1_lthres),
	TIZ_INTP(dpc_d_m1_l1_d1_thres),
	TIZ_INTP(dpc_d_m1_l1_d2_thres),
	TIZ_INTP(dpc_d_m2_level),
	TIZ_INTP(dpc_d_m2_l0_thres),
	TIZ_INTP(dpc_d_m2_l1_ldthres),
	TIZ_INTP(dpc_d_m2_l1_pdthres),
	TIZ_INTP(ctr_stren),
	TIZ_INTP(ctr_md_thres),
	TIZ_INTP(ctr_el_thres),
	TIZ_INTP(ctr_eh_thres),
	TIZ_INTP(rdns_stren),
	TIZ_INTP(rdns_std_thres),
	TIZ_INTP(rdns_y_fthres),
	TIZ_INTP(rdns_y_tthres),
	TIZ_INTP(rdns_uv_fthres),
	TIZ_INTP(rdns_uv_tthres),
};

static const struct tiz_module dpc_module = {
	.name = "dpc",
	.first_id = TISP_ID_ctr_md_np_array,
	.offset = offsetof(struct tisp_tparams, cur.ctr_md_np_array),
	.param = dpc_param,
	.param_num = ARRAY_SIZE(dpc_param),
	.intp = dpc_intp,
	.intp_num = ARRAY_SIZE(dpc_intp),
};

int tisp_ctr_md_np_cfg(void)
{
	tiz_write_curve(DPC_BASE + 0x8c, ctr_md_np_array, 16, 8, 1);

	return 0;
}

int tisp_rdns_uu_np_cfg(void)
{
	tiz_write_curve(DPC_BASE + 0x9c, rdns_uu_np_array, 16, 16, 1);

	return 0;
}

int tisp_rdns_g_lum_np_cfg(void)
{
	tiz_write_curve(DPC_BASE + 0xbc, rdns_g_lum_np_array, 16, 16, 1);

	return 0;
}

int tisp_rdns_g_std_np_cfg(void)
{
	tiz_write_curve(DPC_BASE + 0xdc, rdns_g_std_np_array, 16, 16, 1);

	return 0;
}

int tisp_rdns_rb_lum_np_cfg(void)
{
	tiz_write_curve(DPC_BASE + 0xfc, rdns_rb_lum_np_array, 16, 16, 1);

	return 0;
}

int tisp_rdns_rb_std_np_cfg(void)
{
	tiz_write_curve(DPC_BASE + 0x11c, rdns_rb_std_np_array, 16, 16, 1);

	return 0;
}

/* a value in 1/16 of full */
static inline u32 dpc_part(u32 val, u32 full)
{
	return (int)(val * full) >> 4;
}

static inline u32 dpc_lower(u32 thres, u32 dist)
{
	return max_t(int, thres - dist, 0);
}

int tisp_dpc_s_par_cfg(void)
{
	const u32 *par = dpc_s_con_par_array;

	system_reg_write(DPC_CTRL,
			(system_reg_read(DPC_CTRL) & (DPC_CTRL_STATIC - 1)) |
			par[0] << 27);
	system_reg_write(DPC_BASE + 0x8, par[3] | par[3] << 1 |
			dpc_s_text_thres_intp << 2 |
			dpc_lower(dpc_s_text_thres_intp, par[4]) << 14 |
			par[2] << 26);
	system_reg_write(DPC_BASE + 0x13c, par[1]);

	return 0;
}

/* the thresholds of the dynamic correction, methods 1 and 2 */
struct dpc_thres {
	u32 m1_l0_f, m1_l0_d;
	u32 m1_l1_h, m1_l1_l;
	u32 m1_l1_d1, m1_l1_d2;
	u32 m2_l0;
	u32 m2_l1_ld, m2_l1_pd;
};

static void dpc_write_thres(u32 reg, const struct dpc_thres *t)
{
	const u32 *m1 = dpc_d_m1_con_par_array;
	const u32 *m2 = dpc_d_m2_con_par_array;

	system_reg_write(reg, t->m1_l0_f | m1[13] << 16 | m2[5] << 22);
	system_reg_write(reg + 0x4, t->m2_l0 | t->m1_l0_d << 16);
	system_reg_write(reg + 0x8, t->m1_l1_l | t->m1_l1_h << 16);
	system_reg_write(reg + 0xc, t->m1_l1_d1 | (t->m1_l1_d1 + m1[5]) << 16);
	system_reg_write(reg + 0x10, (t->m1_l1_d1 + m1[6]) |
			(t->m1_l1_d1 + m1[7]) << 16);
	system_reg_write(reg + 0x14, t->m1_l1_d2 | (t->m1_l1_d2 + m1[8]) << 16);
	system_reg_write(reg + 0x18, (t->m1_l1_d2 + m1[9]) |
			(t->m1_l1_d2 + m1[10]) << 16);
	system_reg_write(reg + 0x1c, t->m2_l1_pd | t->m2_l1_ld << 16);
}

int tisp_dpc_d_par_cfg(void)
{
	/* the checks of method 1 that are on, by level */
	static const u32 m1_level[] = {
		0x000000, 0x440000, 0x664800, 0x776d40, 0x7ffff8,
	};
	static const u32 m1_mode[] = { 0x10, 0x14a, 0x52a, 0x1546 };
	const u32 *m1 = dpc_d_m1_con_par_array;
	const u32 *m2 = dpc_d_m2_con_par_array;
	u32 level = min_t(u32, dpc_d_m1_level_intp, ARRAY_SIZE(m1_level) - 1);
	u32 mode = min_t(u32, m1[12], ARRAY_SIZE(m1_mode) - 1);
	struct dpc_thres t;

	system_reg_write(DPC_CTRL,
			(system_reg_read(DPC_CTRL) & DPC_CTRL_STATIC) |
			m2[2] | m1[4] << 1 | m1_level[level] | m2[1] << 23 |
			m2[0] << 24 | m1[1] << 25 | m1[0] << 26);
	system_reg_write(DPC_BASE + 0xc, m1_mode[mode] | m1[2] << 13);
	system_reg_write(DPC_BASE + 0x10, dpc_part(m2[3], 255) |
			dpc_part(m1[3], 255) << 16);
	system_reg_write(DPC_BASE + 0x14, dpc_part(m2[3], 31) |
			dpc_part(m2[3], 31) << 5 | dpc_part(m1[3], 63) << 10 |
			dpc_part(m1[3], 255) << 16);

	t.m1_l0_f = dpc_lower(dpc_d_m1_l0_fthres_intp, m1[11]);
	t.m1_l0_d = dpc_lower(dpc_d_m1_l0_dthres_intp, m1[11]);
	t.m1_l1_h = dpc_lower(dpc_d_m1_l1_hthres_intp, m1[11]);
	t.m1_l1_l = dpc_lower(dpc_d_m1_l1_lthres_intp, m1[11]);
	t.m1_l1_d1 = dpc_lower(dpc_d_m1_l1_d1_thres_intp, m1[11]);
	t.m1_l1_d2 = dpc_lower(dpc_d_m1_l1_d2_thres_intp, m1[11]);
	t.m2_l0 = dpc_lower(dpc_d_m2_l0_thres_intp, m2[4]);
	t.m2_l1_ld = dpc_lower(dpc_d_m2_l1_ldthres_intp, m2[4]);
	t.m2_l1_pd = dpc_lower(dpc_d_m2_l1_pdthres_intp, m2[4]);
	dpc_write_thres(DPC_BASE + 0x18, &t);

	t.m1_l0_f = dpc_d_m1_l0_fthres_intp;
	t.m1_l0_d = dpc_d_m1_l0_dthres_intp;
	t.m1_l1_h = dpc_d_m1_l1_hthres_intp;
	t.m1_l1_l = dpc_d_m1_l1_lthres_intp;
	t.m1_l1_d1 = dpc_d_m1_l1_d1_thres_intp;
	t.m1_l1_d2 = dpc_d_m1_l1_d2_thres_intp;
	t.m2_l0 = dpc_d_m2_l0_thres_intp;
	t.m2_l1_ld = dpc_lower(dpc_d_m2_l1_ldthres_intp, 0);
	t.m2_l1_pd = dpc_d_m2_l1_pdthres_intp;
	dpc_write_thres(DPC_BASE + 0x38, &t);

	return 0;
}

int tisp_ctr_par_cfg(void)
{
	system_reg_write(DPC_BASE + 0x58, ctr_md_thres_intp |
			ctr_con_par_array[1] << 12 |
			ctr_con_par_array[2] << 13 | ctr_stren_intp << 16 |
			ctr_con_par_array[0] << 25);
	system_reg_write(DPC_BASE + 0x5c, dpc_part(ctr_con_par_array[4], 63) |
			dpc_part(ctr_con_par_array[4], 255) << 6 |
			ctr_con_par_array[3] << 16);
	system_reg_write(DPC_BASE + 0x60, ctr_el_thres_intp |
			ctr_eh_thres_intp << 16);

	return 0;
}

int tisp_rdns_par_cfg(void)
{
	const u32 *par = rdns_con_par_array;
	int flat = 0;		/* the flat strength of 31 ... */
	int step = 0;		/* ... and how fast it is reached */
	u32 slope = 0;

	system_reg_write(DPC_BASE + 0x64, rdns_stren_intp | par[0] << 16);
	system_reg_write(DPC_BASE + 0x68, rdns_uv_fthres_intp |
			rdns_y_fthres_intp << 16);
	system_reg_write(DPC_BASE + 0x6c, rdns_uv_tthres_intp |
			rdns_y_tthres_intp << 16);
	if (par[9]) {
		flat = dpc_part(par[9], 31);
		step = 128 / flat / 4;
		slope = 24 | 8 << 6 | (step << 1) << 16;
	}
	system_reg_write(DPC_BASE + 0x70, step | step << 16);
	system_reg_write(DPC_BASE + 0x74, dpc_part(par[5], 63) | par[3] << 6 |
			rdns_std_thres_intp << 16 | par[1] << 28);
	system_reg_write(DPC_BASE + 0x78, par[3] | par[4] << 2 | par[3] << 4 |
			par[4] << 6 | par[6] << 8 | par[7] << 10 | par[8] << 12);
	flat |= flat << 5 | flat << 10;
	system_reg_write(DPC_BASE + 0x7c, slope);
	system_reg_write(DPC_BASE + 0x80, flat);
	system_reg_write(DPC_BASE + 0x84, slope);
	system_reg_write(DPC_BASE + 0x88, flat);

	return 0;
}

int tisp_dpc_intp(u32 gain)
{
	tiz_interpolate(&dpc_module, gain);

	return 0;
}

int tisp_dpc_all_reg_refresh(u32 gain)
{
	tisp_dpc_intp(gain);
	tisp_ctr_md_np_cfg();
	tisp_rdns_uu_np_cfg();
	tisp_rdns_g_lum_np_cfg();
	tisp_rdns_g_std_np_cfg();
	tisp_rdns_rb_lum_np_cfg();
	tisp_rdns_rb_std_np_cfg();
	tisp_dpc_s_par_cfg();
	tisp_dpc_d_par_cfg();
	tisp_ctr_par_cfg();
	tisp_rdns_par_cfg();

	return 0;
}

int tisp_dpc_intp_reg_refresh(u32 gain)
{
	tisp_dpc_intp(gain);
	tisp_dpc_s_par_cfg();
	tisp_dpc_d_par_cfg();
	tisp_ctr_par_cfg();
	tisp_rdns_par_cfg();

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_dpc_par_refresh(u32 gain, u32 step, int update)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_dpc_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_dpc_intp_reg_refresh(gain);
	}
	if (update == 1)
		system_reg_write(DPC_UPDATE, 1);

	return 0;
}

int tisp_dpc_refresh(u32 gain)
{
	tisp_dpc_par_refresh(gain, 256, 0);

	return 0;
}

int tiziano_dpc_params_refresh(void)
{
	tiz_param_load(&dpc_module);

	return 0;
}

int tiziano_dpc_dn_params_refresh(void)
{
	gain_old += TIZ_GAIN_STEP;
	tiziano_dpc_params_refresh();
	tisp_dpc_all_reg_refresh(gain_old);

	return 0;
}

int tiziano_dpc_init(void)
{
	gain_old = TIZ_GAIN_NONE;
	tiziano_dpc_params_refresh();
	tisp_dpc_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 0);

	return 0;
}

int tisp_dpc_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&dpc_module, id, buf, size);
}

int tisp_dpc_param_array_set(int id, void *buf, int *size)
{
	int apply = tiz_param_set(&dpc_module, id, buf);

	if (apply < 0)
		return -1;
	if (apply)
		tisp_dpc_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return 0;
}
