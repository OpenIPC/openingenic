/*
 * T40 auto white balance
 *
 * The hardware splits the frame into up to 15 x 15 zones and sums the red,
 * green and blue of each zone's pixels that are neither too dark nor too
 * bright, for four ranges of brightness. awb_detect() weighs the zones by how
 * likely their colour is that of something white, takes the mean R/G and B/G
 * as the white point, and awb_algorithm() moves the red and blue gains there
 * within some frames.
 *
 * Gains and colours for the hardware are 256 for 1.0. Colour ratios in the
 * calculations have q fraction bits, and count as integers of 1/256 with
 * qz = q - 8 fraction bits. The arithmetic is modulo 2^32.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-awb.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

/* registers */
#define AWB_REG(dev)		(0x18000 + (dev) * 0x200)
#define AWB_UPDATE		0x00	/* 1: take the new values */
#define AWB_ZONE_CONFIG		0x04
#define AWB_ZONE_H_SIZE		0x08	/* 4 registers */
#define AWB_ZONE_V_SIZE		0x18	/* 4 registers */
#define AWB_THRESHOLD		0x28	/* 4: R/G, B/G and two luma limits, high << 16 | low */
#define AWB_LUM_FREQ		0x38
#define AWB_CONFIG		0x4c
#define AWB_DMA_INDEX		0x50	/* the buffer written last */
#define AWB_SPEC_RG(i)		(0x54 + (i) / 2 * 4)	/* two points per register */
#define AWB_SPEC_BG(i)		(0x68 + (i) / 2 * 4)
#define AWB_SPEC_CTL(i)		(0x7c + (i) * 4)
#define AWB_FACE_Y		0xa4	/* end << 16 | start */
#define AWB_FACE_X		0xa8
#define AWB_FACE_NONE		(2 << 16 | 2)
#define AWB_FACE_R		0xac	/* sums of the face's colours */
#define AWB_FACE_G		0xb0
#define AWB_FACE_B		0xb4

/* the gains are in two places of the pipeline */
#define WB_GAIN_REG(dev)	(0x4000 + (dev) * 0x20)
#define WB_GAIN2_REG(dev)	(0x5000 + (dev) * 0x20)
#define WB_GAIN_UPDATE		0x00
#define WB_GAIN			0x04	/* 4 registers: red and blue, twice */
#define WB_GAIN_GREEN		(0x400 << 16)
#define WB_GAIN_MAX		0x3fff

#define AWB_IRQ_MAIN		3
#define AWB_IRQ_SEC		45
#define AWB_EVENT_MAIN		14	/* new statistics */
#define AWB_EVENT_SEC		23

#define AWB_NODES		15	/* zones in a row or column, and points of a mesh */
#define AWB_ZONES		(AWB_NODES * AWB_NODES)
#define AWB_BINS		4	/* ranges of brightness */
#define AWB_LIGHTS		10
#define AWB_SPECS		10
#define AWB_HISTORY		15	/* frames */
#define AWB_CT_DEFAULT		5000
#define AWB_CT_STEP		200	/* smaller changes don't change the trend */
#define AWB_EV_POINTS		9
#define AWB_CELLS		(AWB_NODES - 1)
#define AWB_TOP_CELLS		12
#define AWB_CLUSTERS		(AWB_TOP_CELLS * 5)	/* four corners and the centre */
#define WB_ONE			256

/* the user's modes */
#define WB_MODE_AUTO		0
#define WB_MODE_MANUAL		1
#define WB_MODE_LIGHT		2	/* up to 8: kinds of light */
#define WB_MODE_TENDENCY	9

struct awb_colour {
	u16 rg;
	u16 bg;
};

/* the parameters, as in the tuning file */
struct awb_param {
	u16 vstart, rows, hstart, cols;
	u16 h_size[AWB_NODES];		/* the zones' sizes in blocks of 2 x 2 pixels, calculated */
	u16 v_size[AWB_NODES];
	u16 threshold[4][2];		/* AWB_THRESHOLD: low and high, calculated */
	u16 lum_freq[4];		/* [0] to [2] calculated */
	u16 config;
	u16 bin_mode;			/* 1: the hardware writes only the brightness range "bin" */
	u16 bin;
	u16 reserved0;
	u32 pixel_cnt_th;		/* zones with fewer pixels don't count */
	u8 reserved1[4];
	u16 q, qz;			/* fraction bits */
	u16 smooth_frames;		/* 1..15 */
	u16 moving_th, rest_th;		/* least change of the gains to follow, while they move or rest */
	u16 change_th;			/* and of the mean colour to look at a frame at all */
	u16 reserved2[2];
	struct awb_move {		/* the way of the gains to their target */
		u32 moving;
		u32 step;
		u32 target[2];		/* red and blue */
		u32 now[2];
	} move;
	u32 ev_mode[3];			/* below the first is outdoors, above the second indoors */
	u32 ct, ct_last;
	u32 wb_static[2];		/* this sensor's difference to the tuned one, 1024 is 1.0 */
	struct awb_colour light[AWB_LIGHTS];		/* known white points */
	struct awb_colour not_white[AWB_LIGHTS];	/* and other colours */
	u8 light_num[2];		/* of these two */
	u8 reserved3[2];
	u32 rg_pos[AWB_NODES];		/* the points of the meshes */
	u32 bg_pos[AWB_NODES];
	/* colour temperatures expected: full weight from [0] to [2], less down to [1] and up to [3] */
	u32 ct_th_outdoor_high[4];
	u32 ct_th_outdoor_low[4];
	u32 ct_th_indoor[4];
	u32 ct_para_outdoor[2];		/* [0]: 1 if they count, [1]: the weight outside */
	u32 ct_para_indoor[2];
	u32 outlier[3];			/* [0]: 1 drops zones far from the mean, over [1], and weakens over [2] */
	u32 ev_point[AWB_EV_POINTS];
	u16 ev_weight[AWB_EV_POINTS];	/* over the ev_points, */
	u16 ev_weight_bin;		/* used for this bin instead of bin_weight, from 1; 0 for none */
	u16 bin_weight[2][AWB_BINS];	/* for the white point and for the mean colour */
	u16 saturation[5];		/* [0]: how to weigh by saturation, 1 or 2, else not */
	struct {
		u32 enable;
		u32 search_r2;		/* squared radius of a cluster while it is searched, */
		u32 merge_r2;		/* below which two are one, */
		u32 zone_r2;		/* and within which a zone belongs to it */
		u32 tolerance;
		u32 passes;
		u32 reserved[2];
	} cluster;
	struct {
		u16 grey_world[2];	/* 1: if there is no white point; by either of the statistics */
		u16 grey_world_lights;	/* 1: weigh by the distance to the mean */
		u16 grey_world_only;
		u16 reserved[2];
	} algo;
	u8 spec_en[AWB_SPECS];		/* special colours: 1 the hardware leaves them out, 2 the detection */
	u32 spec_radius[AWB_SPECS];
	u16 spec_rg[AWB_SPECS];
	u16 spec_bg[AWB_SPECS];
	u32 reserved4[AWB_ZONES];
	u32 weight[AWB_ZONES];		/* of a zone's colour, on the mesh */
	u32 ct_mesh[AWB_ZONES];		/* 10^6 / colour temperature */
	/* over the gain: threshold[] with the high value first, and lum_freq */
	u16 threshold_tab[4][2][TISP_INTP_NUM];
	u16 lum_freq_tab[3][TISP_INTP_NUM];
	u8 reserved5[0x312];
	u8 zone_weight[AWB_ZONES];
	u32 trend[3][2];		/* gain offsets for high, medium and low ct, 1024 is none */
	u32 reserved6[4];
	u32 reserved7[2][10];
};

/* a value for each zone; the rows have AWB_NODES entries, however many are in use */
struct awb_stat {
	u32 r[AWB_ZONES];
	u32 g[AWB_ZONES];
	u32 b[AWB_ZONES];
	u32 ir[AWB_ZONES];
	u32 cnt[AWB_ZONES];		/* of the pixels */
};

/* two halves of the statistics */
enum {
	AWB_WHITE,			/* pixels that may be white */
	AWB_ALL,
	AWB_SETS
};

struct awb_state {
	/* the bins' weighted sums, by AWB_SETS */
	u32 r[AWB_SETS][AWB_ZONES];
	u32 g[AWB_SETS][AWB_ZONES];
	u32 b[AWB_SETS][AWB_ZONES];
	u32 cnt[AWB_SETS][AWB_ZONES];
	u32 rgbg[AWB_SETS][2 * AWB_ZONES];	/* R/G, and after the last one B/G */
	u32 pix_cnt[AWB_SETS][AWB_ZONES];
	u32 sat[AWB_ZONES];		/* the zones' weights by saturation */

	u32 ct_para_outdoor[2];		/* the parameters with fraction bits */
	u32 ct_para_indoor[2];
	u8 light_num[2];		/* used at this exposure */
	u16 width, height;
	u8 face_enable, face_frames;
	u8 spec_en[AWB_SPECS];
	u16 spec_rg[AWB_SPECS];		/* corrected for this sensor */
	u16 spec_bg[AWB_SPECS];
	u8 bin_mode;
	u16 ev_weight[AWB_BINS];
	u32 trend_ct;			/* that "trend" is for */
	u32 trend[2];

	struct awb_stat stat[AWB_SETS][AWB_BINS];	/* the hardware's statistics */

	u8 running;			/* 0: the next frame is the first one */
	u8 dn_refresh;			/* keep the state when the parameters are loaded again */
	u8 stable;
	u32 history_rg[AWB_HISTORY];	/* the last results */
	u32 history_bg[AWB_HISTORY];
	u32 history_ct[AWB_HISTORY];

	u16 cells[AWB_CELLS][AWB_CELLS];	/* zones with a colour in a cell of the mesh */
	struct {			/* the most frequent cells, where the clusters start */
		u32 rg[AWB_TOP_CELLS];
		u32 bg[AWB_TOP_CELLS];
		u32 num[AWB_TOP_CELLS];
	} top;
	struct {
		u32 rg[AWB_CLUSTERS];
		u32 bg[AWB_CLUSTERS];
		u32 cnt[AWB_CLUSTERS];
	} found;
	struct {
		u32 rg[AWB_CLUSTERS];
		u32 bg[AWB_CLUSTERS];
		u32 cnt[AWB_CLUSTERS];		/* later the cluster's weight */
		u32 weight[AWB_CLUSTERS];
	} merged;

	u32 wght[AWB_ZONES];		/* the zones' weights by their colour */
	u32 dis[AWB_ZONES];		/* squared distance to the mean */
	u32 d_wght[AWB_ZONES];		/* the weights without the outliers */
	u32 pix_wght[AWB_ZONES];	/* by the number of pixels */

	u32 ev;
	u32 tgain;
	u8 moa;				/* the user changed something: write the gains again */
	u8 frz;				/* the user does not want new values */
	u8 mode;			/* WB_MODE_* */
	u32 manual_ct;
	u16 user_gain[2];
	u16 global[2];			/* the picture's mean colour, */
	u16 global_last[2];		/* the last one, */
	u16 global_used[2];		/* and that of the last frame looked at */
	u16 result[2];			/* 65536 / gain */
	u16 result_last[2];
	u32 zone[3][AWB_ZONES];		/* the mean red, green and blue */
};

struct awb_pipe {
	struct awb_param *param;
	struct awb_state *state;
	u32 custom_en;			/* an algorithm in user space does the AWB */
	struct tisp_wb_mode wb_mode;	/* the last for the user */
};

static struct awb_pipe awb_pipes[TISP_PIPE_NUM];

/* a zone's weight, 256 is 1.0, by the squared distance to a known colour */
#define AWB_LIGHT_LUT_SIZE	514
static const u16 awb_light_lut[AWB_LIGHT_LUT_SIZE] = {
	256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
	256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 254, 252, 250, 248, 246, 244, 242, 240, 238,
	236, 234, 233, 231, 229, 227, 225, 224, 222, 220, 218, 217, 215, 213, 212, 210, 208, 207, 205,
	203, 202, 200, 199, 197, 195, 194, 192, 191, 189, 188, 186, 185, 183, 182, 181, 179, 178, 176,
	175, 174, 172, 171, 170, 168, 167, 166, 164, 163, 162, 160, 159, 158, 157, 155, 154, 153, 152,
	151, 149, 148, 147, 146, 145, 144, 142, 141, 140, 139, 138, 137, 136, 135, 134, 133, 132, 131,
	130, 129, 128, 127, 126, 125, 124, 123, 122, 121, 120, 119, 118, 117, 116, 115, 114, 113, 112,
	112, 111, 110, 109, 108, 107, 106, 106, 105, 104, 103, 102, 101, 101, 100, 99, 98, 98, 97, 96, 95,
	94, 94, 93, 92, 92, 91, 90, 89, 89, 88, 87, 87, 86, 85, 85, 84, 83, 83, 82, 81, 81, 80, 79, 79,
	78, 78, 77, 76, 76, 75, 75, 74, 73, 73, 72, 72, 71, 71, 70, 69, 69, 68, 68, 67, 67, 66, 66, 65,
	65, 64, 64, 63, 63, 62, 62, 61, 61, 60, 60, 59, 59, 58, 58, 57, 57, 57, 56, 56, 55, 55, 54, 54,
	53, 53, 53, 52, 52, 51, 51, 51, 50, 50, 49, 49, 49, 48, 48, 48, 47, 47, 46, 46, 46, 45, 45, 45,
	44, 44, 44, 43, 43, 43, 42, 42, 42, 41, 41, 41, 40, 40, 40, 39, 39, 39, 38, 38, 38, 37, 37, 37,
	37, 36, 36, 36, 35, 35, 35, 35, 34, 34, 34, 34, 33, 33, 33, 33, 32, 32, 32, 32, 31, 31, 31, 31,
	30, 30, 30, 30, 29, 29, 29, 29, 28, 28, 28, 28, 28, 27, 27, 27, 27, 26, 26, 26, 26, 26, 25, 25,
	25, 25, 25, 24, 24, 24, 24, 24, 24, 23, 23, 23, 23, 23, 22, 22, 22, 22, 22, 22, 21, 21, 21, 21,
	21, 21, 20, 20, 20, 20, 20, 20, 19, 19, 19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 18, 18, 17, 17,
	17, 17, 17, 17, 17, 16, 16, 16, 16, 16, 16, 16, 16, 15, 15, 15, 15, 15, 15, 15, 15, 15, 14, 14,
	14, 14, 14, 14, 14, 14, 14, 13, 13, 13, 13, 13, 13, 13, 13, 13, 12, 12, 12, 12, 12, 12, 12, 12,
	12, 12, 12, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 10, 10, 10, 10, 10, 10, 10, 10, 10,
	10, 10, 10, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
	6, 6, 6, 6, 6, 6, 6,
};

static inline struct awb_pipe *awb_pipe(int dev)
{
	return &awb_pipes[dev != 0];
}

static inline int awb_dev(const struct awb_pipe *pipe)
{
	return pipe - awb_pipes;
}

static inline u32 awb_abs_diff(u32 a, u32 b)
{
	return a > b ? a - b : b - a;
}

/* v with n fraction bits as an integer, rounded */
static inline u32 awb_round(u32 v, u32 n)
{
	return (v + (1 << (n - 1))) >> n;
}

/* ---- parameters ---- */

#define AWB_FIELD(name)	{ offsetof(struct awb_param, name), sizeof(((struct awb_param *)0)->name) }

struct awb_field {
	u16 offset;
	u16 size;
};

/* what is taken from new parameters in any case */
static const struct awb_field awb_fields[] = {
	{ 0, offsetof(struct awb_param, bin_mode) },
	AWB_FIELD(bin),
	AWB_FIELD(pixel_cnt_th),
	AWB_FIELD(reserved1),
	AWB_FIELD(q),
	AWB_FIELD(qz),
	AWB_FIELD(smooth_frames),
	AWB_FIELD(moving_th),
	AWB_FIELD(rest_th),
	AWB_FIELD(change_th),
	AWB_FIELD(reserved2),
	AWB_FIELD(ev_mode),
	AWB_FIELD(wb_static),
	AWB_FIELD(light),
	AWB_FIELD(not_white),
	AWB_FIELD(light_num),
	AWB_FIELD(rg_pos),
	AWB_FIELD(bg_pos),
	AWB_FIELD(ct_th_outdoor_high),
	AWB_FIELD(ct_th_outdoor_low),
	AWB_FIELD(ct_th_indoor),
	AWB_FIELD(ct_para_outdoor),
	AWB_FIELD(ct_para_indoor),
	AWB_FIELD(outlier),
	AWB_FIELD(bin_weight),
	AWB_FIELD(saturation),
	AWB_FIELD(cluster),
	AWB_FIELD(algo),
	AWB_FIELD(spec_en),
	AWB_FIELD(spec_radius),
	AWB_FIELD(reserved4),
	AWB_FIELD(weight),
	AWB_FIELD(ct_mesh),
	AWB_FIELD(threshold_tab),
	AWB_FIELD(lum_freq_tab),
	AWB_FIELD(reserved5),
	AWB_FIELD(zone_weight),
	AWB_FIELD(trend),
	AWB_FIELD(reserved6),
	AWB_FIELD(reserved7),
};

/* what only the main pipe takes */
static const struct awb_field awb_main_fields[] = {
	AWB_FIELD(ev_point),
	AWB_FIELD(ev_weight),
	AWB_FIELD(ev_weight_bin),
};

/* what would disturb a running white balance */
static const struct awb_field awb_start_fields[] = {
	AWB_FIELD(ct),
	AWB_FIELD(ct_last),
	AWB_FIELD(move.target),
	AWB_FIELD(move.now),
	AWB_FIELD(spec_rg),
	AWB_FIELD(spec_bg),
};

static void awb_copy_fields(struct awb_param *dst, const void *src, const struct awb_field *f, int num)
{
	for (; num > 0; num--, f++)
		memcpy((u8 *)dst + f->offset, (const u8 *)src + f->offset, f->size);
}

/* the zones share a side of the picture, which has "size" pixels from "start" on */
static void awb_set_zone_sizes(u16 *zone, int num, int size, int start)
{
	int i;

	for (i = 0; i < num; i++)
		zone[i] = (size - start + 1) / 2 / num;
}

static void awb_params_refresh(struct awb_pipe *pipe, const void *para)
{
	struct awb_param *p = pipe->param;
	struct awb_state *s = pipe->state;
	const struct awb_param *file = para;
	int i;

	awb_copy_fields(p, para, awb_fields, ARRAY_SIZE(awb_fields));
	p->bin_mode = s->bin_mode;
	if (awb_dev(pipe) == TISP_MAIN)
		awb_copy_fields(p, para, awb_main_fields, ARRAY_SIZE(awb_main_fields));
	if (!s->dn_refresh && !s->moa) {
		awb_copy_fields(p, para, awb_start_fields, ARRAY_SIZE(awb_start_fields));
		p->move.moving = 1;
		p->move.step = 0;
	} else {
		/* the first ones are measured */
		for (i = AWB_SPECS / 2; i < AWB_SPECS; i++) {
			p->spec_rg[i] = file->spec_rg[i];
			p->spec_bg[i] = file->spec_bg[i];
		}
	}
	s->dn_refresh = 0;

	/* more zones would overrun all tables */
	p->rows = min_t(u16, p->rows, AWB_NODES);
	p->cols = min_t(u16, p->cols, AWB_NODES);
	awb_set_zone_sizes(p->h_size, p->cols, s->width, p->hstart);
	awb_set_zone_sizes(p->v_size, p->rows, s->height, p->vstart);
}

/* ---- registers ---- */

/* the four pairs of limits for the current gain */
static void awb_set_thresholds(const struct awb_pipe *pipe)
{
	struct awb_param *p = pipe->param;
	u32 index = pipe->state->tgain >> 16, fraction = pipe->state->tgain & 0xffff;
	u32 reg = AWB_REG(awb_dev(pipe));
	int i, k;

	for (i = 0; i < 4; i++)
		for (k = 0; k < 2; k++)
			p->threshold[i][k] = tisp_simple_intp_int16(index, fraction, p->threshold_tab[i][k]);
	if (pipe->state->frz)
		return;
	for (i = 0; i < 4; i++)
		system_reg_write(reg + AWB_THRESHOLD + i * 4, p->threshold[i][1] << 16 | p->threshold[i][0]);
	system_reg_write(reg + AWB_UPDATE, 1);
}

static void awb_set_lum_freq(const struct awb_pipe *pipe)
{
	struct awb_param *p = pipe->param;
	u32 index = pipe->state->tgain >> 16, fraction = pipe->state->tgain & 0xffff;
	u32 reg = AWB_REG(awb_dev(pipe)), mean = 0, dgain = 1024;
	int i;

	for (i = 0; i < 3; i++)
		p->lum_freq[i] = tisp_simple_intp_int16(index, fraction, p->lum_freq_tab[i]);
	/* the results are not used, but AE keeps its mean value up to date by this */
	if (awb_dev(pipe) == TISP_MAIN)
		tisp_ae_main_mean_update(&mean, &dgain);
	else
		tisp_ae_sec_mean_update(&mean, &dgain);
	system_reg_write(reg + AWB_LUM_FREQ,
			 p->lum_freq[3] << 24 | p->lum_freq[2] << 16 | p->lum_freq[1] << 8);
	system_reg_write(reg + AWB_UPDATE, 1);
}

static void awb_write_sizes(u32 reg, const u16 *size)
{
	int i;

	for (i = 0; i < 3; i++, size += 4)
		system_reg_write(reg + i * 4, size[3] << 24 | size[2] << 16 | size[1] << 8 | size[0]);
	system_reg_write(reg + 12, size[2] << 16 | size[1] << 8 | size[0]);
}

static void awb_set_hardware_param(const struct awb_pipe *pipe)
{
	const struct awb_param *p = pipe->param;
	u32 reg = AWB_REG(awb_dev(pipe));

	if (!pipe->state->running) {
		system_reg_write(reg + AWB_ZONE_CONFIG,
				 p->cols << 28 | p->hstart << 16 | p->rows << 12 | p->vstart);
		awb_write_sizes(reg + AWB_ZONE_H_SIZE, p->h_size);
		awb_write_sizes(reg + AWB_ZONE_V_SIZE, p->v_size);
		system_reg_write(reg + AWB_CONFIG, (p->bin_mode & 0xff) << 28 | (p->bin & 0xff) << 25 |
				 (p->config & 0xff) << 12 | 0x1010103);
	}
	awb_set_thresholds(pipe);
	awb_set_lum_freq(pipe);
}

/* writes the gains move.now, corrected for this sensor, or the user's */
static void awb_set_gain(const struct awb_pipe *pipe)
{
	struct awb_param *p = pipe->param;
	struct awb_state *s = pipe->state;
	const u32 regs[2] = { WB_GAIN_REG(awb_dev(pipe)), WB_GAIN2_REG(awb_dev(pipe)) };
	u32 q = p->q, qz = p->qz, gain[2];
	int i, k;

	for (i = 0; i < 2; i++) {
		gain[i] = awb_round(fix_point_mult2_32(q, p->move.now[i] << qz, p->wb_static[i] << (q - 10)),
				    qz);
		s->result_last[i] = s->result[i];
		s->result[i] = (WB_ONE << 8) / gain[i];
	}
	if (s->mode >= WB_MODE_MANUAL && s->mode < WB_MODE_TENDENCY) {
		gain[0] = s->user_gain[0];
		gain[1] = s->user_gain[1];
		p->ct = s->manual_ct;
	} else if (s->mode == WB_MODE_TENDENCY) {
		gain[0] = (s->user_gain[0] + 64) * gain[0] >> 6;
		gain[1] = (s->user_gain[1] + 64) * gain[1] >> 6;
	}

	if (awb_abs_diff(p->ct, s->trend_ct) >= AWB_CT_STEP || s->moa == 1) {
		const u32 *trend = p->trend[p->ct >= 5000 ? 0 : p->ct > 3000 ? 1 : 2];

		s->trend_ct = p->ct;
		s->trend[0] = trend[0];
		s->trend[1] = trend[1];
	}
	for (i = 0; i < 2; i++)
		gain[i] = min_t(u32, gain[i] * 4 - 1024 + s->trend[i], WB_GAIN_MAX) | WB_GAIN_GREEN;
	if (!s->frz) {
		for (k = 0; k < 2; k++) {
			for (i = 0; i < 4; i++)
				system_reg_write(regs[k] + WB_GAIN + i * 4, gain[i % 2]);
			system_reg_write(regs[k] + WB_GAIN_UPDATE, 1);
		}
	}
	s->moa = 0;
}

/* ---- statistics ---- */

/* the hardware's 16 bytes for a zone */
static void awb_unpack(struct awb_stat *s, int zone, const u32 *w)
{
	s->r[zone] = w[0] & 0x3fffff;
	s->g[zone] = (w[1] & 0xfff) << 10 | w[0] >> 22;
	s->b[zone] = (w[2] & 3) << 20 | w[1] >> 12;
	s->ir[zone] = (w[2] & 0xffffff) >> 2;
	s->cnt[zone] = (w[3] & 0x3f) << 8 | w[2] >> 24;
}

/* two records for each bin and zone, or only for one of the bins */
static void awb_get_statistics(const struct awb_pipe *pipe, const u32 *buf)
{
	const struct awb_param *p = pipe->param;
	struct awb_state *s = pipe->state;
	u32 bin_mode = p->bin_mode & 0xff, bin = p->bin & 0xff, k;
	int x, y;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			for (k = 0; k < AWB_BINS; k++) {
				if (bin_mode && k != bin)
					continue;
				awb_unpack(&s->stat[AWB_ALL][k], y * AWB_NODES + x, buf);
				awb_unpack(&s->stat[AWB_WHITE][k], y * AWB_NODES + x, buf + 4);
				buf += 8;
			}
		}
	}
}

static int awb_interrupt(int dev, const struct tisp_info *info, int event_id)
{
	const struct awb_pipe *pipe = &awb_pipes[dev];
	struct tisp_event event = { .id = event_id };
	u32 index, size;
	void *buf;

	/* the interrupt stays on after deinit */
	if (!pipe->param || !pipe->state)
		return 1;
	index = system_reg_read(AWB_REG(dev) + AWB_DMA_INDEX);
	size = ((8 - (pipe->param->bin_mode & 0xff) * 6) & 0xff) << 12;
	buf = info->awb.vaddr + size * index;
	private_dma_cache_sync(NULL, buf, size, DMA_BIDIRECTIONAL);
	awb_get_statistics(pipe, buf);
	tisp_event_push(dev, &event);
	return 1;
}

static int awb_main_interrupt(void)
{
	return awb_interrupt(TISP_MAIN, &tispinfo, AWB_EVENT_MAIN);
}

static int awb_sec_interrupt(void)
{
	return awb_interrupt(TISP_SEC, &tispSecdInfo, AWB_EVENT_SEC);
}

/* ---- the white point ---- */

/*
 * y(v) on the line through (x0, y0) and (x1, y1). v has qz fraction bits, the
 * x none, and the y "shift" fewer than the result.
 */
static u32 awb_line(const struct awb_param *p, u32 v, u32 x0, u32 x1, u32 y0, u32 y1, u32 shift)
{
	u32 d = fix_point_mult2_32(p->q, awb_abs_diff(y0, y1) << shift, v - (x0 << p->qz));

	d = fix_point_div_32(p->q, d, (x1 - x0) << p->qz);
	return (y0 << shift) + (y1 < y0 ? -d : d);
}

/*
 * The first i with pos[i - 1] <= v < pos[i], or AWB_NODES for the last point;
 * 0 if v is outside.
 */
static int awb_find_cell(const struct awb_param *p, u32 v, const u32 *pos)
{
	u32 last = pos[AWB_NODES - 1] << p->qz;
	int i;

	if (v < pos[0] << p->qz || v > last)
		return 0;
	if (v != last)
		for (i = 1; i < AWB_NODES; i++)
			if (v >= pos[i - 1] << p->qz && v < pos[i] << p->qz)
				return i;
	return AWB_NODES;
}

/* the value of a mesh, whose rows are values of B/G, at a colour in the cell (ir, ib) */
static u32 awb_mesh_value(const struct awb_param *p, const u32 *mesh, u32 rg, u32 bg, int ir, int ib)
{
	const u32 *m = &mesh[(ib - 1) * AWB_NODES + ir - 1], *next = m + AWB_NODES;
	const u32 *xr = &p->rg_pos[ir - 1], *xb = &p->bg_pos[ib - 1];
	u32 y0, y1;

	if (ir == AWB_NODES && ib == AWB_NODES)
		return m[0] << p->qz;
	if (ir == AWB_NODES)
		return awb_line(p, bg, xb[0], xb[1], m[0], next[0], p->qz);
	y0 = awb_line(p, rg, xr[0], xr[1], m[0], m[1], p->qz);
	if (ib == AWB_NODES)
		return y0;
	y1 = awb_line(p, rg, xr[0], xr[1], next[0], next[1], p->qz);
	return awb_line(p, bg, xb[0], xb[1], y0, y1, 0);
}

static u32 awb_mired_to_ct(const struct awb_param *p, u32 mired)
{
	return awb_round(fix_point_div_32(p->qz, 1000000 << p->qz, mired), p->qz);
}

/* reduces a weight if colour temperature ct is off the range th */
static u32 awb_weigh_by_ct(u32 q, u32 weight, u32 ct, const u32 *th, u32 outside)
{
	u32 w = outside, rise = (1 << q) - outside, d;

	if (ct < th[3] && ct > th[1]) {
		if (ct > th[2]) {
			d = th[3] - th[2];
			w = (outside * d + (th[3] - ct) * rise + (d >> 1)) / d;
		} else if (ct < th[0]) {
			d = th[0] - th[1];
			w = (outside * d + (ct - th[1]) * rise + (d >> 1)) / d;
		} else {
			w = 1 << q;
		}
	}
	return fix_point_mult2_32(q, weight, w);
}

static u32 awb_clamp_colour(const struct awb_param *p, u32 v, const u32 *pos)
{
	u32 last = pos[AWB_NODES - 1] << p->qz;

	return v > last ? last : max(v, pos[0] << p->qz);
}

/* squared distance of a colour with fraction bits from an integer one */
static u32 awb_distance2(u32 qz, u32 zrg, u32 zbg, u32 rg, u32 bg)
{
	u32 dr = awb_abs_diff(awb_round(zrg, qz), rg), db = awb_abs_diff(awb_round(zbg, qz), bg);

	return dr * dr + db * db;
}

/* a weight for a squared distance */
static u32 awb_closeness(u32 d)
{
	static const u16 limit[] = { 0x21c, 0x23c, 0x267, 0x2a7, 0x332 };	/* 5, 4 ... 1 */
	int i;

	if (d < AWB_LIGHT_LUT_SIZE)
		return awb_light_lut[d];
	for (i = 0; i < ARRAY_SIZE(limit) && d >= limit[i]; i++)
		;
	return ARRAY_SIZE(limit) - i;
}

/*
 * In most of the detection the zones' colours are taken as if they were
 * packed, with rows as long as there are columns and B/G right after the last
 * R/G. As they are not, this is only right with all 15 columns and rows.
 */
struct awb_detect {
	const struct awb_param *p;
	struct awb_state *s;
	u32 *rgbg;			/* n R/G, then n B/G */
	const u32 *pix_cnt;
	u32 n;
	const u32 *ct_th;		/* for this exposure value */
	const u32 *ct_para;
};

/* the weights by the number of pixels; false if there are none */
static bool awb_weigh_by_pixels(const struct awb_detect *d)
{
	const struct awb_param *p = d->p;
	u32 max = d->pix_cnt[0], area = p->h_size[0] * p->v_size[0], i;
	int x, y;

	for (i = 0; i < d->n; i++)
		max = max(max, d->pix_cnt[i]);
	if (d->n && (max == 0 || p->algo.grey_world[1] == 2)) {
		d->s->pix_wght[0] = 0;
		return false;
	}
	for (i = 0, y = 0; y < p->rows; y++)
		for (x = 0; x < p->cols; x++, i++)
			d->s->pix_wght[y * AWB_NODES + x] = (d->pix_cnt[i] << p->q) / area;
	return true;
}

/* weighs the zones by the mesh, and by the colour temperature if so wanted */
static void awb_weigh_by_mesh(const struct awb_detect *d)
{
	const struct awb_param *p = d->p;
	const u32 *z = d->rgbg;
	int x, y;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++, z++) {
			u32 rg = z[0], bg = z[d->n], w = 0, ct;
			int ir = awb_find_cell(p, rg, p->rg_pos), ib = awb_find_cell(p, bg, p->bg_pos);

			/*
			 * Outside is only possible if the positions are not in
			 * order. Oddity: a zone without a column counts for the
			 * last one of the row before. In front of the first row
			 * the original counted, too, in the history.
			 */
			if (!ir && ib > 1)
				d->s->cells[min(ib, AWB_CELLS) - 2][AWB_CELLS - 1]++;
			if (ir && ib) {
				d->s->cells[min(ib, AWB_CELLS) - 1][min(ir, AWB_CELLS) - 1]++;
				w = awb_mesh_value(p, p->weight, rg, bg, ir, ib);
				if (d->ct_para[0] == 1) {
					if (ir == AWB_NODES && ib == AWB_NODES)
						ct = 1000000 / p->ct_mesh[AWB_ZONES - 1];
					else
						ct = awb_mired_to_ct(p,
							awb_mesh_value(p, p->ct_mesh, rg, bg, ir, ib));
					w = awb_weigh_by_ct(p->q, w, ct, d->ct_th, d->ct_para[1]);
				}
			}
			d->s->wght[y * AWB_NODES + x] = w;
		}
	}
}

/* raises the weight of the zones near a known white point, lowers it near other colours */
static void awb_weigh_by_lights(const struct awb_detect *d)
{
	const struct awb_param *p = d->p;
	int x, y, k, set;

	for (set = 0; set < 2; set++) {
		const struct awb_colour *light = set ? p->not_white : p->light;
		/* longer lists than the tables would be read behind their ends */
		int num = min_t(int, d->s->light_num[set], AWB_LIGHTS);

		for (k = 0; k < num; k++, light++) {
			const u32 *z = d->rgbg;

			for (y = 0; y < p->rows; y++) {
				u32 *w = &d->s->wght[y * AWB_NODES];

				for (x = 0; x < p->cols; x++, z++, w++) {
					u32 close = awb_closeness(awb_distance2(p->qz, z[0], z[d->n],
										light->rg, light->bg));

					if (set)
						*w = min(*w, (WB_ONE - close) << p->qz);
					else
						*w = max(*w, close << p->qz);
				}
			}
		}
	}
}

static void awb_weigh_by_saturation(const struct awb_detect *d)
{
	const struct awb_param *p = d->p;
	const u32 *sat = d->s->sat;
	u32 *w = d->s->wght, max = 0;
	int x, y, i;

	for (y = 0; y < p->rows; y++)
		for (x = 0; x < p->cols; x++)
			max = max(max, sat[y * AWB_NODES + x]);
	if (max <= 1)
		return;
	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			i = y * AWB_NODES + x;
			w[i] = fix_point_div_32(p->q, fix_point_mult2_32(p->q, w[i], sat[i]), max);
		}
	}
}

/* takes the cells with the most zones and puts five clusters in each */
static void awb_init_clusters(const struct awb_param *p, struct awb_state *s)
{
	u32 *rg = s->found.rg, *bg = s->found.bg;
	int k, r, b, i, j;

	for (k = 0; k < AWB_TOP_CELLS; k++) {
		for (b = 0; b < AWB_CELLS; b++) {
			for (r = 0; r < AWB_CELLS; r++) {
				if (s->cells[b][r] > s->top.num[k]) {
					s->top.rg[k] = r;
					s->top.bg[k] = b;
					s->top.num[k] = s->cells[b][r];
				}
			}
		}
		s->cells[s->top.bg[k]][s->top.rg[k]] = 0;
	}

	for (k = 0; k < AWB_TOP_CELLS; k++, rg += 5, bg += 5) {
		const u32 *xr = &p->rg_pos[s->top.rg[k]];
		const u32 *xb = &p->bg_pos[s->top.bg[k]];

		rg[0] = xr[0];
		bg[0] = xb[0];
		rg[1] = xr[0];
		bg[1] = xb[1];
		rg[2] = (xr[0] + 1 + xr[1]) >> 1;
		bg[2] = (xb[0] + 1 + xb[1]) >> 1;
		rg[3] = xr[1];
		bg[3] = xb[0];
		rg[4] = xr[1];
		bg[4] = xb[1];
	}

	/* neighbour cells have corners in common */
	rg = s->found.rg;
	bg = s->found.bg;
	for (i = 0; i < AWB_CLUSTERS; i++) {
		if (!rg[i] || !bg[i])
			continue;
		for (j = i + 1; j < AWB_CLUSTERS; j++) {
			if (rg[i] == rg[j] && bg[i] == bg[j]) {
				rg[j] = 0;
				bg[j] = 0;
			}
		}
	}
}

/* moves a cluster to the mean of the zones near it, until it stays */
static void awb_move_cluster(const struct awb_param *p, const u32 *rgbg, u32 *rg, u32 *bg, u32 *cnt)
{
	u32 tolerance = p->cluster.tolerance;
	u16 pass;
	int x, y;

	for (pass = 1; ; pass++) {
		u32 n = 0, rsum = 0, bsum = 0, r, b;

		for (y = 0; y < p->rows; y++) {
			const u32 *z = &rgbg[y * AWB_NODES];

			for (x = 0; x < p->cols; x++, z++) {
				if (awb_distance2(p->qz, z[0], z[AWB_ZONES], *rg, *bg) <= p->cluster.search_r2) {
					rsum += z[0];
					bsum += z[AWB_ZONES];
					n++;
				}
			}
		}
		if (n == 0)
			break;
		r = (rsum + (n >> 1)) / n >> p->qz;
		b = (bsum + (n >> 1)) / n >> p->qz;
		if (awb_abs_diff(r, *rg) <= tolerance && awb_abs_diff(b, *bg) <= tolerance)
			break;
		if (pass > p->cluster.passes)
			break;
		*rg = r;
		*bg = b;
		*cnt = n;
	}
}

/* takes the largest cluster, adds all those near it, and so on */
static void awb_merge_clusters(const struct awb_param *p, struct awb_state *s)
{
	typeof(s->found) *from = &s->found;
	typeof(s->merged) *to = &s->merged;
	int i, j;

	for (i = 0; i < AWB_CLUSTERS; i++) {
		u32 n = 0, rsum = 0, bsum = 0;

		for (j = 0; j < AWB_CLUSTERS; j++) {
			if (from->cnt[j] > to->cnt[i]) {
				to->cnt[i] = from->cnt[j];
				to->rg[i] = from->rg[j];
				to->bg[i] = from->bg[j];
			}
		}
		if (to->cnt[i] == 0)
			break;
		for (j = 0; j < AWB_CLUSTERS; j++) {
			u32 dr = awb_abs_diff(to->rg[i], from->rg[j]), db = awb_abs_diff(to->bg[i], from->bg[j]);

			if (from->cnt[j] && dr * dr + db * db <= p->cluster.merge_r2) {
				n += from->cnt[j];
				rsum += from->cnt[j] * from->rg[j];
				bsum += from->cnt[j] * from->bg[j];
				from->cnt[j] = 0;
			}
		}
		if (n) {
			to->cnt[i] = 0;
			to->rg[i] = (rsum + (n >> 1)) / n;
			to->bg[i] = (bsum + (n >> 1)) / n;
		}
	}
}

/*
 * Finds the main colours of the picture, and multiplies the zones' weights
 * with the importance of the colour that they belong to: the number of its
 * zones and their mean weight.
 */
static void awb_weigh_by_clusters(const struct awb_detect *d)
{
	const struct awb_param *p = d->p;
	struct awb_state *s = d->s;
	typeof(s->merged) *c = &s->merged;
	u32 r2 = p->cluster.zone_r2, max = 0;
	int i, x, y;

	awb_init_clusters(p, s);
	for (i = 0; i < AWB_CLUSTERS; i++)
		if (s->found.rg[i] && s->found.bg[i])
			awb_move_cluster(p, d->rgbg, &s->found.rg[i], &s->found.bg[i], &s->found.cnt[i]);
	awb_merge_clusters(p, s);

	for (i = 0; i < AWB_CLUSTERS; i++) {
		if (!c->rg[i] || !c->bg[i])
			continue;
		c->cnt[i] = 0;
		c->weight[i] = 0;
		for (y = 0; y < p->rows; y++) {
			for (x = 0; x < p->cols; x++) {
				const u32 *z = &d->rgbg[y * AWB_NODES + x];
				u32 w = s->wght[y * AWB_NODES + x];

				if (w && awb_distance2(p->qz, z[0], z[AWB_ZONES], c->rg[i], c->bg[i]) <= r2) {
					c->cnt[i]++;
					c->weight[i] += w;
				}
			}
		}
	}
	for (i = 0; i < AWB_CLUSTERS; i++)
		if (c->cnt[i])
			c->weight[i] = ((c->cnt[i] >> 1) + c->weight[i]) / c->cnt[i];
	for (i = 0; i < AWB_CLUSTERS; i++)
		max = max(max, c->weight[i]);
	for (i = 0; i < AWB_CLUSTERS; i++)
		if (max && c->cnt[i])
			c->cnt[i] = (c->cnt[i] * c->weight[i] + (max >> 1)) / max;

	max = 0;
	for (i = 0; i < AWB_CLUSTERS; i++)
		max = max(max, c->cnt[i]);
	if (max == 0)
		return;
	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			const u32 *z = &d->rgbg[y * AWB_NODES + x];
			u32 *w = &s->wght[y * AWB_NODES + x];
			int best = -1;

			for (i = 0; i < AWB_CLUSTERS; i++)
				if (c->rg[i] && c->bg[i] &&
				    awb_distance2(p->qz, z[0], z[AWB_ZONES], c->rg[i], c->bg[i]) <= r2 &&
				    (best < 0 || c->cnt[i] > c->cnt[best]))
					best = i;
			if (best >= 0)
				*w *= c->cnt[best];
			*w = (*w + (max >> 1)) / max;
		}
	}
}

/* lowers the weight of the zones near the special colours that are left to the software */
static void awb_weigh_by_specs(const struct awb_detect *d)
{
	const struct awb_param *p = d->p;
	struct awb_state *s = d->s;
	int big = 0, i, k, x, y;
	bool use_radius;

	for (i = 0; i < AWB_CLUSTERS; i++)
		big += s->merged.cnt[i] > 4;
	/* not if there is no other colour */
	use_radius = p->cluster.enable == 1 ? big > 1 : p->cluster.enable == 0;

	for (k = 0; k < AWB_SPECS; k++) {
		const u32 *z = d->rgbg;
		u32 r2 = p->spec_radius[k] * p->spec_radius[k];

		if (s->spec_en[k] != 2)
			continue;
		for (y = 0; y < p->rows; y++) {
			for (x = 0; x < p->cols; x++, z++) {
				u32 *w = &s->wght[y * AWB_NODES + x], close = 0;
				u32 dist = awb_distance2(p->qz, z[0], z[d->n], s->spec_rg[k], s->spec_bg[k]);

				if (use_radius && dist < AWB_LIGHT_LUT_SIZE && dist < r2)
					close = WB_ONE;
				else if (dist < 0x267)
					close = awb_closeness(dist);
				*w = min(*w, (WB_ONE - close) << p->qz);
			}
		}
	}
}

/* the zones' mean colour, weighted with "weight" and the other two weights; 0 if all are 0 */
static u64 awb_mean_colour(const struct awb_detect *d, const u32 *weight, u32 *rg, u32 *bg)
{
	const struct awb_param *p = d->p;
	const u32 *z = d->rgbg;
	u64 rsum = 0, bsum = 0, wsum = 0;
	u32 q = p->q, w;
	int x, y, i;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++, z++) {
			i = y * AWB_NODES + x;
			w = fix_point_mult3_32(q, weight[i], d->s->pix_wght[i], p->zone_weight[i] << q);
			rsum += fix_point_mult2_32(q, z[0], w);
			bsum += fix_point_mult2_32(q, z[d->n], w);
			wsum += w;
		}
	}
	if (wsum == 0)
		return 0;
	*rg = fix_point_div_64(q, rsum, wsum);
	*bg = fix_point_div_64(q, bsum, wsum);
	return wsum;
}

/* takes the mean again without the zones that are far from it, compared to the mean distance */
static void awb_drop_outliers(const struct awb_detect *d, u32 *rg, u32 *bg, u32 weights)
{
	const struct awb_param *p = d->p;
	struct awb_state *s = d->s;
	const u32 *z = d->rgbg;
	u32 q = p->q, high = p->outlier[1], low = p->outlier[2], sum = 0, dis;
	int x, y, i;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++, z++) {
			u32 dr = awb_abs_diff(*rg, z[0]), db = awb_abs_diff(*bg, z[d->n]);

			i = y * AWB_NODES + x;
			s->dis[i] = fix_point_mult2_32(q, dr, dr) + fix_point_mult2_32(q, db, db);
			if (s->wght[i] && s->pix_wght[i] && p->zone_weight[i]) {
				dis = fix_point_mult3_32(q, s->dis[i], s->wght[i], s->pix_wght[i]);
				sum += fix_point_mult2_32(q, dis, p->zone_weight[i] << q);
			}
		}
	}
	sum = fix_point_div_32(q, sum, weights);
	if (sum == 0)
		return;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			i = y * AWB_NODES + x;
			dis = fix_point_div_32(q, s->dis[i], sum);
			if (dis > high)
				s->d_wght[i] = 0;
			else if (dis < low)
				s->d_wght[i] = s->wght[i];
			else
				s->d_wght[i] = fix_point_mult2_32(q, s->wght[i],
						(1 << q) - fix_point_div_32(q, dis - low, high - low));
		}
	}
	awb_mean_colour(d, s->d_wght, rg, bg);
}

/* the colour temperature of a white point */
static u32 awb_colour_to_ct(const struct awb_param *p, u32 rg, u32 bg)
{
	u32 mired;

	rg = awb_clamp_colour(p, rg, p->rg_pos);
	bg = awb_clamp_colour(p, bg, p->bg_pos);
	/* only with positions that are not in order there is no cell; take the last one then */
	mired = awb_mesh_value(p, p->ct_mesh, rg, bg,
			       awb_find_cell(p, rg, p->rg_pos) ?: AWB_NODES,
			       awb_find_cell(p, bg, p->bg_pos) ?: AWB_NODES);
	return mired ? awb_mired_to_ct(p, mired) : AWB_CT_DEFAULT;
}

/* the mean of a half of the statistics, weighted by zone and "weight"; false if all weights are 0 */
static bool awb_grey_mean(const struct awb_param *p, const u32 *rgbg, const u32 *weight, u32 *mean)
{
	u32 q = p->q, w;
	u64 rsum = 0, bsum = 0, wsum = 0;
	int x, y;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			int i = y * AWB_NODES + x;
			u32 zone_weight = p->zone_weight[i] << q;
			const u32 *z = &rgbg[i];

			if (weight)
				w = weight[i];
			else	/* colours on the mesh count more */
				w = z[0] >= p->rg_pos[0] << p->qz &&
				    z[0] <= p->rg_pos[AWB_NODES - 1] << p->qz &&
				    z[AWB_ZONES] >= p->bg_pos[0] << p->qz &&
				    z[AWB_ZONES] <= p->bg_pos[AWB_NODES - 1] << p->qz ? 4 << q : 1 << q;
			rsum += fix_point_mult3_32(q, z[0], zone_weight, w);
			bsum += fix_point_mult3_32(q, z[AWB_ZONES], zone_weight, w);
			wsum += fix_point_mult2_32(q, zone_weight, w);
		}
	}
	if (wsum == 0)
		return false;
	mean[0] = fix_point_div_64(q, rsum, wsum);
	mean[1] = fix_point_div_64(q, bsum, wsum);
	return true;
}

/* the white point if the picture is grey on the average; false if there is none */
static bool awb_grey_world(struct awb_param *p, struct awb_state *s, int set, u32 *white)
{
	const u32 *rgbg = s->rgbg[set];
	bool found = true;
	int x, y, i;

	if (!awb_grey_mean(p, rgbg, NULL, white)) {
		p->ct = AWB_CT_DEFAULT;
		white[0] = 1 << p->q;
		white[1] = 1 << p->q;
		return false;
	}
	if (p->algo.grey_world_lights == 1) {
		u32 rg = awb_round(white[0], p->qz), bg = awb_round(white[1], p->qz);

		for (y = 0; y < p->rows; y++) {
			for (x = 0; x < p->cols; x++) {
				i = y * AWB_NODES + x;
				s->wght[i] = awb_closeness(awb_distance2(p->qz, rgbg[i], rgbg[AWB_ZONES + i],
									 rg, bg)) << p->qz;
			}
		}
		/* without a new mean the first one is used, but does not count */
		found = awb_grey_mean(p, rgbg, s->wght, white);
	}
	p->ct = awb_colour_to_ct(p, white[0], white[1]);
	return found;
}

/*
 * The white point and its colour temperature. Returns false if there is none;
 * the results are defaults then.
 */
static bool awb_detect(struct awb_param *p, struct awb_state *s, const u32 *ct_th, const u32 *ct_para,
		       u32 *white)
{
	const struct awb_detect d = {
		.p = p,
		.s = s,
		.rgbg = s->rgbg[AWB_WHITE],
		.pix_cnt = s->pix_cnt[AWB_WHITE],
		.n = p->rows * p->cols,
		.ct_th = ct_th,
		.ct_para = ct_para,
	};
	u32 sum = 0, i;
	bool found = false;
	u64 weights;
	int x, y;

	/* this does not work, "white" stays 1.0 */
	if (p->algo.grey_world_only == 1)
		return true;

	if (!awb_weigh_by_pixels(&d))
		goto none;
	for (i = 0; i < d.n; i++) {
		d.rgbg[i] = awb_clamp_colour(p, d.rgbg[i], p->rg_pos);
		d.rgbg[d.n + i] = awb_clamp_colour(p, d.rgbg[d.n + i], p->bg_pos);
	}
	awb_weigh_by_mesh(&d);
	awb_weigh_by_lights(&d);
	if (p->saturation[0] == 1 || p->saturation[0] == 2)
		awb_weigh_by_saturation(&d);
	if (p->cluster.enable == 1)
		awb_weigh_by_clusters(&d);
	awb_weigh_by_specs(&d);

	for (y = 0; y < p->rows; y++)
		for (x = 0; x < p->cols; x++)
			sum += s->wght[y * AWB_NODES + x];
	if (sum == 0)
		goto none;
	weights = awb_mean_colour(&d, s->wght, &white[0], &white[1]);
	if (weights == 0)
		goto none;
	if ((p->outlier[0] & 0xff) == 1)
		awb_drop_outliers(&d, &white[0], &white[1], weights);
	p->ct = awb_colour_to_ct(p, white[0], white[1]);
	return true;

none:
	p->ct = AWB_CT_DEFAULT;
	white[0] = 1 << p->q;
	white[1] = 1 << p->q;
	for (i = 0; i < AWB_SETS && !found; i++)
		if (p->algo.grey_world[i] == 1)
			found = awb_grey_world(p, s, i, white);
	return found;
}

/* ---- the gains ---- */

/* the four bins' statistics in one, and the colours of the zones */
static void awb_sum_bins(const struct awb_param *p, struct awb_state *s)
{
	u32 q = p->q, scale[2], w[AWB_SETS][AWB_BINS], bin = p->ev_weight_bin;
	int set, k, x, y, i;

	for (set = 0; set < AWB_SETS; set++) {
		for (k = 0; k < AWB_BINS; k++)
			w[set][k] = p->bin_weight[set][k];
		if (bin >= 1 && bin <= AWB_BINS)
			w[set][bin - 1] = s->ev_weight[bin - 1];
	}
	for (i = 0; i < 2; i++)
		scale[i] = fix_point_mult2_32(q, 1 << q, p->wb_static[i] << (q - 10));

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			i = y * AWB_NODES + x;
			for (set = 0; set < AWB_SETS; set++) {
				u32 r = 0, g = 0, b = 0, cnt = 0, *z = &s->rgbg[set][i];

				for (k = 0; k < AWB_BINS; k++) {
					r += w[set][k] * s->stat[set][k].r[i];
					g += w[set][k] * s->stat[set][k].g[i];
					b += w[set][k] * s->stat[set][k].b[i];
					cnt += w[set][k] * s->stat[set][k].cnt[i];
				}
				r >>= 3;
				g >>= 3;
				b >>= 3;
				cnt >>= 3;
				s->r[set][i] = r;
				s->g[set][i] = g;
				s->b[set][i] = b;
				s->cnt[set][i] = cnt;
				z[0] = g ? fix_point_mult2_32(q, (r << 10) / g << (q - 10), scale[0]) : 0;
				z[AWB_ZONES] = g ? fix_point_mult2_32(q, (b << 10) / g << (q - 10), scale[1]) : 0;
				s->pix_cnt[set][i] = g ? cnt : 0;
			}
		}
	}
}

/* the picture's mean colour, without this sensor's correction */
static void awb_update_global(const struct awb_param *p, struct awb_state *s)
{
	u32 half = (1 << p->qz) / 2, sum[2] = { 0 }, num[2] = { 0 };
	int x, y, i;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			const u32 *z = &s->rgbg[AWB_ALL][y * AWB_NODES + x];

			for (i = 0; i < 2; i++, z += AWB_ZONES) {
				sum[i] += *z;
				num[i] += *z != 0;
			}
		}
	}
	for (i = 0; i < 2; i++) {
		u32 scale = fix_point_mult2_32(p->q, 1 << p->q, p->wb_static[i] << (p->q - 10));
		u32 mean = (fix_point_div(p->q, sum[i], scale) + half) >> p->qz;

		s->global_last[i] = s->global[i];
		s->global[i] = num[i] ? ((num[i] >> 1) + mean) / num[i] : WB_ONE;
	}
}

/* the zones' mean colours for the user; and forgets those with few pixels */
static void awb_update_zones(const struct awb_param *p, struct awb_state *s)
{
	int set, x, y, i;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			u32 cnt;

			i = y * AWB_NODES + x;
			cnt = s->cnt[AWB_ALL][i];
			s->zone[0][i] = cnt ? s->r[AWB_ALL][i] / cnt : 0;
			s->zone[1][i] = cnt ? s->g[AWB_ALL][i] / cnt : 0;
			s->zone[2][i] = cnt ? s->b[AWB_ALL][i] / cnt : 0;

			for (set = 0; set < AWB_SETS; set++) {
				if (s->cnt[set][i] <= p->pixel_cnt_th) {
					s->rgbg[set][i] = 0;
					s->rgbg[set][AWB_ZONES + i] = 0;
					s->pix_cnt[set][i] = 0;
				}
			}
		}
	}
}

/* the weights by saturation: the least colour compared to the largest, or to the mean of all */
static void awb_update_saturation(const struct awb_param *p, struct awb_state *s)
{
	u32 q = p->q;
	int x, y;

	for (y = 0; y < p->rows; y++) {
		for (x = 0; x < p->cols; x++) {
			int i = y * AWB_NODES + x;
			/* the original scaled red and blue with 1.0, modulo 2^32 */
			u32 r = s->r[AWB_WHITE][i] << q >> q, b = s->b[AWB_WHITE][i] << q >> q;
			u32 g = s->g[AWB_WHITE][i], least = min3(r, g, b);

			if (least == 0 || s->cnt[AWB_WHITE][i] <= p->pixel_cnt_th)
				s->sat[i] = 1;
			else
				s->sat[i] = (least << q) /
					    (p->saturation[0] == 1 ? max3(r, g, b) : (r + g + b) / 3);
		}
	}
}

/* takes v into a history and returns the weighted mean of the last n */
static u32 awb_smooth(u32 *history, u32 n, u32 v)
{
	u32 sum = 0, weights = 0, i;

	memmove(history, history + 1, (AWB_HISTORY - 1) * sizeof(*history));
	history[AWB_HISTORY - 1] = v;
	for (i = AWB_HISTORY - n; i < AWB_HISTORY; i++) {
		sum += (i + 1) * history[i];
		weights += i + 1;
	}
	return ((weights >> 1) + sum) / weights;
}

/* one of "steps" steps from "from" to "to" */
static u32 awb_step(u32 now, u32 from, u32 to, u32 steps)
{
	return (int)(to - from) / (int)steps + now;
}

/* moves the gains; keep: there is no new target */
static void awb_move_gains(const struct awb_param *p, struct awb_move *m, const u32 *target, u32 frames,
			   bool keep)
{
	u32 diff = awb_abs_diff(m->target[0], target[0]) + awb_abs_diff(m->target[1], target[1]);
	int i;

	/* a new target needs a larger difference when the gains are at rest */
	if (diff <= (m->moving ? p->moving_th : p->rest_th))
		keep = true;
	if (!keep) {
		for (i = 0; i < 2; i++) {
			m->now[i] = awb_step(m->now[i], m->moving ? m->now[i] : m->target[i], target[i], frames);
			m->target[i] = target[i];
		}
		m->moving = 1;
		m->step = 1;
	} else if (!m->moving) {
		m->step = 0;
	} else {
		m->moving = m->step + 1 != frames && frames != 1;
		for (i = 0; i < 2; i++)
			m->now[i] = m->moving ? awb_step(m->now[i], m->now[i], target[i], frames - m->step) :
						m->target[i];
		m->step++;
	}
}

static void awb_algorithm(struct awb_pipe *pipe, const u32 *ct_th, const u32 *ct_para)
{
	struct awb_param *p = pipe->param;
	struct awb_state *s = pipe->state;
	struct awb_move *move = &p->move;
	const u32 *rg = s->history_rg, *bg = s->history_bg;
	const int last = AWB_HISTORY - 1;
	u32 q = p->q, white[2], target[2], frames;
	bool found;
	u16 change;
	int i;

	awb_sum_bins(p, s);
	awb_update_global(p, s);
	awb_update_zones(p, s);
	if (p->saturation[0] == 1 || p->saturation[0] == 2)
		awb_update_saturation(p, s);

	/* nothing to do if the picture stays the same */
	change = awb_abs_diff(s->global[0], s->global_used[0]) + awb_abs_diff(s->global[1], s->global_used[1]);
	if (s->running == 1 && s->stable == 1 && change < p->change_th && s->mode == WB_MODE_AUTO && !s->moa)
		return;
	s->global_used[0] = s->global[0];
	s->global_used[1] = s->global[1];

	white[0] = 1 << q;
	white[1] = 1 << q;
	found = awb_detect(p, s, ct_th, ct_para, white);
	if (s->running == 1) {
		frames = clamp_t(u32, p->smooth_frames, 1, AWB_HISTORY);
		white[0] = awb_smooth(s->history_rg, frames, white[0]);
		white[1] = awb_smooth(s->history_bg, frames, white[1]);
		p->ct = awb_smooth(s->history_ct, frames, p->ct);
		if (rg[last - 1] == rg[last] && bg[last - 1] == bg[last] &&
		    s->mode == WB_MODE_AUTO && !s->moa &&
		    move->target[0] == move->now[0] && move->target[1] == move->now[1]) {
			s->stable = 1;
			return;
		}
	} else {
		for (i = 0; i < AWB_HISTORY; i++) {
			s->history_rg[i] = white[0];
			s->history_bg[i] = white[1];
			s->history_ct[i] = p->ct;
		}
		s->running = 1;
		s->stable = 0;
		frames = 1;
	}

	for (i = 0; i < 2; i++)
		target[i] = awb_round(fix_point_div(q, 1 << q, white[i]), p->qz);
	awb_move_gains(p, move, target, frames, !found);
}

/*
 * The special colours: the first one is that of a face, which the hardware
 * measures; the others are from the parameters.
 */
static void awb_set_spec(const struct awb_pipe *pipe, int i, u32 rg, u32 bg)
{
	struct awb_param *p = pipe->param;
	struct awb_state *s = pipe->state;
	u32 reg = AWB_REG(awb_dev(pipe)), ctl = p->spec_radius[i];

	if (p->spec_en[i] == 1) {
		system_reg_write(reg + AWB_SPEC_RG(i), p->spec_rg[i | 1] << 16 | p->spec_rg[i & ~1]);
		system_reg_write(reg + AWB_SPEC_BG(i), p->spec_bg[i | 1] << 16 | p->spec_bg[i & ~1]);
		ctl |= s->spec_en[i] << 16;
	} else {
		s->spec_rg[i] = (fix_point_mult2_32(10, rg << 2, p->wb_static[0]) + 2) >> 2;
		s->spec_bg[i] = (fix_point_mult2_32(10, bg << 2, p->wb_static[1]) + 2) >> 2;
	}
	system_reg_write(reg + AWB_SPEC_CTL(i), ctl);
}

static void awb_update_specs(const struct awb_pipe *pipe)
{
	struct awb_param *p = pipe->param;
	struct awb_state *s = pipe->state;
	u32 reg = AWB_REG(awb_dev(pipe)), r, g, b, rg, bg;
	int i;

	memcpy(s->spec_en, p->spec_en, sizeof(s->spec_en));
	/* a new face's sums are there after two frames */
	if (s->face_enable == 1 && s->face_frames < 2)
		s->face_frames++;
	for (i = 0; i < AWB_SPECS; i++) {
		if (i > 0 && i < AWB_SPECS / 2)
			continue;
		rg = p->spec_rg[i];
		bg = p->spec_bg[i];
		if (i == 0 && p->spec_en[0]) {
			if (s->face_enable == 1 && s->face_frames >= 2) {
				r = system_reg_read(reg + AWB_FACE_R);
				g = system_reg_read(reg + AWB_FACE_G);
				b = system_reg_read(reg + AWB_FACE_B);
				rg = g ? (r << 8) / g : 0;
				bg = g ? (b << 8) / g : 0;
				p->spec_rg[0] = rg;
				p->spec_bg[0] = bg;
			} else {
				s->spec_en[0] = 0;
			}
		}
		if (s->spec_en[i])
			awb_set_spec(pipe, i, rg, bg);
		else
			system_reg_write(reg + AWB_SPEC_CTL(i), p->spec_radius[i]);
	}
}

static int awb_process(int dev, int event_id)
{
	struct awb_pipe *pipe = &awb_pipes[dev];
	struct awb_param *p = pipe->param;
	struct awb_state *s = pipe->state;
	struct tisp_event event = { .id = event_id };
	const u32 *ct_th, *ct_para;

	/* the event may come after deinit */
	if (!p || !s)
		return 0;

	p->ct_last = p->ct;
	s->ct_para_outdoor[0] = p->ct_para_outdoor[0];
	s->ct_para_outdoor[1] = p->ct_para_outdoor[1] << p->qz;
	s->ct_para_indoor[0] = p->ct_para_indoor[0];
	s->ct_para_indoor[1] = p->ct_para_indoor[1] << p->qz;
	s->light_num[0] = 0;		/* the lights are lamps */
	s->light_num[1] = p->light_num[1];
	ct_para = s->ct_para_outdoor;
	if (s->ev < p->ev_mode[0]) {
		ct_th = p->ct_th_outdoor_high;
	} else if (s->ev < p->ev_mode[1]) {
		ct_th = p->ct_th_outdoor_low;
	} else {
		s->light_num[0] = p->light_num[0];
		ct_th = p->ct_th_indoor;
		ct_para = s->ct_para_indoor;
	}

	awb_update_specs(pipe);
	awb_algorithm(pipe, ct_th, ct_para);
	if (pipe->custom_en == 1)
		private_complete(&awb_algo_comp[dev]);
	awb_set_gain(pipe);

	event.arg[0] = p->ct;
	tisp_event_push(dev, &event);
	return 0;
}

static int awb_main_process(void)
{
	return awb_process(TISP_MAIN, TISP_EVENT_MAIN_CT);
}

static int awb_sec_process(void)
{
	return awb_process(TISP_SEC, TISP_EVENT_SEC_CT);
}

/* ---- start and end ---- */

/* the state stays when the sensor stops, and the user can set something before the start */
static int awb_alloc_state(struct awb_pipe *pipe)
{
	struct awb_state *s = pipe->state;
	int i;

	if (s)
		return 0;
	s = private_vmalloc(sizeof(*s));
	if (!s)			/* the original did not look */
		return -ENOMEM;
	memset(s, 0, sizeof(*s));
	for (i = 0; i < AWB_ZONES; i++)
		s->sat[i] = 1;
	s->ct_para_outdoor[1] = 512;
	s->ct_para_indoor[1] = 512;
	s->ev_weight[1] = 8;
	s->ev_weight[2] = 8;
	s->ev = 400;
	s->tgain = 1024;
	s->manual_ct = AWB_CT_DEFAULT;
	for (i = 0; i < 2; i++) {
		s->trend[i] = 1024;
		s->user_gain[i] = WB_ONE;
		s->global[i] = WB_ONE;
		s->global_last[i] = WB_ONE;
		s->global_used[i] = WB_ONE;
		s->result[i] = WB_ONE;
		s->result_last[i] = WB_ONE;
	}
	for (i = 0; i < AWB_HISTORY; i++) {
		s->history_rg[i] = 1024;
		s->history_bg[i] = 1024;
		s->history_ct[i] = AWB_CT_DEFAULT;
	}
	pipe->state = s;
	return 0;
}

static int awb_init(int dev, u16 width, u16 height)
{
	struct awb_pipe *pipe = &awb_pipes[dev];
	int ret;

	BUILD_BUG_ON(sizeof(struct awb_param) != TISP_AWB_PARAM_SIZE);

	ret = awb_alloc_state(pipe);
	if (ret)
		return ret;
	pipe->param = private_vmalloc(sizeof(*pipe->param));
	if (!pipe->param)
		return -ENOMEM;
	memset(pipe->param, 0, sizeof(*pipe->param));
	pipe->state->width = width;
	pipe->state->height = height;
	awb_params_refresh(pipe, tparamsN[dev]->awb);
	if (!pipe->state->frz) {
		awb_set_hardware_param(pipe);
		awb_set_gain(pipe);
	}
	return 0;
}

int tisp_awb_main_init(u16 width, u16 height)
{
	int ret = awb_init(TISP_MAIN, width, height);

	if (ret)
		return ret;
	system_irq_func_set(AWB_IRQ_MAIN, awb_main_interrupt);
	tisp_event_set_cb(TISP_MAIN, AWB_EVENT_MAIN, awb_main_process);
	return 0;
}

int tisp_awb_sec_init(u16 width, u16 height)
{
	int ret = awb_init(TISP_SEC, width, height);

	if (ret)
		return ret;
	system_irq_func_set(AWB_IRQ_SEC, awb_sec_interrupt);
	tisp_event_set_cb(TISP_SEC, AWB_EVENT_SEC, awb_sec_process);
	return 0;
}

static int awb_deinit(struct awb_pipe *pipe)
{
	void *state = pipe->state, *param = pipe->param;

	pipe->state = NULL;
	pipe->param = NULL;
	if (state)
		private_vfree(state);
	if (param)
		private_vfree(param);
	return 0;
}

int tisp_awb_main_deinit(void)
{
	return awb_deinit(&awb_pipes[TISP_MAIN]);
}

int tisp_awb_sec_deinit(void)
{
	return awb_deinit(&awb_pipes[TISP_SEC]);
}

/* statistics for only one range of brightness, from the next start on */
void tisp_awb_main_sel_en(u8 enable)
{
	if (!awb_alloc_state(&awb_pipes[TISP_MAIN]))
		awb_pipes[TISP_MAIN].state->bin_mode = enable;
}

void tisp_awb_sec_sel_en(u8 enable)
{
	if (!awb_alloc_state(&awb_pipes[TISP_SEC]))
		awb_pipes[TISP_SEC].state->bin_mode = enable;
}

/* ---- exposure value, gain, new parameters ---- */

static void awb_update_ev_weight(const struct awb_pipe *pipe)
{
	const struct awb_param *p = pipe->param;
	const u32 *x = p->ev_point;
	const u16 *y = p->ev_weight;
	u32 ev = pipe->state->ev, dy;
	u16 w;
	int i;

	if (ev <= x[0]) {
		w = y[0];
	} else if (ev >= x[AWB_EV_POINTS - 1]) {
		w = y[AWB_EV_POINTS - 1];
	} else {
		for (i = 1; i < AWB_EV_POINTS; i++)
			if (ev > x[i - 1] && ev <= x[i])
				break;
		if (i == AWB_EV_POINTS)
			return;
		dy = awb_abs_diff(y[i - 1], y[i]) * (ev - x[i - 1]) / (x[i] - x[i - 1]);
		w = y[i] < y[i - 1] ? y[i - 1] - dy : y[i - 1] + dy;
	}
	for (i = 0; i < AWB_BINS; i++)
		pipe->state->ev_weight[i] = w;
}

static int awb_ev_update(const struct awb_pipe *pipe, u32 ev)
{
	/* AE's events may come after deinit */
	if (!pipe->param || !pipe->state)
		return 0;
	pipe->state->ev = ev >> 10;
	awb_update_ev_weight(pipe);
	return 0;
}

int tisp_awb_main_ev_update(u64 ev)
{
	return awb_ev_update(&awb_pipes[TISP_MAIN], ev);
}

int tisp_awb_sec_ev_update(u64 ev)
{
	return awb_ev_update(&awb_pipes[TISP_SEC], ev);
}

int tisp_awb_tgain_update(int dev, u64 gain)
{
	const struct awb_pipe *pipe = awb_pipe(dev);

	if (!pipe->param || !pipe->state)
		return 0;
	pipe->state->tgain = gain;
	awb_set_thresholds(pipe);
	awb_set_lum_freq(pipe);
	return 0;
}

int tisp_awb_dn_params_refresh(int dev)
{
	struct awb_pipe *pipe = awb_pipe(dev);

	pipe->state->running = 0;
	pipe->state->dn_refresh = 1;
	awb_params_refresh(pipe, tparamsN[awb_dev(pipe)]->awb);
	/* always the main pipe's freeze; there may be none if only the second one runs */
	if (!awb_pipes[TISP_MAIN].state || !awb_pipes[TISP_MAIN].state->frz)
		awb_set_hardware_param(pipe);
	return 0;
}

int tisp_awb_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, awb_pipe(dev)->param, sizeof(struct awb_param));
	*size = sizeof(struct awb_param);
	return 0;
}

int tisp_awb_param_array_set(int dev, const void *buf)
{
	struct awb_pipe *pipe = awb_pipe(dev);

	pipe->state->moa = 1;
	awb_params_refresh(pipe, buf);
	if (!pipe->state->frz)
		awb_set_hardware_param(pipe);
	awb_update_ev_weight(pipe);
	return 0;
}

/* ---- the user's settings ---- */

int tisp_awb_set_mode(int dev, const struct tisp_wb_mode *mode)
{
	/* white points of the kinds of light */
	static const u16 light[][2] = {
		{ 256, 256 }, { 351, 168 }, { 158, 433 }, { 205, 332 }, { 177, 400 }, { 312, 203 }, { 133, 477 },
	};
	struct awb_pipe *pipe = awb_pipe(dev);
	struct awb_state *s = pipe->state;
	struct tisp_wb_mode *m = &pipe->wb_mode;
	const u32 *wb_static = pipe->param->wb_static;

	if (mode->mode == WB_MODE_AUTO) {
		m->mode = mode->mode;
	} else if (mode->mode == WB_MODE_MANUAL || mode->mode == WB_MODE_TENDENCY) {
		m->mode = mode->mode;
		m->gain = mode->gain;
	} else if (mode->mode < WB_MODE_TENDENCY) {
		m->mode = mode->mode;
		m->gain.rgain = fix_point_mult2_32(10, wb_static[0], light[mode->mode - WB_MODE_LIGHT][0]);
		m->gain.bgain = fix_point_mult2_32(10, wb_static[1], light[mode->mode - WB_MODE_LIGHT][1]);
	} else {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d::Can not support this mode!!!\n", __func__, __LINE__);
	}
	s->mode = m->mode;
	s->user_gain[0] = m->gain.rgain;
	s->user_gain[1] = m->gain.bgain;
	s->moa = 1;
	return 0;
}

int tisp_awb_get_mode(int dev, struct tisp_wb_mode *mode)
{
	struct awb_pipe *pipe = awb_pipe(dev);
	const struct awb_state *s = pipe->state;
	struct tisp_wb_mode *m = &pipe->wb_mode;

	m->mode = s->mode;
	m->gain.rgain = s->user_gain[0];
	m->gain.bgain = s->user_gain[1];
	m->statis.rgain = s->global[0];
	m->statis.bgain = s->global[1];
	m->global.rgain = s->result[0];
	m->global.bgain = s->result[1];
	*mode = *m;
	return 0;
}

int tisp_awb_get_attr(int dev, struct tisp_wb_attr *attr)
{
	const struct awb_pipe *pipe = awb_pipe(dev);
	const struct awb_state *s = pipe->state;

	attr->freeze = 0;
	attr->ct = pipe->param->ct;
	memset(&attr->custom, 0, sizeof(attr->custom));
	attr->start_enable = 1;
	attr->start.rgain = pipe->param->move.now[0];
	attr->start.bgain = pipe->param->move.now[1];
	if (s->mode == WB_MODE_TENDENCY) {
		attr->mode = WB_MODE_AUTO;
		attr->custom.enable = 1;
	} else {
		attr->mode = s->mode;
		attr->gain.rgain = s->user_gain[0];
		attr->gain.bgain = s->user_gain[1];
	}
	return 0;
}

/* the gains to begin with, also after the next loading of the day's parameters */
void tisp_awb_set_start(int dev, const struct tisp_wb_gain *gain)
{
	const struct awb_pipe *pipe = awb_pipe(dev);
	struct awb_param *day = (struct awb_param *)tparams_day[awb_dev(pipe)]->awb;
	struct awb_move *move = &pipe->param->move;

	move->target[0] = move->now[0] = gain->rgain;
	move->target[1] = move->now[1] = gain->bgain;
	day->move.target[0] = day->move.now[0] = gain->rgain;
	day->move.target[1] = day->move.now[1] = gain->bgain;
	awb_set_gain(pipe);
}

void tisp_awb_set_frz(int dev, u8 freeze)
{
	awb_pipe(dev)->state->frz = freeze;
}

void tisp_awb_get_frz(int dev, u8 *freeze)
{
	*freeze = awb_pipe(dev)->state->frz;
}

void tisp_awb_set_ct(int dev, const u32 *ct)
{
	awb_pipe(dev)->state->manual_ct = *ct;
}

/* AWB_ZONES weights */
void tisp_awb_set_weight(int dev, const u8 *weight)
{
	const struct awb_pipe *pipe = awb_pipe(dev);

	memcpy(pipe->param->zone_weight, weight, AWB_ZONES);
	pipe->state->running = 0;
}

void tisp_awb_get_weight(int dev, u8 *weight)
{
	memcpy(weight, awb_pipe(dev)->param->zone_weight, AWB_ZONES);
}

void tisp_awb_get_zone(int dev, void *zone)
{
	const struct awb_state *s = awb_pipe(dev)->state;

	memcpy(zone, s->zone, sizeof(s->zone));
}

int tisp_awb_get_global_statis(int dev, struct tisp_wb_global_statis *statis)
{
	const struct awb_state *s = awb_pipe(dev)->state;

	statis->weighted.rgain = s->result[0];
	statis->weighted.bgain = s->result[1];
	statis->global.rgain = s->global[0];
	statis->global.bgain = s->global[1];
	return 0;
}

void tisp_awb_set_statis_localtion(int dev, const struct tisp_statis_location *location)
{
	const struct awb_pipe *pipe = awb_pipe(dev);
	struct awb_param *p = pipe->param;

	/* more zones would overrun all tables */
	p->vstart = location->start_v;
	p->rows = min_t(u16, location->node_v, AWB_NODES);
	p->hstart = location->start_h;
	p->cols = min_t(u16, location->node_h, AWB_NODES);
	pipe->state->running = 0;
}

/* the middle 5/6 of 5/6 of a side of the face's rectangle */
static void awb_shrink(u16 *start, u16 *end)
{
	*start += (*end - *start) / 6;
	*end = *start + (*end - *start) * 5 / 6;
}

static int awb_face_pos(struct awb_pipe *pipe, int enable, u32 x0, u32 x1, u32 y0, u32 y1)
{
	struct awb_state *s = pipe->state;
	u32 reg = AWB_REG(awb_dev(pipe));
	u16 left = max_t(u16, min(x0, x1), 2), right = max_t(u32, x1, 2);
	u16 top = max_t(u16, min(y0, y1), 2), bottom = max_t(u32, y1, 2);
	int i;

	for (i = 0; i < 2; i++) {
		awb_shrink(&left, &right);
		awb_shrink(&top, &bottom);
		if ((right - left) * (bottom - top) / 4 < (u32)s->width * s->height >> 3)
			break;
	}
	if (enable == 1) {
		system_reg_write(reg + AWB_FACE_Y, bottom << 16 | top);
		system_reg_write(reg + AWB_FACE_X, right << 16 | left);
	} else {
		system_reg_write(reg + AWB_FACE_Y, AWB_FACE_NONE);
		system_reg_write(reg + AWB_FACE_X, AWB_FACE_NONE);
	}
	system_reg_write(reg + AWB_UPDATE, 1);
	s->face_enable = enable == 1;
	if (enable == 1)
		s->face_frames = 0;
	s->moa = 1;
	return 0;
}

int tisp_awb_main_face_pos(int enable, u32 x0, u32 x1, u32 y0, u16 y1)
{
	return awb_face_pos(&awb_pipes[TISP_MAIN], enable, x0, x1, y0, y1);
}

int tisp_awb_sec_face_pos(int enable, u32 x0, u32 x1, u32 y0, u16 y1)
{
	return awb_face_pos(&awb_pipes[TISP_SEC], enable, x0, x1, y0, y1);
}

/* ---- an algorithm in user space ---- */

void tisp_awb_algo_init(int dev, int enable, struct tisp_awb_algo_info *info)
{
	struct awb_pipe *pipe = awb_pipe(dev);

	pipe->custom_en = enable;
	if (enable == 1) {
		info->enable = enable;
		info->start_h = pipe->param->hstart;
		info->start_v = pipe->param->vstart;
		info->node_h = pipe->param->cols;
		info->node_v = pipe->param->rows;
		memset(info->reserved1, 0, sizeof(info->reserved1));	/* was a piece of the stack */
		info->change = enable;
	}
}

void tisp_awb_algo_handle(int dev, const struct tisp_awb_algo_result *result)
{
	struct tisp_wb_attr attr = {
		.mode = WB_MODE_MANUAL,
		.gain = { result->rgain, result->bgain },
		.ct = result->ct,
	};

	if (result->change == 1)
		tisp_s_awb_attr(dev, &attr);
}

void tisp_awb_algo_deinit_internal(int dev)
{
	if (awb_pipe(dev)->custom_en == 1)
		awb_pipe(dev)->custom_en = 0;
}
