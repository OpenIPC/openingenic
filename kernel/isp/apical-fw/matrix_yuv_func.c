/*
 * The YUV matrices of the three picture pipes: colour mode, hue, saturation,
 * contrast and brightness in RGB, and behind them RGB to YUV.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include <apical-isp/apical_isp_config.h>
#include "apical_command_api.h"

#define ONE		256		/* 1.0 in the matrices */
#define HUE_NEUTRAL	180

/* cos(0) to cos(90 degrees), 14 fractional bits */
static const s16 cos_table[91] = {
	16384, 16382, 16374, 16362, 16344, 16322, 16294, 16262, 16225, 16182,
	16135, 16083, 16026, 15964, 15897, 15826, 15749, 15668, 15582, 15491,
	15396, 15296, 15191, 15082, 14968, 14849, 14726, 14598, 14466, 14330,
	14189, 14044, 13894, 13741, 13583, 13421, 13255, 13085, 12911, 12733,
	12551, 12365, 12176, 11982, 11786, 11585, 11381, 11174, 10963, 10749,
	10531, 10311, 10087, 9860, 9630, 9397, 9162, 8923, 8682, 8438,
	8192, 7943, 7692, 7438, 7182, 6924, 6664, 6402, 6138, 5872,
	5604, 5334, 5063, 4790, 4516, 4240, 3964, 3686, 3406, 3126,
	2845, 2563, 2280, 1997, 1713, 1428, 1143, 857, 572, 286,
	0,
};

/* each element of the hue matrix is c[0] + c[1] * cos + c[2] * sin, 14 fractional bits */
static const s16 hue_coef[9][3] = {
	{ 4899, 11485, 2748 }, { 9617, -9617, 5395 }, { 1868, -1868, -8144 },
	{ 4899, -4899, -5376 }, { 9617, 6767, 581 }, { 1868, -1868, 4795 },
	{ 4899, -4899, 20473 }, { 9617, -9617, -17143 }, { 1868, 14516, -3329 },
};

static const s16 identity[MATRIX_YUV_LEN] = {
	ONE, 0, 0,
	0, ONE, 0,
	0, 0, ONE,
	0, 0, 0,
};

/* what more saturation adds to the identity */
static const s16 saturation_delta[MATRIX_YUV_LEN] = {
	179, -149, -28,
	-76, 104, -29,
	-75, -148, 226,
	0, 0, 0,
};

static const s16 sepia[MATRIX_YUV_LEN] = {
	117, 21, 5,
	32, 112, 5,
	32, 32, 5,
	211, 0, 0,
};

/* angle: 0 to 360, 180 is no change; anything above gives a grey picture */
static void matrix_compute_hue_saturation(u16 angle, s16 *m)
{
	int cosine = 0, sine = 0;
	int i;

	if (angle < 90) {
		cosine = -cos_table[angle];
		sine = -cos_table[90 - angle];
	} else if (angle < 180) {
		cosine = cos_table[180 - angle];
		sine = -cos_table[angle - 90];
	} else if (angle <= 270) {
		cosine = cos_table[angle - 180];
		sine = cos_table[270 - angle];
	} else if (angle <= 360) {
		cosine = -cos_table[360 - angle];
		sine = cos_table[angle - 270];
	}

	memcpy(m, identity, sizeof(identity));
	for (i = 0; i < 9; i++) {
		s16 v = (hue_coef[i][1] * cosine >> 15) + (hue_coef[i][2] * sine >> 15) +
			(hue_coef[i][0] >> 1);

		m[i] = v >> 5;
	}
}

/* composite = m * composite; the offsets are limited before m's are added */
void update_composite_matrix(const s16 *m, s16 *composite)
{
	s16 product[9], offset[3];
	int row, col, k;

	for (row = 0; row < 3; row++) {
		for (col = 0; col < 3; col++) {
			int sum = 0;

			for (k = 0; k < 3; k++)
				sum += m[row * 3 + k] * composite[k * 3 + col] >> 8;
			product[row * 3 + col] = sum;
		}
	}
	memcpy(composite, product, sizeof(product));

	for (row = 0; row < 3; row++) {
		int sum = 0;

		for (k = 0; k < 3; k++)
			sum += m[row * 3 + k] * composite[9 + k] >> 8;
		offset[row] = sum;
	}
	for (row = 0; row < 3; row++)
		composite[9 + row] = clamp_t(int, offset[row], -1023, 1023) + m[9 + row];
}

/* the matrix of one pipe, as its registers want it */
void compute_transfrom_matrix(struct matrix_yuv_fsm *fsm, s16 *out, u8 format)
{
	int i;

	memcpy(out, identity, sizeof(identity));
	update_composite_matrix(fsm->color_mode_matrix, out);
	update_composite_matrix(fsm->hue_matrix, out);
	update_composite_matrix(fsm->saturation_matrix, out);
	update_composite_matrix(fsm->contrast_matrix, out);
	update_composite_matrix(fsm->brightness_matrix, out);

	if (format != PIPE_OUT_RGB) {
		const u16 *rgb2yuv = _GET_USHORT_PTR(_CALIBRATION_RGB2YUV_CONVERSION);

		for (i = 0; i < MATRIX_YUV_LEN; i++)
			fsm->rgb2yuv_matrix[i] = direct_to_complement(rgb2yuv[i]);
		update_composite_matrix(fsm->rgb2yuv_matrix, out);
	}

	for (i = 0; i < 9; i++)
		out[i] = complement_to_direct(clamp_t(int, out[i], -511, 512));
	for (i = 9; i < MATRIX_YUV_LEN; i++) {
		int v = clamp_t(int, out[i], -1023, 1023);

		out[i] = v < 0 ? v + 2048 : v;	/* 11 bits, two's complement */
	}
}

static void set_diagonal(s16 *m, int diagonal, int offset)
{
	int i;

	memset(m, 0, MATRIX_YUV_LEN * sizeof(*m));
	for (i = 0; i < 3; i++) {
		m[i * 4] = diagonal;
		m[9 + i] = offset;
	}
}

void matrix_yuv_recompute(struct matrix_yuv_fsm *fsm)
{
	s16 *mode = fsm->color_mode_matrix;
	int strength, i;

	switch (fsm->color_mode) {
	case BLACK_AND_WHITE:
		/* luma three times */
		for (i = 0; i < 9; i++)
			mode[i] = fsm->rgb2yuv_matrix[i % 3];
		memset(mode + 9, 0, 3 * sizeof(*mode));
		break;
	case NEGATIVE:
		set_diagonal(mode, -ONE, 1023);
		break;
	case SEPIA:
		memcpy(mode, sepia, sizeof(sepia));
		break;
	case NORMAL:
	case VIVID:
	default:
		set_diagonal(mode, ONE, 0);
		break;
	}

	/* 127 and 128 are both neutral */
	strength = fsm->brightness_strength;
	if (strength < 128)
		strength = (strength - 127) * 1023 / 127;
	else
		strength = (strength - 128) * 1023 / 127;
	set_diagonal(fsm->brightness_matrix, ONE, strength);

	/* around the middle of 10 bits */
	strength = fsm->contrast_strength;
	set_diagonal(fsm->contrast_matrix, strength * 2, (128 - strength) * 4);

	strength = (fsm->saturation_strength - 128) * 2;
	for (i = 0; i < MATRIX_YUV_LEN; i++)
		fsm->saturation_matrix[i] = (saturation_delta[i] * strength >> 8) + identity[i];

	matrix_compute_hue_saturation(fsm->hue_correction, fsm->hue_matrix);

	compute_transfrom_matrix(fsm, fsm->fr_matrix, fsm->fr_pipe_output_format);
	compute_transfrom_matrix(fsm, fsm->ds1_matrix, fsm->ds1_pipe_output_format);
	compute_transfrom_matrix(fsm, fsm->ds2_matrix, fsm->ds2_pipe_output_format);
}

/* the same registers three times, under the names of the pipe */
#define DEFINE_CS_CONV_WRITE(pipe)							\
static void pipe##_cs_conv_write(const s16 *m, u8 format)				\
{											\
	int downsample_h = format == PIPE_OUT_YUV422 || format == PIPE_OUT_YUV420;	\
	int downsample_v = format == PIPE_OUT_YUV420;					\
											\
	apical_isp_##pipe##_cs_conv_coefft_11_write(m[0]);				\
	apical_isp_##pipe##_cs_conv_coefft_12_write(m[1]);				\
	apical_isp_##pipe##_cs_conv_coefft_13_write(m[2]);				\
	apical_isp_##pipe##_cs_conv_coefft_21_write(m[3]);				\
	apical_isp_##pipe##_cs_conv_coefft_22_write(m[4]);				\
	apical_isp_##pipe##_cs_conv_coefft_23_write(m[5]);				\
	apical_isp_##pipe##_cs_conv_coefft_31_write(m[6]);				\
	apical_isp_##pipe##_cs_conv_coefft_32_write(m[7]);				\
	apical_isp_##pipe##_cs_conv_coefft_33_write(m[8]);				\
	apical_isp_##pipe##_cs_conv_coefft_o1_write(m[9]);				\
	apical_isp_##pipe##_cs_conv_coefft_o2_write(m[10]);				\
	apical_isp_##pipe##_cs_conv_coefft_o3_write(m[11]);				\
	apical_isp_##pipe##_cs_conv_enable_matrix_write(1);				\
	apical_isp_##pipe##_cs_conv_enable_filter_write(downsample_h);			\
	apical_isp_##pipe##_cs_conv_enable_horizontal_downsample_write(downsample_h);	\
	apical_isp_##pipe##_cs_conv_enable_vertical_downsample_write(downsample_v);	\
}

DEFINE_CS_CONV_WRITE(fr)
DEFINE_CS_CONV_WRITE(ds1)
DEFINE_CS_CONV_WRITE(ds2)

void matrix_yuv_coefft_write_to_hardware(struct matrix_yuv_fsm *fsm)
{
	fr_cs_conv_write(fsm->fr_matrix, fsm->fr_pipe_output_format);
	ds1_cs_conv_write(fsm->ds1_matrix, fsm->ds1_pipe_output_format);
	ds2_cs_conv_write(fsm->ds2_matrix, fsm->ds2_pipe_output_format);
}

void matrix_yuv_update(struct matrix_yuv_fsm *fsm)
{
	matrix_yuv_recompute(fsm);
	matrix_yuv_coefft_write_to_hardware(fsm);
}

void matrix_yuv_initialize(struct matrix_yuv_fsm *fsm)
{
	fsm->saturation_strength = 128;
	fsm->contrast_strength = 128;
	fsm->brightness_strength = 128;
	fsm->hue_correction = HUE_NEUTRAL;
	fsm->reserved_165[0] = 64;
	fsm->reserved_165[1] = 64;
	fsm->reserved_165[2] = 64;
	fsm->color_mode = NORMAL;

	memcpy(fsm->rgb2yuv_matrix, identity, sizeof(identity));
	memcpy(fsm->brightness_matrix, identity, sizeof(identity));
	memcpy(fsm->contrast_matrix, identity, sizeof(identity));
	memcpy(fsm->hue_matrix, identity, sizeof(identity));
	memcpy(fsm->fr_matrix, identity, sizeof(identity));
	memcpy(fsm->ds1_matrix, identity, sizeof(identity));
	memcpy(fsm->ds2_matrix, identity, sizeof(identity));
}
