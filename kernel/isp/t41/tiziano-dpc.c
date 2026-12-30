/*
 * Dead pixel correction and crosstalk removal (dpc, ctr).  In WDR mode the
 * short exposure has a unit of its own, with its own gain.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define DPC_VERSION		0x340

/* the units for the long and for the short exposure */
#define DPC_BASE_LONG		0x7000
#define DPC_BASE_SHORT		0x1d000
#define DPC_UPDATE		0x9c
/* a further detector, which only the first unit has */
#define DPC_EXT(i)		(0x71a0 + (i) * 4)
#define DPC_EXT_END		0x7240
#define DPC_IR_CTL		0x1d300
#define DPC_IR_THRES		0x1d304
#define DPC_IR_BYPASS		0x1d308

/* of the parameters in the sets that tparams_day and tparams_night point to */
#define DPC_FILE_OFFSET		0x51f0

/* what tisp_dpc_write_reg() writes; everything for other values */
#define DPC_WRITE_LONG		1
#define DPC_WRITE_SHORT		2
#define DPC_WRITE_ALL		3

enum {
	DPC_LONG,
	DPC_SHORT,
	DPC_EXPOSURES,
};

/* what an exposure has: tables over the gain */
struct dpc_tables {
	u16 d_m1_margin;
	u16 d_m2_margin;
	u16 d_m3_margin;
	u16 d_m1_fthres[TIZ_GAIN_POINTS];
	u16 d_m1_dthres[TIZ_GAIN_POINTS];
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
	u16 ctr_stren[TIZ_GAIN_POINTS];
	u16 ctr_md_thres[TIZ_GAIN_POINTS];
	u16 ctr_el_thres[TIZ_GAIN_POINTS];
	u16 ctr_eh_thres[TIZ_GAIN_POINTS];
};

/* the detectors' settings */
struct dpc_con {
	u8 d_m1_opt;
	u8 d_m2_opt;
	u8 d_m3_opt;
	u8 cor_par_shift;	/* not used */
	u8 d_m1_par;
	u8 d_m2_par_1;
	u8 d_m2_opt_1;
	u8 d_m2_par_2;
	u8 d_m3_par_1;
	u8 d_m3_par_2;
	u8 cor_par[8];
};

struct dpc_ctr {
	u8 d_m2_level[TIZ_GAIN_POINTS];
	u8 con_par[6];
	u8 reserved;
	u8 np[32];		/* two noise profiles of 16 */
};

/* as in the tuning file */
struct dpc_params {
	u16 s_thres;
	struct dpc_tables s;			/* the short exposure's */
	u16 ext_thres[2];
	u16 reserved0[2];
	u16 ext_level[8][TIZ_GAIN_POINTS];
	u16 ext_fixed[42];
	u16 ext_fixed_ir[14];
	u8 ext_en_0;
	u8 mode_long;
	u8 mode_short;
	u8 ext_mode[4];
	u8 ext_en[4];
	u8 ir_bypass;
	u8 reserved1[7];
	u8 s_s_con_par[4];
	struct dpc_con s_con;
	struct dpc_ctr s_ctr;
	u8 reserved2;
	struct dpc_tables l;			/* the long exposure's */
	struct dpc_con l_con;
	u8 l_s_con_par[4];
	struct dpc_ctr l_ctr;
	u8 ext_weight[4][TIZ_GAIN_POINTS];
	u8 ext_par[12][TIZ_GAIN_POINTS];
};

/* the values at the current gain */
struct dpc_set {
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

struct dpc_values {
	struct dpc_set l;
	struct dpc_set s;
	/* these follow the long exposure's gain */
	u8 ext_weight[4];
	u16 ext_level[8];
	u8 ext_par[12];
};

struct dpc_info {
	u8 ir;			/* the sensor has infrared pixels */
	u32 gain[DPC_EXPOSURES];
	u32 day_night;
};

#define DPC_ENTRY(table, val)	\
	TIZ_INTP_ENTRY(struct dpc_params, struct dpc_values, table, val)
#define DPC_SET(e)				\
	DPC_ENTRY(e.d_m1_fthres, e.d_m1_fthres),	\
	DPC_ENTRY(e.d_m1_dthres, e.d_m1_dthres),	\
	DPC_ENTRY(e##_ctr.d_m2_level, e.d_m2_level),	\
	DPC_ENTRY(e.d_m2_hthres, e.d_m2_hthres),	\
	DPC_ENTRY(e.d_m2_lthres, e.d_m2_lthres),	\
	DPC_ENTRY(e.d_m2_p0_d1_thres, e.d_m2_p0_d1_thres),	\
	DPC_ENTRY(e.d_m2_p1_d1_thres, e.d_m2_p1_d1_thres),	\
	DPC_ENTRY(e.d_m2_p2_d1_thres, e.d_m2_p2_d1_thres),	\
	DPC_ENTRY(e.d_m2_p3_d1_thres, e.d_m2_p3_d1_thres),	\
	DPC_ENTRY(e.d_m2_p0_d2_thres, e.d_m2_p0_d2_thres),	\
	DPC_ENTRY(e.d_m2_p1_d2_thres, e.d_m2_p1_d2_thres),	\
	DPC_ENTRY(e.d_m2_p2_d2_thres, e.d_m2_p2_d2_thres),	\
	DPC_ENTRY(e.d_m2_p3_d2_thres, e.d_m2_p3_d2_thres),	\
	DPC_ENTRY(e.d_m3_fthres, e.d_m3_fthres),	\
	DPC_ENTRY(e.d_m3_dthres, e.d_m3_dthres),	\
	DPC_ENTRY(e.ctr_stren, e.ctr_stren),		\
	DPC_ENTRY(e.ctr_md_thres, e.ctr_md_thres),	\
	DPC_ENTRY(e.ctr_el_thres, e.ctr_el_thres),	\
	DPC_ENTRY(e.ctr_eh_thres, e.ctr_eh_thres)

static const struct tiz_intp dpc_intp_long[] = {
	DPC_SET(l),
	DPC_ENTRY(ext_weight, ext_weight),
	DPC_ENTRY(ext_level, ext_level),
	DPC_ENTRY(ext_par, ext_par),
};

static const struct tiz_intp dpc_intp_short[] = {
	DPC_SET(s),
};

/* .param points to the parameters in use */
static struct tiz_pipe dpc_pipe[TIZ_PIPE_NUM];
static struct dpc_info dpc_info[TIZ_PIPE_NUM];

static const struct tiz_module dpc_module[DPC_EXPOSURES] = {
	[DPC_LONG] = {
		.intp = dpc_intp_long,
		.intp_num = ARRAY_SIZE(dpc_intp_long),
		.pipe = dpc_pipe,
	},
	[DPC_SHORT] = {
		.intp = dpc_intp_short,
		.intp_num = ARRAY_SIZE(dpc_intp_short),
		.pipe = dpc_pipe,
	},
};

/* registers to be saved for a suspend, up to but not with the last one */
static const struct {
	u32 first;
	u32 end;
} dpc_pm_regs[] = {
	{ DPC_BASE_LONG, DPC_BASE_LONG + DPC_UPDATE },
	{ DPC_EXT(0), DPC_EXT_END },
	{ DPC_BASE_SHORT + DPC_UPDATE, DPC_IR_BYPASS + 4 },
};

int tisp_dpc_pm_get_regsize(int dev, u32 *num)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(dpc_pm_regs); i++)
		*num += (dpc_pm_regs[i].end - dpc_pm_regs[i].first) / 4;

	return 0;
}

int tisp_dpc_pm_resume(int dev)
{
	system_reg_write(DPC_BASE_LONG + DPC_UPDATE, 1);
	system_reg_write(DPC_BASE_LONG + DPC_UPDATE, 1);
	system_reg_write(DPC_BASE_SHORT + DPC_UPDATE, 1);

	return 0;
}

int tisp_dpc_pm_suspend(int dev, u32 **buf)
{
	u32 reg;
	int i;

	for (i = 0; i < ARRAY_SIZE(dpc_pm_regs); i++) {
		for (reg = dpc_pm_regs[i].first; reg < dpc_pm_regs[i].end; reg += 4) {
			*(*buf)++ = reg;
			*(*buf)++ = system_reg_read(reg);
		}
	}

	return 0;
}

/* a pair of thresholds, and the same less a margin */
static void dpc_write_thres(u32 reg, u32 reg_margin, u32 low, u32 high, u32 margin)
{
	system_reg_write(reg, low | high << 16);
	system_reg_write(reg_margin, (low - margin) | (high - margin) << 16);
}

/* what follows the gain */
static void dpc_write_set(u32 base, const struct dpc_set *v, const struct dpc_tables *t,
			  const struct dpc_ctr *ctr)
{
	/* each level adds a group of the second detector's switches */
	u32 l1 = v->d_m2_level >= 1;
	u32 l2 = v->d_m2_level >= 2;
	u32 l3 = v->d_m2_level >= 3;
	u32 l4 = v->d_m2_level >= 4;

	dpc_write_thres(base + 0x38, base + 0x1c, v->d_m1_fthres, v->d_m1_dthres, t->d_m1_margin);

	system_reg_write(base + 0xc,
			 l1 | l2 << 1 | l3 << 2 | l4 << 3 | l2 << 4 | l3 << 5 | l4 << 6 |
			 l3 << 8 | l4 << 9 | l4 << 12 |
			 l1 << 16 | l2 << 17 | l3 << 18 | l4 << 19 | l2 << 20 | l3 << 21 |
			 l4 << 22 | l3 << 24 | l4 << 25 | l4 << 28);

	dpc_write_thres(base + 0x3c, base + 0x20, v->d_m2_lthres, v->d_m2_hthres, t->d_m2_margin);
	dpc_write_thres(base + 0x40, base + 0x24, v->d_m2_p0_d1_thres, v->d_m2_p1_d1_thres,
			t->d_m2_margin);
	dpc_write_thres(base + 0x44, base + 0x28, v->d_m2_p2_d1_thres, v->d_m2_p3_d1_thres,
			t->d_m2_margin);
	dpc_write_thres(base + 0x48, base + 0x2c, v->d_m2_p0_d2_thres, v->d_m2_p1_d2_thres,
			t->d_m2_margin);
	dpc_write_thres(base + 0x4c, base + 0x30, v->d_m2_p2_d2_thres, v->d_m2_p3_d2_thres,
			t->d_m2_margin);
	dpc_write_thres(base + 0x50, base + 0x34, v->d_m3_fthres, v->d_m3_dthres, t->d_m3_margin);

	system_reg_write(base + 0x54, ctr->con_par[0] | v->ctr_stren << 16);
	system_reg_write(base + 0x58, ctr->con_par[1] | ctr->con_par[2] << 8 |
			 v->ctr_md_thres << 16);
	system_reg_write(base + 0x60, v->ctr_el_thres | v->ctr_eh_thres << 16);
	system_reg_write(base + DPC_UPDATE, 1);
}

/* what doesn't */
static void dpc_write_con(u32 base, u16 s_thres, const u8 *s_con, const struct dpc_con *con,
			  const struct dpc_ctr *ctr)
{
	int i;

	system_reg_write(base, s_con[0] | s_con[2] << 8 | s_con[3] << 12 | s_thres << 16);
	system_reg_write(base + 0x4, s_con[1] | con->cor_par[5] << 8 | con->cor_par[6] << 16 |
			 con->cor_par[7] << 24);
	system_reg_write(base + 0x8, con->d_m1_opt | con->d_m2_opt << 8 | con->d_m3_opt << 16 |
			 con->d_m2_opt_1 << 24);
	system_reg_write(base + 0x10, con->cor_par[0] | con->cor_par[1] << 8 |
			 con->cor_par[2] << 16 | con->cor_par[3] << 20 | con->cor_par[4] << 24);
	system_reg_write(base + 0x14, con->d_m1_par | con->d_m3_par_1 << 16 |
			 con->d_m3_par_2 << 24);
	system_reg_write(base + 0x18, con->d_m2_par_1 | con->d_m2_par_2 << 16);
	system_reg_write(base + 0x5c, ctr->con_par[3] | ctr->con_par[4] << 8 |
			 ctr->con_par[5] << 16);
	for (i = 0; i < ARRAY_SIZE(ctr->np); i += 4)
		system_reg_write(base + 0x64 + i, tiz_pack8(&ctr->np[i]));
	system_reg_write(base + DPC_UPDATE, 1);
}

/* fields of up to 16 bits */
static u32 dpc_pair(const u16 *v, u32 mask)
{
	return tiz_pack16(v[0] & mask, v[1] & mask);
}

int tisp_dpc_write_reg_long(int dev)
{
	const struct dpc_params *p = dpc_pipe[dev].param;
	const struct dpc_values *v = dpc_pipe[dev].val;

	if (!v)
		return -1;

	dpc_write_set(DPC_BASE_LONG, &v->l, &p->l, &p->l_ctr);

	system_reg_write(DPC_EXT(0), tiz_pack8(v->ext_weight));
	system_reg_write(DPC_EXT(37), tiz_pack8(&v->ext_par[0]));
	system_reg_write(DPC_EXT(38), tiz_pack8(&v->ext_par[4]));
	system_reg_write(DPC_EXT(39), tiz_pack8(&v->ext_par[8]));
	system_reg_write(DPC_EXT(5), dpc_pair(&v->ext_level[0], 0xfff));
	system_reg_write(DPC_EXT(6), dpc_pair(&v->ext_level[2], 0xfff));
	system_reg_write(DPC_EXT(7), dpc_pair(&v->ext_level[4], 0x3ff));
	system_reg_write(DPC_EXT(8), dpc_pair(&v->ext_level[6], 0x3ff));
	system_reg_write(DPC_BASE_LONG + DPC_UPDATE, 1);

	return 0;
}

int tisp_dpc_write_reg_short(int dev)
{
	const struct dpc_params *p = dpc_pipe[dev].param;
	const struct dpc_values *v = dpc_pipe[dev].val;

	if (!v)
		return -1;

	dpc_write_set(DPC_BASE_SHORT, &v->s, &p->s, &p->s_ctr);

	return 0;
}

/* everything that doesn't follow a gain */
int tisp_dpc_write_reg_other(int dev)
{
	const struct dpc_params *p = dpc_pipe[dev].param;
	int i;

	if (!dpc_pipe[dev].val)
		return -1;

	dpc_write_con(DPC_BASE_LONG, p->s_thres, p->l_s_con_par, &p->l_con, &p->l_ctr);
	dpc_write_con(DPC_BASE_SHORT, p->s_thres, p->s_s_con_par, &p->s_con, &p->s_ctr);

	system_reg_write(DPC_BASE_LONG + 0x84, p->mode_long & 7);
	system_reg_write(DPC_BASE_SHORT + 0x84, p->mode_short & 7);
	system_reg_write(DPC_EXT(1), (p->ext_mode[0] & 3) | (p->ext_mode[1] & 3) << 8 |
			 (p->ext_mode[2] & 3) << 16 | (p->ext_mode[3] & 3) << 24);
	system_reg_write(DPC_EXT(2), (p->ext_en_0 & 1) | (p->ext_en[0] & 1) << 4 |
			 (p->ext_en[1] & 1) << 8 | (p->ext_en[2] & 1) << 12 |
			 (p->ext_en[3] & 1) << 16);
	system_reg_write(DPC_EXT(3), dpc_pair(p->ext_thres, 0xfff));
	/* twice the first one */
	system_reg_write(DPC_EXT(4), (p->ext_thres[0] & 0xfff) | (p->ext_thres[0] & 0xfff) << 16);
	for (i = 0; i < ARRAY_SIZE(p->ext_fixed); i += 2)
		system_reg_write(DPC_EXT(9 + i / 2), dpc_pair(&p->ext_fixed[i], 0x7ff));
	if (dpc_info[dev].ir) {
		for (i = 0; i < ARRAY_SIZE(p->ext_fixed_ir); i += 2)
			system_reg_write(DPC_EXT(30 + i / 2), dpc_pair(&p->ext_fixed_ir[i], 0x7ff));
	}
	system_reg_write(DPC_BASE_LONG + DPC_UPDATE, 1);

	if (dpc_info[dev].ir) {
		system_reg_write(DPC_IR_CTL, 0x4ffffff);
		system_reg_write(DPC_IR_THRES, 0x4ffff);
		system_reg_write(DPC_IR_BYPASS, p->ir_bypass & 1);
	} else {
		system_reg_write(DPC_IR_BYPASS, 1);
	}
	system_reg_write(DPC_BASE_SHORT + DPC_UPDATE, 1);

	return 0;
}

int tisp_dpc_write_reg(int dev, int which)
{
	switch (which) {
	case DPC_WRITE_LONG:
		tisp_dpc_write_reg_long(dev);
		break;
	case DPC_WRITE_SHORT:
		tisp_dpc_write_reg_short(dev);
		break;
	default:
		tisp_dpc_write_reg_long(dev);
		tisp_dpc_write_reg_short(dev);
		tisp_dpc_write_reg_other(dev);
		break;
	}

	return 0;
}

int tisp_dpc_gain_interp(int dev, u32 exposure)
{
	if (!dpc_pipe[dev].param || !dpc_pipe[dev].val) {
		ISP_ERROR("addr is Null!!!\n");
		return -1;
	}

	if (exposure < DPC_EXPOSURES)
		tiz_interpolate(&dpc_module[exposure], dev, dpc_info[dev].gain[exposure]);

	return 0;
}

int tisp_dpc_l_gain_update(int dev, u64 gain)
{
	dpc_info[dev].gain[DPC_LONG] = gain;
	tisp_dpc_gain_interp(dev, DPC_LONG);
	tisp_dpc_write_reg_long(dev);

	return 0;
}

int tisp_dpc_s_gain_update(int dev, u64 gain)
{
	dpc_info[dev].gain[DPC_SHORT] = gain;
	tisp_dpc_gain_interp(dev, DPC_SHORT);
	tisp_dpc_write_reg_short(dev);

	return 0;
}

int tisp_dpc_wdr_en(int dev, int enable)
{
	tisp_dpc_gain_interp(dev, DPC_LONG);
	tisp_dpc_write_reg_long(dev);
	if (enable == 1) {
		tisp_dpc_gain_interp(dev, DPC_SHORT);
		tisp_dpc_write_reg_short(dev);
	}
	tisp_dpc_write_reg_other(dev);

	return 0;
}

static void dpc_refresh(int dev)
{
	tisp_dpc_gain_interp(dev, DPC_LONG);
	tisp_dpc_gain_interp(dev, DPC_SHORT);
	tisp_dpc_write_reg(dev, DPC_WRITE_ALL);
}

int tisp_dpc_init(int dev)
{
	struct dpc_info *info = &dpc_info[dev];
	struct tiz_pipe *pipe = &dpc_pipe[dev];

	BUILD_BUG_ON(sizeof(struct dpc_params) != TISP_DPC_PARAM_SIZE);

	memset(info, 0, sizeof(*info));
	pipe->param = tparamsP[dev]->dpc;
	info->ir = (system_reg_read(ISP_BAYER(0)) & 0x1f) > TISP_BAYER_RGBIR;
	pipe->val = private_kmalloc(sizeof(struct dpc_values), GFP_KERNEL);
	if (!pipe->val) {
		ISP_ERROR("Kmalloc error!!!\n");
		return -ENOMEM;
	}
	memset(pipe->val, 0, sizeof(struct dpc_values));

	dpc_refresh(dev);
	system_reg_write(DPC_VERSION, 0x20220702);

	tpm_cb[TISP_PM_DPC].get_regsize = tisp_dpc_pm_get_regsize;
	tpm_cb[TISP_PM_DPC].suspend = tisp_dpc_pm_suspend;
	tpm_cb[TISP_PM_DPC].resume = tisp_dpc_pm_resume;

	return 0;
}

int tisp_dpc_deinit(int dev)
{
	if (dpc_pipe[dev].val)
		private_kfree(dpc_pipe[dev].val);
	dpc_pipe[dev].val = NULL;
	dpc_pipe[dev].param = NULL;
	memset(&tpm_cb[TISP_PM_DPC], 0, sizeof(tpm_cb[TISP_PM_DPC]));

	return 0;
}

/* another set of tuning parameters is in use */
int tisp_dpc_dn_params_refresh(int dev, int day_night)
{
	dpc_refresh(dev);
	dpc_info[dev].day_night = day_night;

	return 0;
}

int tisp_dpc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, dpc_pipe[dev].param, sizeof(struct dpc_params));
	*size = sizeof(struct dpc_params);

	return 0;
}

int tisp_dpc_param_array_set(int dev, const void *buf)
{
	memcpy(dpc_pipe[dev].param, buf, sizeof(struct dpc_params));
	dpc_refresh(dev);

	return 0;
}

/*
 * The user's strength of the correction, applied to the long exposure's tables
 * from the tuned ones.  A weaker one scales the thresholds down (fthres not
 * below 5) and moves dthres away from 1000; a stronger one moves fthres to 1200
 * and dthres to 5.  The night's set is the source by day and the other way round.
 */
void tisp_s_dpc_ratio(int dev)
{
	const struct tisp_ratio *user = &tisp_get_tuning()->ratio[dev].ratio[TISP_RATIO_DPC];
	const u8 *set = dpc_info[dev].day_night ? (const u8 *)tparams_day[dev] :
						  (const u8 *)tparams_night[dev];
	const struct dpc_tables *t = &((const struct dpc_params *)(set + DPC_FILE_OFFSET))->l;
	struct dpc_tables *p = &((struct dpc_params *)dpc_pipe[dev].param)->l;
	int ratio = user->enable ? user->ratio : TIZ_RATIO_UNITY;
	int i, above = ratio - TIZ_RATIO_UNITY;

	for (i = 0; i < TIZ_GAIN_POINTS; i++) {
		if (above <= 0) {
			p->d_m1_fthres[i] = max(t->d_m1_fthres[i] * ratio >> 7, 5);
			p->d_m3_fthres[i] = max(t->d_m3_fthres[i] * ratio >> 7, 5);
			p->d_m1_dthres[i] = ((t->d_m1_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
			p->d_m3_dthres[i] = ((t->d_m3_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
		} else {
			/* the third detector's fthres stays as it is */
			p->d_m1_fthres[i] = t->d_m1_fthres[i] +
					    (1200 - t->d_m1_fthres[i]) * above / 128;
			p->d_m1_dthres[i] = (t->d_m1_dthres[i] * (256 - ratio) + 5 * above) >> 7;
			p->d_m3_dthres[i] = (t->d_m3_dthres[i] * (256 - ratio) + 5 * above) >> 7;
		}
	}

	dpc_refresh(dev);
}
