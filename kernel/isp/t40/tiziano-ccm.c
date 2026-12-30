/*
 * Colour correction matrix: chosen by colour temperature, saturation by exposure (ccm).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define CCM_BASE(dev)	(0xb000 + (dev) * 0x40)
#define CCM_CTRL	0x00
#define CCM_MATRIX	0x04
#define CCM_DP_THRES	0x18	/* less correction in dark parts */
#define CCM_DP_SLOPE	0x1c
#define CCM_DP_LEVEL	0x20

#define CCM_EV_POINTS	9
#define CCM_LIGHTS	3	/* a (incandescent), t, d (daylight), by rising colour temperature */

/* The tuning parameters.  Matrices are in the hardware's format, 14 bits with sign. */
struct ccm_tuning {
	u16 dp_cfg[5];
	u32 matrix_linear[CCM_LIGHTS][9];
	u32 matrix_wdr[CCM_LIGHTS][9];
	u16 ct_list[CCM_LIGHTS];
	u32 ev_list[CCM_EV_POINTS];
	u32 sat_list[CCM_EV_POINTS];
	u32 ev_list_reserved[CCM_EV_POINTS];
	u32 ev_list_wdr[CCM_EV_POINTS];
	u32 sat_list_wdr[CCM_EV_POINTS];
	u32 ev_list_wdr_reserved[CCM_EV_POINTS];
};

/* the state */
struct ccm_inter {
	u8 force;		/* recompute all, whatever changed */
	u32 ev;
	u32 ev_old;
	u32 ev_thres;		/* smaller changes don't count */
	u16 ct;
	u16 ct_old;
	u16 ct_thres;		/* the same, and how far a light's own matrix holds */
	u16 part;		/* the place in ct_list, see ccm_part() */
	u16 part_old;
	u32 sat;
	s32 light[CCM_LIGHTS][9];	/* the matrices in use, signed ... */
	s32 matrix[9];			/* ... and their mix */
	u8 manual;		/* the user's settings */
	u8 sat_en;
	u32 user[9];
	u8 wdr;
};

/* a pipe: its parameters, its state and which of the tables are in use */
struct ccm_pipe {
	struct ccm_tuning *tuning;
	struct ccm_inter *inter;
	const u32 (*matrix)[9];
	const u32 *ev_list;
	const u32 *sat_list;
};

#define CCM_INTER_INIT {						\
	.force = 1,							\
	.ev = 400, .ev_old = 400, .ev_thres = 40,			\
	.ct = 6000, .ct_old = 6000, .ct_thres = 100, .part_old = 6,	\
	.sat = 256,							\
	.user = { 1550, 16127, 16114, 15381, 2847, 15567, 16199, 15290, 2304 },	\
}

static struct ccm_inter stMainCcmInterOri = CCM_INTER_INIT;
static struct ccm_inter stSecCcmInterOri = CCM_INTER_INIT;
static struct ccm_tuning *stMainCcmOuter;
static struct ccm_tuning *stSecCcmOuter;
static struct ccm_pipe ccm_pipe[2];
static struct tisp_matrix_attr ccm_main_ctrl;
static struct tisp_matrix_attr ccm_sec_ctrl;

/* selects the linear or the WDR tables */
void tisp_ccm_params_transmit(struct ccm_pipe *pipe, struct ccm_tuning *tuning,
			      struct ccm_inter *inter)
{
	pipe->tuning = tuning;
	pipe->inter = inter;
	pipe->matrix = inter->wdr ? tuning->matrix_wdr : tuning->matrix_linear;
	pipe->ev_list = inter->wdr ? tuning->ev_list_wdr : tuning->ev_list;
	pipe->sat_list = inter->wdr ? tuning->sat_list_wdr : tuning->sat_list;
}

static int ccm_deinit(struct ccm_tuning **tuning)
{
	if (*tuning) {
		private_vfree(*tuning);
		*tuning = NULL;
	}

	return 0;
}

int tisp_ccm_main_deinit(void)
{
	return ccm_deinit(&stMainCcmOuter);
}

int tisp_ccm_sec_deinit(void)
{
	return ccm_deinit(&stSecCcmOuter);
}

/* copies the parameters, but keeps what the user has set */
int tisp_ccm_params_refresh(struct ccm_pipe *pipe, struct ccm_tuning *dst,
			    const struct ccm_tuning *src)
{
	const struct ccm_inter *inter = pipe->inter;
	int i;

	memcpy(dst->dp_cfg, src->dp_cfg, sizeof(dst->dp_cfg));
	memcpy(dst->ct_list, src->ct_list, sizeof(dst->ct_list));
	memcpy(dst->ev_list, src->ev_list, sizeof(dst->ev_list));
	memcpy(dst->ev_list_reserved, src->ev_list_reserved, sizeof(dst->ev_list_reserved));
	memcpy(dst->ev_list_wdr, src->ev_list_wdr, sizeof(dst->ev_list_wdr));
	memcpy(dst->ev_list_wdr_reserved, src->ev_list_wdr_reserved,
	       sizeof(dst->ev_list_wdr_reserved));

	if (inter->manual != 1) {
		memcpy(dst->matrix_linear, src->matrix_linear, sizeof(dst->matrix_linear));
		memcpy(dst->sat_list, src->sat_list, sizeof(dst->sat_list));
		memcpy(dst->matrix_wdr, src->matrix_wdr, sizeof(dst->matrix_wdr));
		memcpy(dst->sat_list_wdr, src->sat_list_wdr, sizeof(dst->sat_list_wdr));
		return 0;
	}

	/* only the first element of the user's matrix is taken, the others stay */
	for (i = 0; i < CCM_LIGHTS; i++) {
		dst->matrix_linear[i][0] = inter->user[0];
		dst->matrix_wdr[i][0] = inter->user[0];
	}
	if (!inter->sat_en) {
		for (i = 0; i < CCM_EV_POINTS; i++) {
			dst->sat_list[i] = 256;
			dst->sat_list_wdr[i] = 256;
		}
	}

	return 0;
}

void tisp_ccm_reg2par(s32 *par, const u32 *reg)
{
	int i;

	for (i = 0; i < 9; i++)
		par[i] = reg[i] < 0x2000 ? reg[i] : reg[i] - 0x4000;
}

void tisp_ccm_parameter_convert(struct ccm_pipe *pipe)
{
	int i;

	for (i = 0; i < CCM_LIGHTS; i++)
		tisp_ccm_reg2par(pipe->inter->light[i], pipe->matrix[i]);
}

/*
 * The colour temperature's place in the list: 4, 2 and 0 are at the lights a, t
 * and d, 3 and 1 between two of them.
 */
static int ccm_part(u32 ct, const u16 *list, u32 delta)
{
	if (ct > list[2] - delta)
		return 0;
	if (ct > list[1] + delta)
		return 1;
	if (ct > list[1] - delta)
		return 2;
	if (ct > list[0] + delta)
		return 3;
	return 4;
}

/* the matrix for the colour temperature */
void tisp_ct_ccm_interpolation(struct ccm_pipe *pipe)
{
	struct ccm_inter *inter = pipe->inter;
	const u16 *list = pipe->tuning->ct_list;
	u32 from, to;
	int i, k;

	inter->part = ccm_part(inter->ct, list, inter->ct_thres);

	/* no change within the range of one light */
	if (!inter->force && inter->part == inter->part_old && !(inter->part & 1))
		return;
	inter->part_old = inter->part;

	if (!(inter->part & 1)) {
		memcpy(inter->matrix, inter->light[2 - inter->part / 2], sizeof(inter->matrix));
		return;
	}

	i = inter->part == 1 ? 1 : 0;
	from = list[i] + inter->ct_thres;
	to = list[i + 1] - inter->ct_thres;
	for (k = 0; k < 9; k++)
		inter->matrix[k] = tisp_line_at(inter->ct, from, to,
						inter->light[i][k], inter->light[i + 1][k]);
}

void tisp_ccm_para2reg(u32 *reg, const s32 *par)
{
	int i;

	for (i = 0; i < 9; i++)
		reg[i] = par[i] < 0 ? par[i] & 0x3fff : par[i];
}

int tisp_ccm_lut_parameter(struct ccm_pipe *pipe, const u32 *matrix, int dev)
{
	const u16 *dp = pipe->tuning->dp_cfg;
	u32 reg = CCM_BASE(dev);
	int i;

	for (i = 0; i < 8; i += 2)
		system_reg_write(reg + CCM_MATRIX + i * 2, matrix[i + 1] << 16 | matrix[i]);
	system_reg_write(reg + CCM_MATRIX + i * 2, matrix[i]);

	if (pipe->inter->force == 1) {
		system_reg_write(reg + CCM_DP_THRES, dp[1] << 16 | dp[0] << 12 | dp[2]);
		system_reg_write(reg + CCM_DP_SLOPE,
				 dp[1] == dp[2] ? 1 : 32 / tiz_absdiff(dp[1], dp[2]));
		system_reg_write(reg + CCM_DP_LEVEL, dp[4] << 16 | dp[3]);
	}
	system_reg_write(reg + CCM_CTRL, 1);

	return 0;
}

static u32 ccm_saturation(const struct ccm_pipe *pipe)
{
	const u32 *x = pipe->ev_list, *y = pipe->sat_list;
	u32 ev = pipe->inter->ev;
	int i;

	for (i = 0; i < CCM_EV_POINTS; i++)
		if (ev <= x[i])
			break;
	if (i == CCM_EV_POINTS)
		return y[CCM_EV_POINTS - 1];
	if (i == 0 || x[i] == x[i - 1])
		return y[i];

	return tisp_line_at(ev, x[i - 1], x[i], y[i - 1], y[i]);
}

/* computes and writes the matrix for the current exposure and colour temperature */
void tisp_ccm_ev_ct_update(struct ccm_pipe *pipe, int dev)
{
	struct ccm_inter *inter = pipe->inter;
	u32 reg[9];
	s32 par[9];
	bool force = inter->force == 1;

	if (force || tiz_absdiff(inter->ev_old, inter->ev) > inter->ev_thres)
		inter->sat = ccm_saturation(pipe);

	tisp_ccm_parameter_convert(pipe);
	if (force || tiz_absdiff(inter->ct_old, inter->ct) > inter->ct_thres)
		tisp_ct_ccm_interpolation(pipe);

	cm_control(inter->matrix, inter->sat, par);
	tisp_ccm_para2reg(reg, par);
	tisp_ccm_lut_parameter(pipe, reg, dev);
}

static struct ccm_tuning *ccm_outer(int dev)
{
	return dev ? stSecCcmOuter : stMainCcmOuter;
}

static struct ccm_inter *ccm_inter(int dev)
{
	return dev ? &stSecCcmInterOri : &stMainCcmInterOri;
}

static const struct ccm_tuning *ccm_tuned(int dev)
{
	return (const void *)tparamsN[dev]->ccm;
}

static int ccm_init(int dev, struct ccm_tuning **tuning)
{
	struct ccm_pipe *pipe = &ccm_pipe[dev];

	*tuning = private_vmalloc(sizeof(**tuning));
	if (!*tuning)
		return -1;
	memset(*tuning, 0, sizeof(**tuning));
	tisp_ccm_params_transmit(pipe, *tuning, ccm_inter(dev));
	tisp_ccm_params_refresh(pipe, *tuning, ccm_tuned(dev));
	tisp_ccm_ev_ct_update(pipe, dev);
	pipe->inter->force = 0;

	return 0;
}

int tisp_ccm_main_init(void)
{
	return ccm_init(0, &stMainCcmOuter);
}

int tisp_ccm_sec_init(void)
{
	return ccm_init(1, &stSecCcmOuter);
}

/* ev: exposure value with 10 fraction bits */
static int ccm_ev_update(int dev, u64 ev)
{
	struct ccm_inter *inter = ccm_pipe[dev].inter;

	inter->ev = ev >> 10;
	if (tiz_absdiff(inter->ev_old, inter->ev) > inter->ev_thres) {
		tisp_ccm_ev_ct_update(&ccm_pipe[dev], dev);
		inter->ev_old = inter->ev;
	}

	return 0;
}

static int ccm_ct_update(int dev, u32 ct)
{
	struct ccm_inter *inter = ccm_pipe[dev].inter;

	inter->ct = ct;
	if (tiz_absdiff(inter->ct_old, ct) > inter->ct_thres) {
		tisp_ccm_ev_ct_update(&ccm_pipe[dev], dev);
		inter->ct_old = ct;
	}

	return 0;
}

int tisp_ccm_main_ev_update(u64 ev)
{
	return ccm_ev_update(0, ev);
}

int tisp_ccm_main_ct_update(u64 ct)
{
	return ccm_ct_update(0, ct);
}

int tisp_ccm_sec_ev_update(u64 ev)
{
	return ccm_ev_update(1, ev);
}

int tisp_ccm_sec_ct_update(u64 ct)
{
	return ccm_ct_update(1, ct);
}

int tisp_ccm_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, ccm_outer(dev), sizeof(struct ccm_tuning));
	*size = sizeof(struct ccm_tuning);

	return 0;
}

/* everything anew after the parameters have changed */
static void ccm_update_all(int dev)
{
	struct ccm_pipe *pipe = &ccm_pipe[dev];

	pipe->inter->force = 1;
	tisp_ccm_ev_ct_update(pipe, dev);
	pipe->inter->force = 0;
}

int tisp_ccm_param_array_set(int dev, const void *buf)
{
	tisp_ccm_params_refresh(&ccm_pipe[dev], ccm_outer(dev), buf);
	ccm_update_all(dev);

	return 0;
}

int tisp_ccm_dn_params_refresh(int dev)
{
	struct ccm_pipe *pipe = &ccm_pipe[dev];

	tisp_ccm_params_transmit(pipe, ccm_outer(dev), ccm_inter(dev));
	tisp_ccm_params_refresh(pipe, ccm_outer(dev), ccm_tuned(dev));
	ccm_update_all(dev);

	return 0;
}

int tisp_ccm_wdr_en(int dev, int enable)
{
	struct ccm_pipe *pipe = &ccm_pipe[dev];

	pipe->inter->wdr = enable;
	tisp_ccm_params_transmit(pipe, ccm_outer(dev), ccm_inter(dev));
	ccm_update_all(dev);

	return 0;
}

void tisp_ccm_get_attr(int dev, struct tisp_matrix_attr *attr)
{
	memcpy(attr, dev ? &ccm_sec_ctrl : &ccm_main_ctrl, sizeof(*attr));
}

void tisp_ccm_set_attr(int dev, const struct tisp_matrix_attr *attr)
{
	struct tisp_matrix_attr *ctrl = dev ? &ccm_sec_ctrl : &ccm_main_ctrl;
	struct ccm_inter *inter = ccm_pipe[dev].inter;

	memcpy(ctrl, attr, sizeof(*ctrl));
	inter->manual = ctrl->manual;
	inter->sat_en = ctrl->sat_en;
	memcpy(inter->user, ctrl->matrix, sizeof(inter->user));
	tisp_ccm_params_refresh(&ccm_pipe[dev], ccm_outer(dev), ccm_tuned(dev));
	ccm_update_all(dev);
}
