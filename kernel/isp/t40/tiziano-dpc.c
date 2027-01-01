/*
 * Dead pixel correction and crosstalk removal (dpc, ctr).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define DPC_BASE(dev)	(((dev) + 0x70) * 0x100)
#define DPC_UPDATE(dev)	((dev) * 0x100 + 0x709c)

#define DPC_GAIN_STEP	0x100

/* as in the tuning file; the wdr_ ones replace the others in WDR mode */
struct dpc_params {
	u8 s_con_par[4];
	u16 s_thres;
	u8 d_m1_opt;
	u8 d_m2_opt;
	u8 d_m3_opt;
	u8 cor_par_shift;
	u8 d_m1_par;
	u8 d_m2_par_1;
	u8 d_m2_opt_1;
	u8 d_m2_par_2;
	u8 d_m3_par_1;
	u8 d_m3_par_2;
	u8 cor_par[8];
	u16 d_m1_margin;
	u16 d_m2_margin;
	u16 d_m3_margin;
	u16 cor_thres_1[TIZ_GAIN_POINTS];
	u16 cor_thres_2[TIZ_GAIN_POINTS];
	u16 ext_thres_1[TIZ_GAIN_POINTS];
	u16 ext_thres_2[TIZ_GAIN_POINTS];
	u16 d_m1_fthres[TIZ_GAIN_POINTS];
	u16 d_m1_dthres[TIZ_GAIN_POINTS];
	u8 d_m2_level[TIZ_GAIN_POINTS];
	u16 d_m2_hthres[TIZ_GAIN_POINTS];
	u16 d_m2_lthres[TIZ_GAIN_POINTS];
	u16 d_m2_p0_d1_thres[TIZ_GAIN_POINTS];
	u16 d_m2_p1_d1_thres[TIZ_GAIN_POINTS];
	u16 d_m2_p2_d1_thres[TIZ_GAIN_POINTS];
	u16 d_m2_p3_d1_thres[TIZ_GAIN_POINTS];
	u16 d_m2_p0_d2_thres[TIZ_GAIN_POINTS];
	u16 d_m2_p1_d2_thres[TIZ_GAIN_POINTS];
	u16 d_m2_p2_d2_thres[TIZ_GAIN_POINTS];
	u16 d_m2_p3_d2_thres[TIZ_GAIN_POINTS];
	u16 d_m3_fthres[TIZ_GAIN_POINTS];
	u16 d_m3_dthres[TIZ_GAIN_POINTS];
	u8 ctr_con_par[6];
	u16 ctr_stren[TIZ_GAIN_POINTS];
	u16 ctr_md_thres[TIZ_GAIN_POINTS];
	u16 ctr_el_thres[TIZ_GAIN_POINTS];
	u16 ctr_eh_thres[TIZ_GAIN_POINTS];
	u8 ctr_md_np[16];
	u8 ctr_std_np[16];
	u8 wdr_s_con_par[4];
	u16 wdr_s_thres;
	u16 wdr_cor_thres_1[TIZ_GAIN_POINTS];
	u16 wdr_cor_thres_2[TIZ_GAIN_POINTS];
	u16 wdr_ext_thres_1[TIZ_GAIN_POINTS];
	u16 wdr_ext_thres_2[TIZ_GAIN_POINTS];
	u16 wdr_d_m1_fthres[TIZ_GAIN_POINTS];
	u16 wdr_d_m1_dthres[TIZ_GAIN_POINTS];
	u8 wdr_d_m2_level[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_hthres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_lthres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p0_d1_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p1_d1_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p2_d1_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p3_d1_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p0_d2_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p1_d2_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p2_d2_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m2_p3_d2_thres[TIZ_GAIN_POINTS];
	u16 wdr_d_m3_fthres[TIZ_GAIN_POINTS];
	u16 wdr_d_m3_dthres[TIZ_GAIN_POINTS];
	u8 wdr_ctr_con_par[6];
	u16 reserved;
	u16 wdr_ctr_stren[TIZ_GAIN_POINTS];
	u16 wdr_ctr_md_thres[TIZ_GAIN_POINTS];
	u16 wdr_ctr_el_thres[TIZ_GAIN_POINTS];
	u16 wdr_ctr_eh_thres[TIZ_GAIN_POINTS];
};

/* the values at the current gain */
struct dpc_values {
	u16 cor_thres_1;
	u16 cor_thres_2;
	u16 ext_thres_1;
	u16 ext_thres_2;
	u16 d_m1_fthres;
	u16 d_m1_dthres;
	u8 d_m2_level;
	u16 d_m2_hthres;
	u16 d_m2_lthres;
	u16 d_m2_p0_d1_thres;
	u16 d_m2_p1_d1_thres;
	u16 d_m2_p2_d1_thres;
	u16 d_m2_p3_d1_thres;
	u16 d_m2_p0_d2_thres;
	u16 d_m2_p1_d2_thres;
	u16 d_m2_p2_d2_thres;
	u16 d_m2_p3_d2_thres;
	u16 d_m3_fthres;
	u16 d_m3_dthres;
	u16 ctr_stren;
	u16 ctr_md_thres;
	u16 ctr_el_thres;
	u16 ctr_eh_thres;
};

#define DPC_INTP(name)	TIZ_INTP_WDR(struct dpc_params, struct dpc_values, name)
static const struct tiz_intp dpc_intp[] = {
	DPC_INTP(cor_thres_1),
	DPC_INTP(cor_thres_2),
	DPC_INTP(ext_thres_1),
	DPC_INTP(ext_thres_2),
	DPC_INTP(d_m1_fthres),
	DPC_INTP(d_m1_dthres),
	DPC_INTP(d_m2_level),
	DPC_INTP(d_m2_hthres),
	DPC_INTP(d_m2_lthres),
	DPC_INTP(d_m2_p0_d1_thres),
	DPC_INTP(d_m2_p1_d1_thres),
	DPC_INTP(d_m2_p2_d1_thres),
	DPC_INTP(d_m2_p3_d1_thres),
	DPC_INTP(d_m2_p0_d2_thres),
	DPC_INTP(d_m2_p1_d2_thres),
	DPC_INTP(d_m2_p2_d2_thres),
	DPC_INTP(d_m2_p3_d2_thres),
	DPC_INTP(d_m3_fthres),
	DPC_INTP(d_m3_dthres),
	DPC_INTP(ctr_stren),
	DPC_INTP(ctr_md_thres),
	DPC_INTP(ctr_el_thres),
	DPC_INTP(ctr_eh_thres),
};

static struct tiz_pipe dpc_pipe[TIZ_PIPE_NUM] = {
	{ .gain = TIZ_GAIN_NONE },
	{ .gain = TIZ_GAIN_NONE },
};

static const struct tiz_module dpc_module = {
	.offset = offsetof(struct tisp_tuning, dpc),
	.param_size = sizeof(struct dpc_params),
	.val_size = sizeof(struct dpc_values),
	.intp = dpc_intp,
	.intp_num = ARRAY_SIZE(dpc_intp),
	.pipe = dpc_pipe,
};

/* smaller changes of the gain are ignored */
static u32 gain_thres = DPC_GAIN_STEP;
/* s_thres of the mode in use: new parameters only change it with the mode */
static u16 dpc_s_thres[TIZ_PIPE_NUM];

void tisp_dpc_reg_trig(int dev)
{
	system_reg_write(DPC_UPDATE(dev), 1);
}

/* the registers that don't follow the gain */
void tisp_dpc_noref_reg_cfg(int dev)
{
	const struct dpc_params *p = dpc_pipe[dev].param;
	const u8 *s_con = dpc_pipe[dev].wdr ? p->wdr_s_con_par : p->s_con_par;
	const u8 *ctr_con = dpc_pipe[dev].wdr ? p->wdr_ctr_con_par : p->ctr_con_par;
	u32 base = DPC_BASE(dev);
	int i;

	system_reg_write(base, s_con[0] | s_con[2] << 8 | s_con[3] << 12 | dpc_s_thres[dev] << 16);
	system_reg_write(base + 0x4, s_con[1] | p->cor_par[5] << 8 | p->cor_par[6] << 16 |
			 p->cor_par[7] << 24);
	system_reg_write(base + 0x8, p->d_m1_opt | p->d_m2_opt << 8 | p->d_m3_opt << 16 |
			 p->d_m2_opt_1 << 24);
	system_reg_write(base + 0x10, p->cor_par[0] | p->cor_par[1] << 8 | p->cor_par[2] << 16 |
			 p->cor_par[3] << 20 | p->cor_par[4] << 24);
	system_reg_write(base + 0x14, p->d_m1_par | p->d_m3_par_1 << 16 | p->d_m3_par_2 << 24);
	system_reg_write(base + 0x18, p->d_m2_par_1 | p->d_m2_par_2 << 16);
	system_reg_write(base + 0x5c, ctr_con[3] | ctr_con[4] << 8 | ctr_con[5] << 16);
	for (i = 0; i < 16; i += 4)
		system_reg_write(base + 0x64 + i, tiz_pack8(&p->ctr_md_np[i]));
	for (i = 0; i < 16; i += 4)
		system_reg_write(base + 0x74 + i, tiz_pack8(&p->ctr_std_np[i]));
}

/* a pair of thresholds, and the same less a margin */
static void dpc_write_thres(u32 reg, u32 reg_margin, u32 low, u32 high, u32 margin)
{
	system_reg_write(reg, low | high << 16);
	system_reg_write(reg_margin, (low - margin) | (high - margin) << 16);
}

void tisp_dpc_ref_reg_cfg(int dev)
{
	const struct dpc_params *p = dpc_pipe[dev].param;
	const struct dpc_values *v = dpc_pipe[dev].val;
	const u8 *ctr_con = dpc_pipe[dev].wdr ? p->wdr_ctr_con_par : p->ctr_con_par;
	u32 base = DPC_BASE(dev);
	/* each level adds a group of the second detector's switches */
	u32 l1 = v->d_m2_level >= 1;
	u32 l2 = v->d_m2_level >= 2;
	u32 l3 = v->d_m2_level >= 3;
	u32 l4 = v->d_m2_level >= 4;

	dpc_write_thres(base + 0x38, base + 0x1c, v->d_m1_fthres, v->d_m1_dthres, p->d_m1_margin);

	system_reg_write(base + 0xc,
			 l1 | l2 << 1 | l3 << 2 | l4 << 3 | l2 << 4 | l3 << 5 | l4 << 6 |
			 l3 << 8 | l4 << 9 | l4 << 12 |
			 l1 << 16 | l2 << 17 | l3 << 18 | l4 << 19 | l2 << 20 | l3 << 21 |
			 l4 << 22 | l3 << 24 | l4 << 25 | l4 << 28);

	dpc_write_thres(base + 0x3c, base + 0x20, v->d_m2_lthres, v->d_m2_hthres, p->d_m2_margin);
	dpc_write_thres(base + 0x40, base + 0x24, v->d_m2_p0_d1_thres, v->d_m2_p1_d1_thres,
			p->d_m2_margin);
	dpc_write_thres(base + 0x44, base + 0x28, v->d_m2_p2_d1_thres, v->d_m2_p3_d1_thres,
			p->d_m2_margin);
	dpc_write_thres(base + 0x48, base + 0x2c, v->d_m2_p0_d2_thres, v->d_m2_p1_d2_thres,
			p->d_m2_margin);
	dpc_write_thres(base + 0x4c, base + 0x30, v->d_m2_p2_d2_thres, v->d_m2_p3_d2_thres,
			p->d_m2_margin);
	dpc_write_thres(base + 0x50, base + 0x34, v->d_m3_fthres, v->d_m3_dthres, p->d_m3_margin);

	system_reg_write(base + 0x54, ctr_con[0] | v->ctr_stren << 16);
	system_reg_write(base + 0x58, ctr_con[1] | ctr_con[2] << 8 |
			 v->ctr_md_thres << 16);
	system_reg_write(base + 0x60, v->ctr_el_thres | v->ctr_eh_thres << 16);
	system_reg_write(base + 0x84, v->cor_thres_1 | v->cor_thres_2 << 12 |
			 p->cor_par_shift << 24);
	system_reg_write(base + 0xa0, v->ext_thres_1 | v->ext_thres_2 << 16);
}

void tisp_dpc_intp(int dev, u32 gain)
{
	tiz_interpolate(&dpc_module, dev, gain);
}

int tisp_dpc_wdr_en(int dev, int enable)
{
	const struct dpc_params *p = dpc_pipe[dev].param;

	dpc_pipe[dev].wdr = enable;
	dpc_s_thres[dev] = enable ? p->wdr_s_thres : p->s_thres;

	return 0;
}

void tisp_dpc_all_reg_refresh(int dev, u32 gain)
{
	tisp_dpc_intp(dev, gain);
	tisp_dpc_noref_reg_cfg(dev);
	tisp_dpc_ref_reg_cfg(dev);
	tisp_dpc_reg_trig(dev);
}

void tisp_dpc_intp_reg_refresh(int dev, u32 gain)
{
	tisp_dpc_intp(dev, gain);
	tisp_dpc_ref_reg_cfg(dev);
	tisp_dpc_reg_trig(dev);
}

/* a new gain: ignored while it stays within step of the current one */
void tisp_dpc_par_refresh(int dev, u32 gain, u32 step)
{
	switch (tiz_update_gain(&dpc_module, dev, gain, step)) {
	case TIZ_GAIN_FIRST:
		tisp_dpc_all_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_MOVED:
		tisp_dpc_intp_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_KEEP:
		break;
	}
}

int tisp_dpc_refresh(int dev, u32 gain)
{
	tisp_dpc_par_refresh(dev, gain, gain_thres);
	tisp_dpc_all_reg_refresh(dev, dpc_pipe[dev].gain);

	return 0;
}

int tisp_dpc_params_refresh(int dev)
{
	tiz_param_load(&dpc_module, dev);

	return 0;
}

static int dpc_init(int dev)
{
	BUILD_BUG_ON(sizeof(struct dpc_params) != TISP_DPC_PARAM_SIZE);

	if (tiz_pipe_init(&dpc_module, dev))
		return -ENOMEM;

	tisp_dpc_params_refresh(dev);
	tisp_dpc_wdr_en(dev, dpc_pipe[dev].wdr);
	dpc_pipe[dev].gain = TIZ_GAIN_NONE;
	tisp_dpc_refresh(dev, TIZ_GAIN_1X);
	tisp_dpc_par_refresh(dev, TIZ_GAIN_1X, TIZ_GAIN_1X);

	return 0;
}

int tisp_dpc_main_init(void)
{
	return dpc_init(TIZ_PIPE_MAIN);
}

int tisp_dpc_sec_init(void)
{
	return dpc_init(TIZ_PIPE_SEC);
}

int tisp_dpc_main_deinit(void)
{
	tiz_pipe_deinit(&dpc_module, TIZ_PIPE_MAIN);

	return 0;
}

int tisp_dpc_sec_deinit(void)
{
	tiz_pipe_deinit(&dpc_module, TIZ_PIPE_SEC);

	return 0;
}

/* another set of tuning parameters is in use */
int tisp_dpc_dn_params_refresh(int dev)
{
	tisp_dpc_params_refresh(dev);
	tisp_dpc_wdr_en(dev, dpc_pipe[dev].wdr);
	tisp_dpc_refresh(dev, dpc_pipe[dev].gain);

	return 0;
}

int tisp_dpc_param_array_get(int dev, void *buf, u32 *size)
{
	return tiz_param_get(&dpc_module, dev, buf, size);
}

int tisp_dpc_param_array_set(int dev, const void *buf)
{
	tiz_param_set(&dpc_module, dev, buf);
	tisp_dpc_refresh(dev, dpc_pipe[dev].gain);

	return 0;
}

/* at module exit: back to the initial state */
void dpc_remove(void)
{
	int dev;

	gain_thres = DPC_GAIN_STEP;
	for (dev = 0; dev < TIZ_PIPE_NUM; dev++) {
		dpc_pipe[dev].gain = TIZ_GAIN_NONE;
		dpc_pipe[dev].wdr = 0;
	}
}

/*
 * The user's strength of the correction, applied to the tables in use from the
 * tuned normal ones.  A weaker one scales the thresholds down (fthres not below
 * 5) and moves dthres away from 1000; a stronger one moves fthres to 1200 and
 * dthres to 5.
 */
void tisp_s_dpc_ratio(int dev)
{
	const struct tisp_ratio *user = &tisp_get_tuning()->ratio[dev].ratio[TISP_RATIO_DPC];
	const struct dpc_params *t = (const void *)tparamsN[dev]->dpc;
	struct dpc_params *p = dpc_pipe[dev].param;
	int wdr = dpc_pipe[dev].wdr;
	u16 *m1_fthres = wdr ? p->wdr_d_m1_fthres : p->d_m1_fthres;
	u16 *m1_dthres = wdr ? p->wdr_d_m1_dthres : p->d_m1_dthres;
	u16 *m3_fthres = wdr ? p->wdr_d_m3_fthres : p->d_m3_fthres;
	u16 *m3_dthres = wdr ? p->wdr_d_m3_dthres : p->d_m3_dthres;
	int ratio = user->enable ? user->ratio : TIZ_RATIO_UNITY;
	int i, above = ratio - TIZ_RATIO_UNITY;

	for (i = 0; i < TIZ_GAIN_POINTS; i++) {
		if (above <= 0) {
			m1_fthres[i] = max(t->d_m1_fthres[i] * ratio >> 7, 5);
			m3_fthres[i] = max(t->d_m3_fthres[i] * ratio >> 7, 5);
			m1_dthres[i] = ((t->d_m1_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
			m3_dthres[i] = ((t->d_m3_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
		} else {
			/* the third detector's fthres stays as it is */
			m1_fthres[i] = t->d_m1_fthres[i] +
				       (1200 - t->d_m1_fthres[i]) * above / 128;
			m1_dthres[i] = (t->d_m1_dthres[i] * (256 - ratio) + 5 * above) >> 7;
			m3_dthres[i] = (t->d_m3_dthres[i] * (256 - ratio) + 5 * above) >> 7;
		}
	}

	tisp_dpc_refresh(dev, dpc_pipe[dev].gain);
}
