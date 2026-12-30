/*
 * Defog: the brightness of the haze (the air light) and how much of the picture comes
 * through it (the transmission), for 18 x 10 blocks of the picture.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"
#include "tiziano-api.h"
#include "tiziano-table.h"

#define DEFOG_IRQ(dev)		((dev) * TISP_SEC_IRQ + 10)
#define DEFOG_EVENT		3

#define DEFOG_REG_FIRST		0xc000
#define DEFOG_TRIG		0xc004
#define DEFOG_TRIG_SIZE		0x3
#define DEFOG_TRIG_PARAM	0xf
#define DEFOG_BLOCK_SIZE	0xc008
#define DEFOG_BLOCK_REST	0xc00c
#define DEFOG_CTRL		0xc010
#define DEFOG_WEIGHTS3		0xc020	/* the weights of the blocks around, up to 0xc12c */
#define DEFOG_WEIGHTS5		0xc050
#define DEFOG_WEIGHTS_LUT	0xc090
#define DEFOG_CURVE0		0xc130
#define DEFOG_CURVE1		0xc150
#define DEFOG_RANGE		0xc170
#define DEFOG_CURVE2		0xc194
#define DEFOG_TABLES		0xc1b4
#define DEFOG_GAIN		0xc22c
#define DEFOG_STAT_SHIFT	0xc284
#define DEFOG_STAT_MODE		0xc28c
#define DEFOG_STAT_BUF(i)	(0xc290 + (i) * 4)
#define DEFOG_LEVEL		0xc2a0
#define DEFOG_BLOCKS_VALID	0xc2ac	/* 0 while the memory is written */
#define DEFOG_STAT_ADDR		0xc2b4	/* the buffer with the last statistics */
#define DEFOG_REG_LAST		0xc31c
#define DEFOG_VERSION		0x32c

/* the memory for the results */
#define DEFOG_RAM		0x500a0
#define DEFOG_RAM_DATA		0x500a4

#define DEFOG_ROWS		10
#define DEFOG_COLS		18
#define DEFOG_BLOCKS		(DEFOG_ROWS * DEFOG_COLS)

#define DEFOG_STAT_BUFS		4
#define DEFOG_STAT_SIZE		0x800
#define DEFOG_STAT_HEAD		8
#define DEFOG_STAT_COUNT	0x1fffff

#define DEFOG_EV_POINTS		9
#define DEFOG_NODES		5
#define DEFOG_WEIGHTS3_NUM	24
#define DEFOG_WEIGHTS5_NUM	31
#define DEFOG_LEVELS		63	/* of the distance from the picture's centre */
#define DEFOG_LUTS		5
#define DEFOG_LUT_SIZE		32
#define DEFOG_TABLE_NUM		6
#define DEFOG_TABLE_SIZE	17

#define DEFOG_UNITY		128	/* strengths; what is above goes towards the maximum */
#define DEFOG_ZOOM_DEFAULT	128

/* the parameters as in the tuning file */
struct defog_tuning {
	u32 ev;			/* that trans[] belongs to */
	/* the weights depend on the size of the picture and the zoom */
	u16 w3[DEFOG_WEIGHTS3_NUM];
	u16 w5[DEFOG_WEIGHTS5_NUM];
	u8 simple;		/* 0x072: from the luma alone, for tests */
	u8 common;		/* one air light for all colours */
	u8 air_min;
	u8 air_max;
	u8 simple_strength;
	u8 motion_en;		/* less effect where the picture has changed */
	u8 motion_noise;	/* .4 */
	u8 motion_low;		/* no change up to here, .2 */
	u8 motion_high;		/* and nothing but change from here on, .6 */
	u8 smooth_en;
	u8 air_curve[17];
	u8 motion_filter[9];
	u8 smooth_filter[25];
	u8 node[DEFOG_NODES];	/* 0x0af: the transmission's curve over the luma */
	u8 trans[DEFOG_NODES];
	u8 ctrl1;
	u8 ctrl2;
	u8 curve0[32];
	u8 curve1[32];
	u8 ctrl3;
	u8 curve2[32];
	u8 gain_strength;	/* 0x11c */
	u8 gain[32];
	u8 low_strength;
	u8 low[17];
	u8 high_strength;
	u8 high[17];
	u8 table_strength[DEFOG_TABLE_NUM];
	u8 table[DEFOG_TABLE_NUM][DEFOG_TABLE_SIZE];
	u8 zoom;		/* 0x1cd */
	u8 lut[DEFOG_LUTS][DEFOG_LUT_SIZE];
	u8 manual;		/* 0x26e: ev is the user's */
	u8 level;
	u16 width;		/* that the weights are for */
	u16 height;
	u8 reserved[16];
	u32 ev_list[DEFOG_EV_POINTS];
	u8 strength[DEFOG_NODES][DEFOG_EV_POINTS];
	u8 reserved1[3];
};

/* a whole set from the file has the exposures and strengths for WDR too */
struct defog_tuning_set {
	struct defog_tuning linear;
	u32 ev_list_wdr[DEFOG_EV_POINTS];
	u8 strength_wdr[DEFOG_NODES][DEFOG_EV_POINTS];
};
#define DEFOG_TUNING_SET	0x16be4	/* its place in a set */

/* these registers' values with the strengths applied */
struct defog_regs {
	u32 range[17];
	u8 gain[32];
	u8 table[DEFOG_TABLE_NUM][DEFOG_TABLE_SIZE];
};

enum defog_colour {
	DEFOG_R,
	DEFOG_G,
	DEFOG_B,
	DEFOG_COLOURS,
};

/* defog_state.known: which look-up tables have an entry for a value */
#define DEFOG_KNOWN_AIR		0x01
#define DEFOG_KNOWN_TRANS	0x10

struct defog_state {
	u32 stat[DEFOG_COLOURS][DEFOG_ROWS][DEFOG_COLS];	/* sums, from the interrupt */
	s32 norm[4];		/* 2^31 / pixels of a block: large, high, wide, small */
	u8 rest_rows;		/* so many rows and columns are 2 lines (pixels) larger */
	u8 rest_cols;
	u8 stat_shift;		/* what the hardware has left out of the sums */
	u8 luma[DEFOG_ROWS][DEFOG_COLS];
	s16 diff[DEFOG_ROWS][DEFOG_COLS];	/* of the luma to the last picture's */
	u8 motion[DEFOG_BLOCKS];
	u8 air[DEFOG_COLOURS][DEFOG_BLOCKS];
	u8 trans[DEFOG_BLOCKS];
	u8 known[256];
	u8 air_lut[256];
	u8 trans_lut[256];
};

/* a device */
struct defog_info {
	struct defog_tuning *tuning;
	struct defog_state *state;
	struct defog_regs *regs;
	void *stat;		/* the hardware's buffers, DEFOG_STAT_BUFS */
	dma_addr_t stat_addr;
	u32 width;
	u32 height;
	u32 ev;
	int wdr_en;
	u32 frames;
	int day;		/* which set of the tuning file is used */
	u8 zoom;		/* that the weights are for */
};
static struct defog_info *defog_info[COLOUR_DEV_NUM];

/* ---- filters over the blocks ---- */

/* 1 if both are the same */
int dfg_array_cmp(const u8 *a, const u8 *b, int num)
{
	int i;

	for (i = 0; i < num; i++)
		if (a[i] != b[i])
			return 0;

	return 1;
}

/* the largest of 3 x 3 blocks; out may be in */
void tisp_defog_max_filter(const u8 *in, u8 *out)
{
	u8 tmp[DEFOG_BLOCKS], *p = tmp, m;
	int row, col, r, c;

	for (row = 0; row < DEFOG_ROWS; row++) {
		for (col = 0; col < DEFOG_COLS; col++) {
			m = 0;
			for (r = max(row - 1, 0); r <= min(row + 1, DEFOG_ROWS - 1); r++)
				for (c = max(col - 1, 0); c <= min(col + 1, DEFOG_COLS - 1); c++)
					m = max(m, in[r * DEFOG_COLS + c]);
			*p++ = m;
		}
	}
	memcpy(out, tmp, sizeof(tmp));
}

/* the weighted mean of the blocks up to "radius" away */
static void defog_mean_filter(const u8 *in, u8 *out, const u8 *weight, int radius)
{
	u8 tmp[DEFOG_BLOCKS], *p = tmp;
	int row, col, r, c, w;
	u32 sum, weights;

	for (row = 0; row < DEFOG_ROWS; row++) {
		for (col = 0; col < DEFOG_COLS; col++) {
			sum = 0;
			weights = 0;
			for (r = max(row - radius, 0); r <= min(row + radius, DEFOG_ROWS - 1); r++) {
				for (c = max(col - radius, 0);
				     c <= min(col + radius, DEFOG_COLS - 1); c++) {
					w = weight[(r - row + radius) * (2 * radius + 1) +
						   c - col + radius];
					weights += w;
					sum += w * in[r * DEFOG_COLS + c];
				}
			}
			*p++ = (sum + (weights >> 1)) / weights;
		}
	}
	memcpy(out, tmp, sizeof(tmp));
}

void tisp_defog_img_filter9(const u8 *in, u8 *out, const u8 *weight)
{
	defog_mean_filter(in, out, weight, 1);
}

void tisp_defog_img_filter25(const u8 *in, u8 *out, const u8 *weight)
{
	defog_mean_filter(in, out, weight, 2);
}

/* ---- the weights ---- */

/* pairs of a pixel's level and that of the one at the same place in another block */
struct defog_pairs {
	u32 num[DEFOG_LUT_SIZE];
	u32 sum[DEFOG_LUT_SIZE];
};

static void defog_add_pair(struct defog_pairs *p, int level, int other)
{
	p->num[level]++;
	p->sum[level] += other;
}

/* the mean of the other's level for each level, never falling */
void defog_wei_interpcot(const struct defog_pairs *p, u8 *lut)
{
	int i;

	for (i = 0; i < DEFOG_LUT_SIZE; i++) {
		lut[i] = p->num[i] ? min_t(u32, (p->sum[i] + (p->num[i] >> 1)) / p->num[i],
					   DEFOG_LUT_SIZE - 1) : 0;
		if (i && lut[i] < lut[i - 1])
			lut[i] = lut[i - 1];
	}
}

/* limit the last weight and keep the order */
static void defog_limit_weights(u16 *w, int num, u16 limit)
{
	int i;

	if (w[num - 1] <= limit)
		return;
	w[num - 1] = limit;
	for (i = num - 2; i > 0 && w[i] >= w[i + 1]; i--)
		w[i] = w[i + 1] - 1;
}

/* a weight falls with the distance: DEFOG_LEVELS in the centre, 0 outside */
static int defog_level(const u16 *dist, int y, int x)
{
	u32 d = (y * y + x * x + 0x20) >> 6;
	int i;

	for (i = 0; i < DEFOG_LEVELS; i++)
		if (d < dist[i])
			break;

	return DEFOG_LEVELS - i;
}

/* makes the weights for a picture's size and zoom; if there is no memory they stay */
void defog_count_weight35abc(u32 height, u32 width, u32 zoom, u16 *w3, u16 *w5,
			     u8 *lut0, u8 *lut1, u8 *lut2, u8 *lut3, u8 *lut4)
{
	u8 *lut[DEFOG_LUTS] = { lut0, lut1, lut2, lut3, lut4 };
	static const u16 w3_base[DEFOG_WEIGHTS3_NUM] = {
		255, 521, 799, 1090, 1395, 1717, 2057, 2417, 2799, 3207, 3643, 4114,
		4624, 5180, 5792, 6471, 7237, 8111, 9133, 10359, 11896, 13953, 17075, 23792,
	};
	static const u16 dist_base[DEFOG_LEVELS] = {
		133, 269, 407, 547, 689, 834, 982, 1132, 1285, 1440, 1599, 1761,
		1926, 2094, 2266, 2442, 2621, 2804, 2991, 3183, 3379, 3580, 3785, 3996,
		4213, 4435, 4663, 4898, 5140, 5389, 5645, 5910, 6183, 6465, 6758, 7061,
		7375, 7702, 8042, 8397, 8767, 9155, 9562, 9989, 10440, 10916, 11421, 11959,
		12534, 13152, 13819, 14544, 15338, 16216, 17197, 18130, 19595, 21114, 22974, 25371,
		28750, 34526, 40368,
	};
	int rows = (height + 5) / 10, cols = (width + 9) / 18, row, col, y, x, i;
	u32 scale = (((height * width + 1012) / 2025) * zoom + 0x40) >> 7;
	int here, right, below;
	struct {
		u16 dist[DEFOG_LEVELS];
		struct defog_pairs pairs[DEFOG_LUTS];
	} *work;
	const u16 *dist;

	work = private_kmalloc(sizeof(*work), GFP_KERNEL);
	if (!work) {
		isp_printf(ISP_ERROR_LEVEL, "%s: no memory\n", __func__);
		return;
	}
	memset(work, 0, sizeof(*work));
	dist = work->dist;

	for (i = 0; i < DEFOG_WEIGHTS3_NUM; i++)
		w3[i] = (w3_base[i] * scale + 0x2000) >> 14;
	for (i = 0; i < DEFOG_LEVELS; i++)
		work->dist[i] = (dist_base[i] * scale + 0x1000) >> 13;
	for (i = 0; i < DEFOG_WEIGHTS5_NUM; i++)
		w5[i] = dist[i * 2 + 1];
	defog_limit_weights(w3, DEFOG_WEIGHTS3_NUM, 0x1fff);
	defog_limit_weights(w5, DEFOG_WEIGHTS5_NUM, 0x3fff);

	/* y and x are in half pixels, from the centre of the area to a corner block's pixels */
	for (row = 0, y = rows * 5 - 1; row < rows; row++, y -= 2) {
		for (col = 0, x = cols * 5 - 1; col < cols; col++, x -= 2) {
			here = defog_level(dist, y - 2 * rows, x - 2 * cols);
			right = defog_level(dist, y - 2 * rows, x - 4 * cols);
			below = defog_level(dist, y - 4 * rows, x - 2 * cols);
			defog_add_pair(&work->pairs[0], here >> 1, defog_level(dist, y, x));
			defog_add_pair(&work->pairs[1], (here + right) >> 2,
				       defog_level(dist, y, x - 2 * cols));
			defog_add_pair(&work->pairs[2], (here + below) >> 2,
				       defog_level(dist, y - 2 * rows, x));
			defog_add_pair(&work->pairs[3], right >> 1,
				       defog_level(dist, y, x - 4 * cols));
			defog_add_pair(&work->pairs[4], below >> 1,
				       defog_level(dist, y - 4 * rows, x));
		}
	}
	for (i = 0; i < DEFOG_LUTS; i++)
		defog_wei_interpcot(&work->pairs[i], lut[i]);
	private_kfree(work);
}

/* ---- the transmission's strength ---- */

/* the curve of the transmission for an exposure value */
void tisp_defog_interp_trans_k(u32 ev, const u32 *ev_list,
			       const u8 (*strength)[DEFOG_EV_POINTS], u8 *trans)
{
	u32 below, above;
	int i, k;

	for (i = 0; i < DEFOG_EV_POINTS; i++)
		if (ev < ev_list[i])
			break;
	if (i == 0 || i == DEFOG_EV_POINTS) {
		for (k = 0; k < DEFOG_NODES; k++)
			trans[k] = strength[k][i ? i - 1 : 0];
		return;
	}
	below = ev - ev_list[i - 1];
	above = ev_list[i] - ev;
	for (k = 0; k < DEFOG_NODES; k++)
		trans[k] = (strength[k][i - 1] * above + strength[k][i] * below +
			    ((below + above) >> 1)) / (below + above);
}

/* tuning->trans for tuning->ev */
static void defog_interp_trans(struct defog_tuning *t)
{
	tisp_defog_interp_trans_k(t->ev, t->ev_list, (const u8 (*)[DEFOG_EV_POINTS])t->strength,
				  t->trans);
}

/* takes over the current exposure value */
static void defog_set_ev(struct defog_info *info)
{
	u8 last[DEFOG_NODES];
	int i;

	memcpy(last, info->tuning->trans, sizeof(last));
	info->tuning->ev = info->ev;
	defog_interp_trans(info->tuning);
	if (dfg_array_cmp(last, info->tuning->trans, DEFOG_NODES))
		return;
	/* only of values below 180 */
	for (i = 0; i < DEFOG_BLOCKS; i++)
		info->state->known[i] &= 0xf;
}

void tisp_defog_update_trans_k(int dev)
{
	struct defog_info *info = defog_info[dev];

	if (!info->tuning->manual && info->tuning->ev != info->ev)
		defog_set_ev(info);
}

int tisp_defog_ev_update(int dev, u64 ev)
{
	u32 now = min_t(u64, ev >> 10, 0xffffffff);

	if (defog_info[dev]->ev != now) {
		defog_info[dev]->ev = now;
		tisp_defog_update_trans_k(dev);
	}

	return 0;
}

/* scales the strengths: DEFOG_UNITY leaves them, 0 gives 0 and 255 the maximum */
void tisp_defog_strength_itp(u8 ratio, const u8 *in, u8 *out)
{
	int i;

	for (i = 0; i < DEFOG_EV_POINTS; i++) {
		if (ratio < DEFOG_UNITY)
			out[i] = in[i] * ratio >> 7;
		else if (ratio == DEFOG_UNITY)
			out[i] = in[i];
		else
			out[i] = 255 - ((255 - in[i]) * (255 - ratio) >> 7);
	}
}

/* the user's ratio changed */
void tisp_s_defog_ratio(int dev)
{
	const struct tisp_tuning_attr *attr = tisp_get_tuning();
	const struct tisp_ratio *user = attr ? &attr->ratio[dev].ratio[TISP_RATIO_DEFOG] : NULL;
	u8 ratio = user && user->enable ? user->ratio : DEFOG_UNITY;
	struct defog_info *info = defog_info[dev];
	const u8 *file = (const u8 *)(info->day ? tparams_day[dev] : tparams_night[dev]);
	const struct defog_tuning_set *set = (const void *)(file + DEFOG_TUNING_SET);
	int i;

	for (i = 0; i < DEFOG_NODES; i++)
		tisp_defog_strength_itp(ratio, info->wdr_en ? set->strength_wdr[i] :
					set->linear.strength[i], info->tuning->strength[i]);
	if (!info->tuning->manual)
		defog_set_ev(info);
}

int tisp_defog_api_set_strength(void)
{
	return 0;
}

int tisp_defog_api_get_strength(void)
{
	return 0;
}

/* ---- registers ---- */

/* bytes, four in a register, each with the bits of "mask" */
static void defog_write8(u32 reg, const u8 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i += 4)
		system_reg_write(reg + i, (i + 4 <= num ? tiz_pack8(v + i) : v[i]) &
				 mask * 0x01010101);
}

/* the same for pairs of 16 bits; an odd last one is alone */
static void defog_write16(u32 reg, const u16 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i += 2)
		system_reg_write(reg + i * 2, tiz_pack16(v[i], i + 1 < num ? v[i + 1] : 0) &
				 mask * 0x00010001);
}

/* the weights */
void tisp_defog_write_reg_para1(int dev)
{
	const struct defog_tuning *t = defog_info[dev]->tuning;

	defog_write16(DEFOG_WEIGHTS3, t->w3, DEFOG_WEIGHTS3_NUM, 0x1fff);
	defog_write16(DEFOG_WEIGHTS5, t->w5, DEFOG_WEIGHTS5_NUM, 0x3fff);
	defog_write8(DEFOG_WEIGHTS_LUT, t->lut[0], sizeof(t->lut), 0x1f);
}

/* the parameters */
void tisp_defog_write_reg_para2(int dev)
{
	const struct defog_tuning *t = defog_info[dev]->tuning;
	const struct defog_regs *r = defog_info[dev]->regs;
	int i;

	system_reg_write(DEFOG_CTRL, (t->simple & 1) << 24 | (t->ctrl1 & 0x3f) << 16 |
			 (t->ctrl2 & 0x3f) << 8 | (t->ctrl3 & 0x3f));
	defog_write8(DEFOG_CURVE0, t->curve0, sizeof(t->curve0), 0x7f);
	defog_write8(DEFOG_CURVE1, t->curve1, sizeof(t->curve1), 0x7f);
	for (i = 0; i < 16; i += 2)
		system_reg_write(DEFOG_RANGE + i * 2, r->range[i + 1] << 16 | r->range[i]);
	system_reg_write(DEFOG_RANGE + i * 2, r->range[i]);
	defog_write8(DEFOG_CURVE2, t->curve2, sizeof(t->curve2), 0x7f);
	for (i = 0; i < DEFOG_TABLE_NUM; i++)
		defog_write8(DEFOG_TABLES + i * 0x14, r->table[i], DEFOG_TABLE_SIZE, 0x3f);
	defog_write8(DEFOG_GAIN, r->gain, sizeof(r->gain), 0x7f);
	system_reg_write(DEFOG_LEVEL, t->level & 0x1f);
	system_reg_write(DEFOG_TRIG, DEFOG_TRIG_PARAM);
}

/* the blocks' air light and transmission */
void tisp_defog_write_reg_para3(int dev)
{
	const struct defog_state *s = defog_info[dev]->state;
	int i;

	system_reg_write(DEFOG_BLOCKS_VALID, 0);
	system_reg_write(DEFOG_RAM, 0x101);
	for (i = 0; i < DEFOG_BLOCKS; i++)
		system_reg_write(DEFOG_RAM_DATA, s->air[DEFOG_R][i] | s->air[DEFOG_G][i] << 8 |
				 s->air[DEFOG_B][i] << 16 | s->trans[i] << 24);
	system_reg_write(DEFOG_RAM, (DEFOG_BLOCKS - 1) << 16 | 0x102);
	system_reg_write(DEFOG_BLOCKS_VALID, 1);
}

/* all but DEFOG_BLOCKS_VALID */
int tisp_defog_pm_get_regsize(int dev, u32 *num)
{
	*num += (DEFOG_REG_LAST - DEFOG_REG_FIRST) / 4;

	return 0;
}

int tisp_defog_pm_suspend(int dev, u32 **buf)
{
	colour_pm_save(buf, DEFOG_REG_FIRST, DEFOG_BLOCKS_VALID - 4);
	colour_pm_save(buf, DEFOG_BLOCKS_VALID + 4, DEFOG_REG_LAST);

	return 0;
}

/* the memory's contents; the registers come back by themselves */
int tisp_defog_pm_resume(int dev)
{
	tisp_defog_write_reg_para3(0);
	system_reg_write(DEFOG_BLOCKS_VALID, 1);

	return 0;
}

/* a strength of 64 leaves the value, below it goes towards 0, above towards max */
static u32 defog_scale(u8 value, u8 strength, int max)
{
	if (strength <= 64)
		return (value * strength >> 6) & max;

	return (max - ((max - value) * (128 - strength) >> 6)) & max;
}

/* applies the strengths */
void tisp_defog_update_reg_para2(int dev)
{
	const struct defog_tuning *t = defog_info[dev]->tuning;
	struct defog_regs *r = defog_info[dev]->regs;
	int i, k;

	for (i = 0; i < ARRAY_SIZE(r->range); i++)
		r->range[i] = defog_scale(t->high[i], t->high_strength, 0x7f) << 7 |
			      defog_scale(t->low[i], t->low_strength, 0x7f);
	for (k = 0; k < DEFOG_TABLE_NUM; k++)
		for (i = 0; i < DEFOG_TABLE_SIZE; i++)
			r->table[k][i] = defog_scale(t->table[k][i], t->table_strength[k], 0x3f);
	for (i = 0; i < ARRAY_SIZE(r->gain); i++)
		r->gain[i] = (t->gain[i] * t->gain_strength >> 7) & 0x7f;
}

/* ---- the blocks ---- */

/* a block's mean value of a colour */
static int defog_block_mean(const struct defog_state *s, u32 stat, s32 norm)
{
	int mean = (s64)norm * stat >> (31 - s->stat_shift);

	/* rounded by a bit of norm, not of the product */
	mean += norm >> ((30 - s->stat_shift) & 31) & 1;

	return min(mean, 255);
}

static u8 defog_air(const struct defog_tuning *t, struct defog_state *s, int value)
{
	const u8 *curve = &t->air_curve[value >> 4];
	int y;

	if (!(s->known[value] & DEFOG_KNOWN_AIR)) {
		y = (((curve[1] - curve[0]) * (value & 15) + 8) >> 4) + curve[0];
		s->air_lut[value] = (t->air_min * 0x10000 +
				     (y * (t->air_max - t->air_min) + 0x7f) * 0x101) >> 16;
		s->known[value] |= DEFOG_KNOWN_AIR;
	}

	return s->air_lut[value];
}

static u8 defog_trans(const struct defog_tuning *t, struct defog_state *s, int luma)
{
	const u8 *x = t->node, *y = t->trans;
	int i, dx;

	if (!(s->known[luma] & DEFOG_KNOWN_TRANS)) {
		for (i = 0; i < DEFOG_NODES; i++)
			if (luma < x[i])
				break;
		if (i == 0) {
			s->trans_lut[luma] = y[0];
		} else if (i == DEFOG_NODES) {
			s->trans_lut[luma] = y[DEFOG_NODES - 1];
		} else {
			dx = x[i] - x[i - 1];
			s->trans_lut[luma] = y[i - 1] + ((luma - x[i - 1]) * (y[i] - y[i - 1]) +
							 (dx >> 1)) / dx;
		}
		s->known[luma] |= DEFOG_KNOWN_TRANS;
	}

	return s->trans_lut[luma];
}

/* tuning->simple: dark blocks give green, bright ones red */
static void defog_block_simple(const struct defog_tuning *t, struct defog_state *s, int i, int luma)
{
	bool bright = luma >= 128;
	int v = bright ? 255 - luma : luma;
	int air = (v * 2 - (v * v * v >> 13)) * t->simple_strength >> 7;

	s->air[DEFOG_R][i] = bright ? air : 0;
	s->air[DEFOG_G][i] = bright ? 0 : air;
	s->trans[i] = v * t->simple_strength >> 6;
}

static void defog_block(const struct defog_tuning *t, struct defog_state *s, int row, int col)
{
	int i = row * DEFOG_COLS + col, luma, c, value[DEFOG_COLOURS];
	s32 norm = s->norm[(row < s->rest_rows ? 0 : 2) + (col < s->rest_cols ? 0 : 1)];

	for (c = 0; c < DEFOG_COLOURS; c++)
		value[c] = defog_block_mean(s, s->stat[c][row][col], norm);
	luma = (value[DEFOG_R] * 19 + value[DEFOG_G] * 38 + value[DEFOG_B] * 7) >> 6;
	s->diff[row][col] = luma - s->luma[row][col];
	s->luma[row][col] = luma;

	if (t->simple) {
		defog_block_simple(t, s, i, luma);
		return;
	}
	for (c = 0; c < DEFOG_COLOURS; c++)
		s->air[c][i] = defog_air(t, s, t->common ? luma : value[c]);
	s->trans[i] = defog_trans(t, s, luma);
}

/* how much the blocks around have changed since the last picture */
static u8 defog_block_motion(const struct defog_tuning *t, const struct defog_state *s,
			     int row, int col)
{
	int top = max(row - 2, 0), bottom = min(row + 2, DEFOG_ROWS - 1);
	int left = max(col - 2, 0), right = min(col + 2, DEFOG_COLS - 1);
	int num = (bottom - top + 1) * (right - left + 1), noise = t->motion_noise * 16;
	int low = t->motion_low * 4, high = t->motion_high * 64;
	int sum = 0, sum_abs = 0, dev, r, c;

	for (r = top; r <= bottom; r++) {
		for (c = left; c <= right; c++) {
			sum += s->diff[r][c];
			sum_abs += abs(s->diff[r][c]);
		}
	}
	/* this would be the variance, but only the last block counts */
	dev = s->diff[bottom][right] - sum / num;
	dev = (dev * dev / num + noise) * ((sum_abs << 6) / num) / noise;

	if (dev > high)
		return 255;
	if (dev < low)
		return 0;

	return (dev - low) * 256 / (high - low);
}

static void defog_motion(const struct defog_tuning *t, struct defog_state *s)
{
	int row, col, i;

	for (row = 0; row < DEFOG_ROWS; row++)
		for (col = 0; col < DEFOG_COLS; col++)
			s->motion[row * DEFOG_COLS + col] = defog_block_motion(t, s, row, col);
	tisp_defog_max_filter(s->motion, s->motion);
	tisp_defog_img_filter9(s->motion, s->motion, t->motion_filter);
	for (i = 0; i < DEFOG_BLOCKS; i++)
		if (s->motion[i])
			s->trans[i] = (256 - s->motion[i]) * s->trans[i] >> 8;
}

/* makes the blocks' values from the statistics */
static void defog_soft(const struct defog_tuning *t, struct defog_state *s, bool motion)
{
	int row, col, c;

	for (row = 0; row < DEFOG_ROWS; row++)
		for (col = 0; col < DEFOG_COLS; col++)
			defog_block(t, s, row, col);
	if (motion)
		defog_motion(t, s);
	if (t->smooth_en != 1)
		return;
	for (c = 0; c < DEFOG_COLOURS; c++) {
		if (c && t->common)
			memcpy(s->air[c], s->air[0], sizeof(s->air[c]));
		else
			tisp_defog_img_filter25(s->air[c], s->air[c], t->smooth_filter);
	}
}

void Tiziano_defog_soft(int dev, struct defog_state *s)
{
	const struct defog_info *info = defog_info[dev];

	/* the first two pictures have none before them */
	defog_soft(info->tuning, s, info->frames >= 2 && info->tuning->motion_en == 1);
}

int tisp_defog_process(int dev)
{
	tisp_defog_update_trans_k(dev);
	Tiziano_defog_soft(dev, defog_info[dev]->state);
	tisp_defog_write_reg_para3(dev);

	return 0;
}

/* ---- interrupts ---- */

/* the hardware's sums of a block: three times 21 bits */
void tisp_defog_get_data(int dev, const void *buf)
{
	struct defog_state *s = defog_info[dev]->state;
	const u32 *p = buf + DEFOG_STAT_HEAD;
	int row, col;

	for (row = 0; row < DEFOG_ROWS; row++) {
		for (col = 0; col < DEFOG_COLS; col++, p += 2) {
			s->stat[DEFOG_B][row][col] = p[0] & DEFOG_STAT_COUNT;
			s->stat[DEFOG_G][row][col] = (p[1] << 11 | p[0] >> 21) & DEFOG_STAT_COUNT;
			s->stat[DEFOG_R][row][col] = p[1] >> 10 & DEFOG_STAT_COUNT;
		}
	}
}

/* the hardware has the buffers of device 0 */
static void defog_read_stat(int dev)
{
	const struct defog_info *info = defog_info[0];
	u32 now = system_reg_read(DEFOG_STAT_ADDR);
	void *buf;
	int i;

	if (!info)
		return;
	for (i = 0; i < DEFOG_STAT_BUFS; i++) {
		if (info->stat_addr + i * DEFOG_STAT_SIZE != now)
			continue;
		buf = info->stat + i * DEFOG_STAT_SIZE;
		private_dma_cache_sync(NULL, buf, DEFOG_STAT_SIZE, DMA_BIDIRECTIONAL);
		tisp_defog_get_data(dev, buf);
	}
}

int tisp_defog_interrupt_static(int dev)
{
	struct defog_info *info = defog_info[dev];
	struct tisp_event event;

	defog_read_stat(dev);
	info->frames = info->frames >> 30 == 1 ? 255 : info->frames + 1;
	event.id = DEFOG_EVENT;
	tisp_event_push(0, &event);

	return 1;
}

/* ---- start, end and new parameters ---- */

static int defog_alloc(int dev)
{
	struct defog_info *info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	int i;

	defog_info[dev] = info;
	if (!info)
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	info->stat = private_kmalloc(DEFOG_STAT_BUFS * DEFOG_STAT_SIZE, GFP_KERNEL);
	if (!info->stat)
		return -ENOMEM;
	info->stat_addr = virt_to_phys(info->stat);
	for (i = 0; i < DEFOG_STAT_BUFS; i++)
		system_reg_write(DEFOG_STAT_BUF(i), info->stat_addr + i * DEFOG_STAT_SIZE);
	system_reg_write(DEFOG_STAT_MODE, 3);

	info->state = private_kmalloc(sizeof(*info->state), GFP_KERNEL);
	info->regs = private_kmalloc(sizeof(*info->regs), GFP_KERNEL);
	if (!info->state || !info->regs)
		return -ENOMEM;
	memset(info->state, 0, sizeof(*info->state));
	memset(info->regs, 0, sizeof(*info->regs));

	return 0;
}

/* divides the picture into blocks of block_w x block_h, or up to 2 more */
static void defog_init_blocks(struct defog_state *s, u32 width, u32 height)
{
	u32 block_h = height / 2 / DEFOG_ROWS * 2, block_w = width / 2 / DEFOG_COLS * 2;
	u32 pixels[4];
	int i;

	s->rest_rows = height / 2 % DEFOG_ROWS;
	s->rest_cols = width / 2 % DEFOG_COLS;
	pixels[0] = (block_h + 2) * (block_w + 2);
	pixels[1] = (block_h + 2) * block_w;
	pixels[2] = block_h * (block_w + 2);
	pixels[3] = block_h * block_w;
	for (i = 0; i < 4; i++)
		s->norm[i] = ((pixels[i] >> 1) + 0x80000000) / pixels[i];
	s->stat_shift = pixels[0] > 0x8000 ? 3 : pixels[0] > 0x4000 ? 2 : pixels[0] > 0x2000 ? 1 : 0;

	system_reg_write(DEFOG_BLOCK_SIZE, (block_h & 0xff) << 16 | (block_w & 0xff));
	system_reg_write(DEFOG_BLOCK_REST, s->rest_rows << 16 | s->rest_cols);
	system_reg_write(0xc014, 0);
	system_reg_write(0xc280, 0);
	system_reg_write(DEFOG_STAT_SHIFT, s->stat_shift);
	system_reg_write(DEFOG_STAT_MODE, 2);
	system_reg_write(DEFOG_TRIG, DEFOG_TRIG_SIZE);
}

/* all blocks as if there was no fog */
static void defog_reset_blocks(int dev)
{
	struct defog_state *s = defog_info[dev]->state;

	memset(s->air, 0x80, sizeof(s->air));
	memset(s->trans, 0, sizeof(s->trans));
	tisp_defog_write_reg_para3(dev);
}

/* the strengths and the registers from new parameters */
static void defog_apply_param(int dev)
{
	struct defog_info *info = defog_info[dev];

	if (!info->tuning->manual)
		info->tuning->ev = info->ev;
	defog_interp_trans(info->tuning);
	tisp_defog_update_reg_para2(dev);
	tisp_defog_write_reg_para2(dev);
}

static void defog_make_weights(struct defog_tuning *t, u32 width, u32 height)
{
	defog_count_weight35abc(height, width, t->zoom, t->w3, t->w5, t->lut[0], t->lut[1],
				t->lut[2], t->lut[3], t->lut[4]);
}

/* a new zoom needs new weights */
static void defog_check_zoom(int dev, u32 width, u32 height)
{
	struct defog_info *info = defog_info[dev];

	if (info->zoom == info->tuning->zoom)
		return;
	info->zoom = info->tuning->zoom;
	defog_make_weights(info->tuning, width, height);
	tisp_defog_write_reg_para1(dev);
}

int tisp_defog_init(int dev, const struct defog_size *size)
{
	struct defog_info *info;
	struct defog_tuning *t;

	BUILD_BUG_ON(sizeof(*t) != TISP_DEFOG_PARAM_SIZE);

	if (defog_alloc(dev)) {
		isp_printf(ISP_ERROR_LEVEL, "%s: no memory\n", __func__);
		tisp_defog_deinit(dev);
		return -1;
	}
	info = defog_info[dev];
	t = (struct defog_tuning *)tparamsP[dev]->defog;
	info->tuning = t;
	info->ev = 99;
	info->day = 1;
	info->width = size->width;
	info->height = size->height;
	defog_init_blocks(info->state, size->width, size->height);

	info->zoom = t->zoom;
	/* the file has the weights for one size */
	if (t->zoom != DEFOG_ZOOM_DEFAULT || t->width != size->width || t->height != size->height) {
		defog_make_weights(t, size->width, size->height);
		t->width = size->width;
		t->height = size->height;
	}
	tisp_defog_write_reg_para1(dev);
	defog_apply_param(dev);
	defog_reset_blocks(dev);

	system_irq_func_set(dev, DEFOG_IRQ(dev), tisp_defog_interrupt_static);
	tisp_event_set_cb(dev, DEFOG_EVENT, tisp_defog_process);
	system_reg_write(DEFOG_VERSION, 0x20220802);

	tpm_cb[TISP_PM_DEFOG].get_regsize = tisp_defog_pm_get_regsize;
	tpm_cb[TISP_PM_DEFOG].suspend = tisp_defog_pm_suspend;
	tpm_cb[TISP_PM_DEFOG].resume = tisp_defog_pm_resume;

	return 0;
}

int tisp_defog_deinit(int dev)
{
	struct defog_info *info = defog_info[dev];

	if (info) {
		if (info->stat)
			private_kfree(info->stat);
		if (info->state)
			private_kfree(info->state);
		if (info->regs)
			private_kfree(info->regs);
		private_kfree(info);
		defog_info[dev] = NULL;
	}
	colour_pm_clear(TISP_PM_DEFOG);

	return 0;
}

int tisp_defog_wdr_en(int dev, int enable)
{
	defog_info[dev]->wdr_en = enable;
	/* the strengths follow with the next change of the exposure */
	memset(defog_info[dev]->state->known, 0, DEFOG_BLOCKS);

	return 0;
}

int tisp_defog_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, defog_info[dev]->tuning, sizeof(struct defog_tuning));
	*size = sizeof(struct defog_tuning);

	return 0;
}

int tisp_defog_param_array_set(int dev, const void *buf)
{
	struct defog_info *info = defog_info[dev];

	memcpy(info->tuning, buf, sizeof(*info->tuning));
	defog_check_zoom(dev, info->width, info->height);
	memset(info->state->known, 0, sizeof(info->state->known));
	defog_apply_param(dev);

	return 0;
}

/* the day's or the night's parameters are in place */
int tisp_defog_dn_params_refresh(int dev, int day, u32 width, u32 height)
{
	defog_check_zoom(dev, width, height);
	defog_apply_param(dev);
	defog_reset_blocks(dev);
	defog_info[dev]->day = day;

	return 0;
}
