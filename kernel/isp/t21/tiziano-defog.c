/*
 * Defog.  The hardware measures a 20 x 10 grid of blocks: the mean of each
 * colour and of the luma, the detail and the variance.  Every frame the driver
 * turns them into a transmission and an air light value per block, which the
 * hardware interpolates between the blocks.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/dma-mapping.h>
#include <linux/string.h>
#include "include/txx-funcs.h"
#include "tiziano-table.h"
#include "tiziano-tone.h"

#define DEFOG_ROWS		10
#define DEFOG_COLS		20
#define DEFOG_BLOCKS		(DEFOG_ROWS * DEFOG_COLS)
#define DEFOG_POINTS		5		/* of the curves below */

#define DEFOG_IRQ		21
#define DEFOG_EVENT		3
#define DEFOG_STAT_SIZE		0x1000		/* one of the four statistics buffers */

#define DEFOG_REG_ROWS		0x1300		/* where the blocks' rows start */
#define DEFOG_REG_COLS		0x1320
#define DEFOG_REG_CENT3		0x1350
#define DEFOG_REG_CENT5		0x1380
#define DEFOG_REG_WEI02		0x13c0
#define DEFOG_REG_WEI20		0x13e0
#define DEFOG_REG_WEI21		0x1400
#define DEFOG_REG_WEI12		0x1420
#define DEFOG_REG_WEI22		0x1440
#define DEFOG_REG_CT_PAR	0x1480
#define DEFOG_REG_COL_CT	0x1490
#define DEFOG_REG_DARK_CT	0x14a0
#define DEFOG_REG_OVER_EXPO	0x14b0
#define DEFOG_REG_DARK_SPE	0x14c0
#define DEFOG_REG_STAT_ADDR	0x1500
#define DEFOG_REG_BLOCKS	0x9000

/* defog_fpga_para; param_defog_soft_ct_par_array has those from FPGA_AIR_MAX on */
enum {
	FPGA_WIDTH,
	FPGA_HEIGHT,
	FPGA_AIR_MAX,
	FPGA_AIR_MIN,
	FPGA_DETAIL_RATIO,
	FPGA_DETAIL_ADD,		/* to the transmission of a block with little detail */
	FPGA_COLOR_RATIO,
	FPGA_AIR,			/* air light, 512 is the block's mean */
	FPGA_NUM,
};
#define SOFT_CT_NUM		(FPGA_NUM - FPGA_AIR_MAX)

/* tuning parameters */
u32 param_defog_weightlut20[32], param_defog_weightlut02[32],
	param_defog_weightlut12[32], param_defog_weightlut22[32],
	param_defog_weightlut21[32], param_defog_ct_par_array[4],
	param_defog_dark_ct_array[14], param_defog_over_expo_w_array[11],
	param_defog_dark_spe_w_array[11], param_defog_col_ct_array[14],
	param_defog_cent3_w_dis_array[24], param_defog_cent5_w_dis_array[31];
/* curves: x of each point, then y */
u32 param_defog_blk_trans_array[2 * DEFOG_POINTS],
	param_defog_detail_ct_array[2 * DEFOG_POINTS],
	param_defog_col_var_array[2 * DEFOG_POINTS];
u32 param_defog_soft_ct_par_array[SOFT_CT_NUM];
/* over the exposure value: the curve of the transmission, and FPGA_AIR */
u32 defog_ev_list[9], defog_trsy0_list[9], defog_trsy1_list[9],
	defog_trsy2_list[9], defog_trsy3_list[9], defog_trsy4_list[9],
	defog_rgbra_list[9];

/* the statistics */
u32 defog_meam_block_r[DEFOG_BLOCKS], defog_meam_block_g[DEFOG_BLOCKS],
	defog_meam_block_b[DEFOG_BLOCKS], defog_meam_block_y[DEFOG_BLOCKS],
	defog_detial_block[DEFOG_BLOCKS], defog_variance_block[DEFOG_BLOCKS];

/* the parameters in use */
u32 defog_defog_block_t_x[DEFOG_POINTS], defog_defog_block_t_y[DEFOG_POINTS];
u32 defog_detail_x[DEFOG_POINTS] = { 255, 240, 200, 170, 100 };
u32 defog_detail_y[DEFOG_POINTS] = { 100, 100, 83, 40, 0 };
u32 defog_color_var_x[DEFOG_POINTS] = { 0, 10, 20, 30, 40 };
u32 defog_color_var_y[DEFOG_POINTS] = { 0, 10, 20, 50, 90 };
u32 defog_fpga_para[FPGA_NUM] = { 1920, 1080, 240, 160, 3, 0, 0, 1024 };

/* the result */
u32 defog_block_transmit_t[DEFOG_BLOCKS] = { [0 ... DEFOG_BLOCKS - 1] = 230 };
u32 defog_block_air_light_r[DEFOG_BLOCKS] = { [0 ... DEFOG_BLOCKS - 1] = 200 };
u32 defog_block_air_light_g[DEFOG_BLOCKS] = { [0 ... DEFOG_BLOCKS - 1] = 200 };
u32 defog_block_air_light_b[DEFOG_BLOCKS] = { [0 ... DEFOG_BLOCKS - 1] = 200 };

struct tiziano_defog TizianoDefogStructMe;

static int ev_changed;
static u32 ev_now;

static const struct tiz_param defog_param[] = {
	TIZ_PARAM(param_defog_weightlut20),
	TIZ_PARAM(param_defog_weightlut02),
	TIZ_PARAM(param_defog_weightlut12),
	TIZ_PARAM(param_defog_weightlut22),
	TIZ_PARAM(param_defog_weightlut21),
	TIZ_PARAM(param_defog_ct_par_array),
	TIZ_PARAM(param_defog_dark_ct_array),
	TIZ_PARAM(param_defog_over_expo_w_array),
	TIZ_PARAM(param_defog_dark_spe_w_array),
	TIZ_PARAM(param_defog_col_ct_array),
	TIZ_PARAM(param_defog_cent3_w_dis_array),
	TIZ_PARAM(param_defog_cent5_w_dis_array),
	TIZ_PARAM(param_defog_blk_trans_array),
	TIZ_PARAM(param_defog_detail_ct_array),
	TIZ_PARAM(param_defog_col_var_array),
	TIZ_PARAM(param_defog_soft_ct_par_array),
	TIZ_PARAM(defog_ev_list),
	TIZ_PARAM(defog_trsy0_list),
	TIZ_PARAM(defog_trsy1_list),
	TIZ_PARAM(defog_trsy2_list),
	TIZ_PARAM(defog_trsy3_list),
	TIZ_PARAM(defog_trsy4_list),
	TIZ_PARAM_APPLY(defog_rgbra_list),
};

static const struct tiz_module defog_module = {
	.name = "defog",
	.first_id = TISP_ID_defog_weightlut20,
	.offset = offsetof(struct tisp_tparams, cur.defog_weightlut20),
	.param = defog_param,
	.param_num = ARRAY_SIZE(defog_param),
};

/* ---- the algorithm ---- */

/* y0 + (y1 - y0) * (x - x0) / (x1 - x0) with 10 fraction bits; x can be left of x0 */
static int defog_line(int x, int x0, int x1, int y0, int y1)
{
	u32 slope;
	int dy;

	if (x1 <= x0)
		return y0;

	slope = fix_point_div_32(10, abs(y1 - y0) << 10, (x1 - x0) << 10);
	dy = (int)fix_point_mult2_32(10, slope, (x - x0) << 10) >> 10;

	return y1 > y0 ? y0 + dy : y0 - dy;
}

/* a curve with rising x; beyond the last point it stays at its y */
static int defog_curve(int v, const int *x, const int *y)
{
	int i;

	for (i = 1; i < DEFOG_POINTS; i++)
		if (v < x[i])
			return defog_line(v, x[i - 1], x[i], y[i - 1], y[i]);

	return y[DEFOG_POINTS - 1];
}

/*
 * A curve with falling x; the first and the last segment go on beyond their
 * ends.  In a segment without length the result is that of the last block.
 */
static int defog_curve_falling(int v, const int *x, const int *y, int last)
{
	int i;

	for (i = 1; i < DEFOG_POINTS - 1; i++)
		if (v > x[i])
			break;

	if (x[i] >= x[i - 1])
		return last;

	return defog_line(v, x[i], x[i - 1], y[i], y[i - 1]);
}

static u32 defog_air_light(const int *para, int mean)
{
	int air = (para[FPGA_AIR] * mean) >> 9;

	if (air > para[FPGA_AIR_MAX])
		return para[FPGA_AIR_MAX];

	return max(air, para[FPGA_AIR_MIN]);
}

/* the mean of a block, from the sum over a part of its pixels */
static inline int defog_mean(u32 sum, int shift, int size)
{
	return (int)(sum << shift) / size;
}

void Tiziano_defog_fpga(struct tiziano_defog d)
{
	const int *para = d.para;
	int size = para[FPGA_WIDTH] * para[FPGA_HEIGHT] / DEFOG_BLOCKS;
	int mean_y, haze, detail = 0, add, transmit;
	int i;

	for (i = 0; i < DEFOG_BLOCKS; i++) {
		mean_y = defog_mean(d.mean_y[i], 2, size);

		haze = mean_y < d.block_t_x[0] ? d.block_t_y[0] :
			defog_curve(mean_y, d.block_t_x, d.block_t_y);
		/* percent to 0 ... 255 */
		haze = fix_point_div_32(10, haze << 10, 100 << 10);
		haze = fix_point_mult2_32(10, haze, 255 << 10);
		haze = (int)fix_point_add_32(10, haze, 1 << 9) >> 10;

		detail = defog_curve_falling(mean_y, d.detail_x, d.detail_y, detail);
		add = fix_point_mult2_32(10, detail << 10,
					 para[FPGA_DETAIL_RATIO] << 10);
		add = defog_mean(d.detail[i], 3, size) < add >> 10 ?
			para[FPGA_DETAIL_ADD] : 0;

		transmit = para[FPGA_COLOR_RATIO] *
			defog_curve(defog_mean(d.variance[i], 4, size),
				    d.color_var_x, d.color_var_y) + haze + add;
		d.transmit_t[i] = min(transmit, 255);

		d.air_light_r[i] = defog_air_light(para,
				defog_mean(d.mean_r[i], 2, size));
		d.air_light_g[i] = defog_air_light(para,
				defog_mean(d.mean_g[i], 2, size));
		d.air_light_b[i] = defog_air_light(para,
				defog_mean(d.mean_b[i], 2, size));
	}
}

static void defog_write_blocks(void)
{
	int i;

	for (i = 0; i < DEFOG_BLOCKS; i++)
		system_reg_write(DEFOG_REG_BLOCKS + i * 4,
				defog_block_transmit_t[i] |
				defog_block_air_light_b[i] << 8 |
				defog_block_air_light_g[i] << 16 |
				defog_block_air_light_r[i] << 24);
}

/* what depends on the exposure */
static void defog_apply_ev(void)
{
	static const struct {
		const u32 *list;
		u32 *now;
		u32 *param;
	} ev[] = {
		{ defog_rgbra_list, &defog_fpga_para[FPGA_AIR],
		  &param_defog_soft_ct_par_array[SOFT_CT_NUM - 1] },
		{ defog_trsy0_list, &defog_defog_block_t_y[0],
		  &param_defog_blk_trans_array[DEFOG_POINTS] },
		{ defog_trsy1_list, &defog_defog_block_t_y[1],
		  &param_defog_blk_trans_array[DEFOG_POINTS + 1] },
		{ defog_trsy2_list, &defog_defog_block_t_y[2],
		  &param_defog_blk_trans_array[DEFOG_POINTS + 2] },
		{ defog_trsy3_list, &defog_defog_block_t_y[3],
		  &param_defog_blk_trans_array[DEFOG_POINTS + 3] },
		{ defog_trsy4_list, &defog_defog_block_t_y[4],
		  &param_defog_blk_trans_array[DEFOG_POINTS + 4] },
	};
	const u32 *x = defog_ev_list;
	const u32 *y;
	int i, n;

	for (n = 0; n < ARRAY_SIZE(defog_ev_list); n++)
		if (ev_now <= x[n])
			break;

	for (i = 0; i < ARRAY_SIZE(ev); i++) {
		y = ev[i].list;
		if (n == 0)
			*ev[i].now = y[0];
		else if (n == ARRAY_SIZE(defog_ev_list))
			*ev[i].now = y[n - 1];
		else
			*ev[i].now = tone_interpolate(ev_now, x[n - 1], x[n],
						      y[n - 1], y[n]);
		*ev[i].param = *ev[i].now;
	}
}

int tiziano_defog_algorithm(void)
{
	if (ev_changed == 1) {
		ev_changed = 0;
		defog_apply_ev();
	}

	TizianoDefogStructMe = (struct tiziano_defog) {
		.mean_r = defog_meam_block_r,
		.mean_g = defog_meam_block_g,
		.mean_b = defog_meam_block_b,
		.mean_y = defog_meam_block_y,
		.detail = defog_detial_block,
		.variance = defog_variance_block,
		.block_t_x = (int *)defog_defog_block_t_x,
		.block_t_y = (int *)defog_defog_block_t_y,
		.detail_x = (int *)defog_detail_x,
		.detail_y = (int *)defog_detail_y,
		.color_var_x = (int *)defog_color_var_x,
		.color_var_y = (int *)defog_color_var_y,
		.para = (int *)defog_fpga_para,
		.transmit_t = defog_block_transmit_t,
		.air_light_r = defog_block_air_light_r,
		.air_light_g = defog_block_air_light_g,
		.air_light_b = defog_block_air_light_b,
	};
	Tiziano_defog_fpga(TizianoDefogStructMe);
	defog_write_blocks();

	return 0;
}

int tisp_defog_process(void)
{
	tiziano_defog_algorithm();

	return 0;
}

int tisp_defog_ev_update(u64 ev)
{
	ev_changed = 1;
	ev_now = ev >> 10;

	return 0;
}

/* ---- the statistics ---- */

/*
 * Each block has six 21 bit values in 128 bits, bit 63 is in between; the
 * hardware writes the blocks column by column.
 */
void tiziano_defog_get_data(const u32 *buf)
{
	int i, n;

	buf += 2;
	for (i = 0; i < DEFOG_BLOCKS; i++, buf += 4) {
		n = i % DEFOG_COLS * DEFOG_ROWS + i / DEFOG_COLS;
		defog_meam_block_b[n] = buf[0] & 0x1fffff;
		defog_meam_block_g[n] = (buf[1] & 0x3ff) << 11 | buf[0] >> 21;
		defog_meam_block_r[n] = buf[1] >> 10 & 0x1fffff;
		defog_meam_block_y[n] = (buf[1] >> 31) << 20 | buf[3] >> 12;
		defog_detial_block[n] = buf[2] & 0x1fffff;
		defog_variance_block[n] = (buf[3] & 0xfff) << 11 | buf[2] >> 21;
	}
}

int tiziano_defog_interrupt_static(void)
{
	struct tisp_event event = { .id = DEFOG_EVENT };
	u32 addr = system_reg_read(DEFOG_REG_STAT_ADDR);
	int i;

	for (i = 0; i < 4; i++) {
		if (addr == tispinfo.defog.paddr + i * DEFOG_STAT_SIZE) {
			void *buf = tispinfo.defog.vaddr + i * DEFOG_STAT_SIZE;

			private_dma_cache_sync(NULL, buf, DEFOG_STAT_SIZE,
					       DMA_BIDIRECTIONAL);
			tiziano_defog_get_data(buf);
		}
	}
	tisp_event_push(&event);

	return 1;
}

/* ---- set-up ---- */

/* two curves of five points; the last points share a register */
static void defog_write_ct(u32 reg, const u32 *p)
{
	tiz_write_curve(reg, p, 4, 8, 1);
	tiz_write_curve(reg + 0x4, p + 5, 4, 8, 1);
	system_reg_write(reg + 0x8, p[4] | p[9] << 16);
	tiz_write_curve(reg + 0xc, p + 10, 4, 8, 1);
}

int tiziano_defog_params_init(void)
{
	tiz_write_curve(DEFOG_REG_CENT3, param_defog_cent3_w_dis_array, 24, 16, 1);
	tiz_write_curve(DEFOG_REG_CENT5, param_defog_cent5_w_dis_array, 31, 16, 1);
	tiz_write_curve(DEFOG_REG_WEI02, param_defog_weightlut02, 32, 5, 1);
	tiz_write_curve(DEFOG_REG_WEI20, param_defog_weightlut20, 32, 5, 1);
	tiz_write_curve(DEFOG_REG_WEI21, param_defog_weightlut21, 32, 5, 1);
	tiz_write_curve(DEFOG_REG_WEI12, param_defog_weightlut12, 32, 5, 1);
	tiz_write_curve(DEFOG_REG_WEI22, param_defog_weightlut22, 32, 5, 1);
	defog_write_ct(DEFOG_REG_COL_CT, param_defog_col_ct_array);
	defog_write_ct(DEFOG_REG_DARK_CT, param_defog_dark_ct_array);
	tiz_write_curve(DEFOG_REG_OVER_EXPO, param_defog_over_expo_w_array, 11, 8, 1);
	tiz_write_curve(DEFOG_REG_DARK_SPE, param_defog_dark_spe_w_array, 11, 8, 1);
	tiz_write_curve(DEFOG_REG_CT_PAR, param_defog_ct_par_array, 4, 8, 1);
	defog_write_blocks();

	memcpy(defog_defog_block_t_x, param_defog_blk_trans_array,
	       sizeof(defog_defog_block_t_x));
	memcpy(defog_defog_block_t_y, param_defog_blk_trans_array + DEFOG_POINTS,
	       sizeof(defog_defog_block_t_y));
	memcpy(defog_detail_x, param_defog_detail_ct_array, sizeof(defog_detail_x));
	memcpy(defog_detail_y, param_defog_detail_ct_array + DEFOG_POINTS,
	       sizeof(defog_detail_y));
	memcpy(defog_color_var_x, param_defog_col_var_array,
	       sizeof(defog_color_var_x));
	memcpy(defog_color_var_y, param_defog_col_var_array + DEFOG_POINTS,
	       sizeof(defog_color_var_y));
	memcpy(defog_fpga_para + FPGA_AIR_MAX, param_defog_soft_ct_par_array,
	       sizeof(param_defog_soft_ct_par_array));

	return 0;
}

int tiziano_defog_params_refresh(void)
{
	tiz_param_load(&defog_module);

	return 0;
}

int tiziano_defog_dn_params_refresh(void)
{
	tiziano_defog_params_refresh();
	tiziano_defog_params_init();

	return 0;
}

/* where each of n blocks starts, two per register, and then the end of the last one */
static void defog_write_grid(u32 reg, int n, u32 size)
{
	u32 block = size / n;
	int i;

	for (i = 0; i < n; i += 2) {
		system_reg_write(reg, block * i | block * (i + 1) << 16);
		reg += 4;
	}
	system_reg_write(reg, size);
}

int tiziano_defog_init(u32 width, u32 height)
{
	defog_fpga_para[FPGA_WIDTH] = width;
	defog_fpga_para[FPGA_HEIGHT] = height;

	tiziano_defog_params_refresh();
	defog_write_grid(DEFOG_REG_ROWS, DEFOG_ROWS, height);
	defog_write_grid(DEFOG_REG_COLS, DEFOG_COLS, width);
	tiziano_defog_params_init();

	system_irq_func_set(DEFOG_IRQ, tiziano_defog_interrupt_static);
	tisp_event_set_cb(DEFOG_EVENT, tisp_defog_process);

	return 0;
}

int tisp_defog_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&defog_module, id, buf, size);
}

int tisp_defog_param_array_set(int id, void *buf, int *size)
{
	int apply = tiz_param_set(&defog_module, id, buf);

	if (apply < 0)
		return -1;
	if (apply)
		tiziano_defog_params_init();

	return 0;
}
