/*
 * The colour matrix: colour correction for the light source, saturation, and the
 * mesh shading tables that go with it.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include <apical-isp/apical_isp_config.h>
#include <apical-isp/apical_shading_mem_config.h>
#include "apical_modulation.h"

#define MESH_SIZE	32		/* nodes in a row, and rows */
#define MESH_PAGES	3		/* R, G, B */
#define MESH_BANKS	4		/* light sources: a byte each in a word of the memory */

/* banks to blend: n and n + 1 */
enum mesh_bank {
	MESH_BANK_A,
	MESH_BANK_TL84,
	MESH_BANK_D65,
};

const u16 alpha_delta = 10;

static const s16 identity[9] = {
	256, 0, 0,
	0, 256, 0,
	0, 0, 256,
};

/* every colour becomes its luma */
static const s16 luma[9] = {
	76, 150, 29,
	76, 150, 29,
	76, 150, 29,
};

static void mesh_alpha_bank_write(enum mesh_bank bank)
{
	apical_isp_mesh_shading_mesh_alpha_bank_r_write(bank);
	apical_isp_mesh_shading_mesh_alpha_bank_g_write(bank);
	apical_isp_mesh_shading_mesh_alpha_bank_b_write(bank);
}

static void mesh_alpha_write(u8 alpha)
{
	apical_isp_mesh_shading_mesh_alpha_r_write(alpha);
	apical_isp_mesh_shading_mesh_alpha_g_write(alpha);
	apical_isp_mesh_shading_mesh_alpha_b_write(alpha);
}

/* all gains together, log2 with 8 fractional bits */
static u16 total_gain_log2(struct apical_isp *isp)
{
	return (isp->cmos.again_log2 + isp->cmos.dgain_log2 + isp->cmos.isp_dgain_log2) >> 8;
}

void mesh_shading_modulate_strength(struct color_matrix_fsm *fsm)
{
	const modulation_entry_t *table = _GET_MOD_ENTRY16_PTR(_CALIBRATION_MESH_SHADING_STRENGTH);
	int len = _GET_ROWS(_CALIBRATION_MESH_SHADING_STRENGTH);

	apical_isp_mesh_shading_mesh_strength_write(
		calc_modulation_u16(total_gain_log2(fsm->isp), table, len));
}

void saturation_modulate_strength(struct color_matrix_fsm *fsm)
{
	struct apical_isp *isp = fsm->isp;
	u32 id = _GET_HDR_TABLE_INDEX(_CALIBRATION_SATURATION_STRENGTH_START,
				      isp->general.wdr_mode);

	stab.global_saturation_target = calc_modulation_u16(total_gain_log2(isp),
							    _GET_MOD_ENTRY16_PTR(id),
							    _GET_ROWS(id));
}

void color_matrix_fsm_process_interrupt(struct color_matrix_fsm *fsm, u8 irq)
{
}

/* a: rows x inner, b: inner x cols; 8 fractional bits */
void matrix_matrix_multiply(const s16 *a, const s16 *b, s16 *out, int rows, int inner, int cols)
{
	int row, col, i;

	for (row = 0; row < rows; row++) {
		for (col = 0; col < cols; col++) {
			int sum = 0;

			for (i = 0; i < inner; i++)
				sum += a[row * inner + i] * b[i * cols + col] >> 8;
			out[row * cols + col] = sum;
		}
	}
}

/* the vector is unsigned */
void matrix_vector_multiply(const s16 *a, const u16 *v, s16 *out, int rows, int cols)
{
	int row, i;

	for (row = 0; row < rows; row++) {
		int sum = 0;

		for (i = 0; i < cols; i++)
			sum += a[row * cols + i] * v[i] >> 8;
		out[row] = sum;
	}
}

u16 complement_to_direct(s16 v)
{
	return v < 0 ? -v | 0x8000 : v;
}

s16 direct_to_complement(u16 v)
{
	int magnitude = v & 0x7fff;

	return v & 0x8000 ? -magnitude : magnitude;
}

void color_matrix_recalculate(struct color_matrix_fsm *fsm)
{
	int strength, i;

	if (!stab.global_manual_saturation)
		saturation_modulate_strength(fsm);

	/* 128 is neutral, 0 is grey */
	strength = stab.global_saturation_target * 2;
	for (i = 0; i < 9; i++)
		fsm->saturation[i] = ((identity[i] * strength + 128) >> 8) +
				     ((luma[i] * (256 - strength) + 128) >> 8);

	matrix_matrix_multiply(fsm->saturation, fsm->ccm, fsm->matrix, 3, 3, 3);
	for (i = 0; i < 9; i++)
		fsm->matrix[i] = complement_to_direct(fsm->matrix[i]);
}

void color_matrix_setup(s16 *m, u16 rr, u16 rg, u16 rb, u16 gr, u16 gg, u16 gb, u16 br, u16 bg,
			u16 bb)
{
	m[0] = direct_to_complement(rr);
	m[1] = direct_to_complement(rg);
	m[2] = direct_to_complement(rb);
	m[3] = direct_to_complement(gr);
	m[4] = direct_to_complement(gg);
	m[5] = direct_to_complement(gb);
	m[6] = direct_to_complement(br);
	m[7] = direct_to_complement(bg);
	m[8] = direct_to_complement(bb);
}

void shading_mesh_reload(u32 wdr_mode)
{
	/* the fourth bank repeats the third */
	static const u16 table_id[MESH_BANKS][MESH_PAGES] = {
		{ _CALIBRATION_SHADING_LS_A_R_START, _CALIBRATION_SHADING_LS_A_G_START,
		  _CALIBRATION_SHADING_LS_A_B_START },
		{ _CALIBRATION_SHADING_LS_TL84_R_START, _CALIBRATION_SHADING_LS_TL84_G_START,
		  _CALIBRATION_SHADING_LS_TL84_B_START },
		{ _CALIBRATION_SHADING_LS_D65_R_START, _CALIBRATION_SHADING_LS_D65_G_START,
		  _CALIBRATION_SHADING_LS_D65_B_START },
		{ _CALIBRATION_SHADING_LS_D65_R_START, _CALIBRATION_SHADING_LS_D65_G_START,
		  _CALIBRATION_SHADING_LS_D65_B_START },
	};
	const u8 *mesh[MESH_BANKS];
	int bypass_mirror = apical_isp_top_bypass_mirror_read();
	int page, bank, x, y;

	apical_isp_top_bypass_mesh_shading_write(0);
	apical_isp_mesh_shading_mesh_page_r_write(0);
	apical_isp_mesh_shading_mesh_page_g_write(1);
	apical_isp_mesh_shading_mesh_page_b_write(2);
	apical_isp_mesh_shading_mesh_width_write(MESH_SIZE - 1);
	apical_isp_mesh_shading_mesh_height_write(MESH_SIZE - 1);
	apical_isp_mesh_shading_mesh_scale_write(1);
	apical_isp_mesh_shading_mesh_alpha_mode_write(2);

	for (page = 0; page < MESH_PAGES; page++) {
		for (bank = 0; bank < MESH_BANKS; bank++)
			mesh[bank] = _GET_UCHAR_PTR(_GET_HDR_TABLE_INDEX(table_id[bank][page],
									 wdr_mode));

		for (y = 0; y < MESH_SIZE; y++) {
			for (x = 0; x < MESH_SIZE; x++) {
				int node = y * MESH_SIZE + x;
				/* a mirrored picture needs a mirrored mesh */
				int column = bypass_mirror ? x : MESH_SIZE - 1 - x;

				apical_shading_mem_array_data_write(
					(page * MESH_SIZE + y) * MESH_SIZE + column,
					mesh[0][node] | mesh[1][node] << 8 |
					mesh[2][node] << 16 | mesh[3][node] << 24);
			}
		}
	}

	apical_isp_mesh_shading_enable_write(1);
	apical_isp_mesh_shading_mesh_show_write(0);
}

void shading_mesh_load(u32 wdr_mode)
{
	/* the two linear modes share the tables */
	if (wdr_mode == WDR_MODE_FS_LIN)
		wdr_mode = WDR_MODE_LINEAR;
	shading_mesh_reload(wdr_mode);
}

/* DMA formats 10 to 14, and planes 1 and 2 of 13 and 14 */
u8 is_yuv_format(u16 format)
{
	switch (format) {
	case DMA_FORMAT_YUY2:
	case DMA_FORMAT_UYVY:
	case DMA_FORMAT_Y210:
	case DMA_FORMAT_NV12_Y:
	case DMA_FORMAT_YV12_Y:
	case 13 | 0x100:
	case DMA_FORMAT_YV12_U:
	case 13 | 0x200:
	case DMA_FORMAT_YV12_V:
		return 1;
	}
	return 0;
}

void shading_mesh_init(void)
{
}

void color_matrix_write(struct color_matrix_fsm *fsm)
{
	const u16 *m = (const u16 *)fsm->matrix;

	if (fsm->manual_ccm) {
		mesh_alpha_bank_write(MESH_BANK_D65);
		mesh_alpha_write(0);
		m = fsm->manual_matrix;
	}
	apical_isp_matrix_rgb_coefft_r_r_write(m[0]);
	apical_isp_matrix_rgb_coefft_r_g_write(m[1]);
	apical_isp_matrix_rgb_coefft_r_b_write(m[2]);
	apical_isp_matrix_rgb_coefft_g_r_write(m[3]);
	apical_isp_matrix_rgb_coefft_g_g_write(m[4]);
	apical_isp_matrix_rgb_coefft_g_b_write(m[5]);
	apical_isp_matrix_rgb_coefft_b_r_write(m[6]);
	apical_isp_matrix_rgb_coefft_b_g_write(m[7]);
	apical_isp_matrix_rgb_coefft_b_b_write(m[8]);
}

static const s16 *ccm_of_source(const struct color_matrix_fsm *fsm, u8 source)
{
	switch (source) {
	case AWB_LIGHT_SOURCE_A:
		return fsm->ccm_a;
	case AWB_LIGHT_SOURCE_D40:
		return fsm->ccm_d40;
	case AWB_LIGHT_SOURCE_D50:
		return fsm->ccm_d50;
	default:
		return fsm->ccm_one;
	}
}

/* one step on the way from one correction matrix to the other */
static void color_matrix_blend(struct color_matrix_fsm *fsm)
{
	const s16 *from = ccm_of_source(fsm, fsm->ccm_source_prev);
	const s16 *to = ccm_of_source(fsm, fsm->ccm_source);
	int frames = fsm->transition_frames;
	int i;

	if (frames < 2)
		return;
	for (i = 0; i < 9; i++)
		fsm->ccm[i] = from[i] + (to[i] - from[i]) * (frames - fsm->transition_left) /
					(frames - 1);
}

/* blend the bank with the next one; alpha stays when the limits are the same */
static void shading_blend(struct color_matrix_fsm *fsm, enum mesh_bank bank, int min, int max)
{
	mesh_alpha_bank_write(bank);
	if (max != min)
		fsm->shading_alpha = (fsm->isp->awb.temperature - min) * 255 / (max - min);
}

static void shading_follow_temperature(struct color_matrix_fsm *fsm)
{
	int temperature = fsm->isp->awb.temperature;

	if (temperature < fsm->temp_a_max) {
		mesh_alpha_bank_write(MESH_BANK_A);
		fsm->shading_alpha = 0;
		fsm->shading_range = 1;
	} else if (temperature > fsm->temp_tl84_min && temperature < fsm->temp_tl84_max) {
		mesh_alpha_bank_write(MESH_BANK_TL84);
		fsm->shading_source = 1;
		fsm->shading_alpha = 0;
		fsm->shading_range = 2;
	} else if (temperature > fsm->temp_d65_min) {
		mesh_alpha_bank_write(MESH_BANK_D65);
		fsm->shading_source = 0;
		fsm->shading_alpha = 0;
		fsm->shading_range = 3;
	} else if (temperature > fsm->temp_a_tl84_min && temperature < fsm->temp_a_tl84_max) {
		shading_blend(fsm, MESH_BANK_A, fsm->temp_a_tl84_min, fsm->temp_a_tl84_max);
	} else if (temperature > fsm->temp_tl84_d65_min && temperature < fsm->temp_tl84_d65_max) {
		shading_blend(fsm, MESH_BANK_TL84, fsm->temp_tl84_d65_min,
			      fsm->temp_tl84_d65_max);
	}
}

void color_matrix_update(struct color_matrix_fsm *fsm)
{
	if (fsm->transition_left)
		color_matrix_blend(fsm);

	shading_follow_temperature(fsm);
	mesh_alpha_write(fsm->shading_alpha);

	color_matrix_recalculate(fsm);
	color_matrix_write(fsm);
	mesh_shading_modulate_strength(fsm);

	if (fsm->transition_left)
		fsm->transition_left--;
}

static void color_matrix_load(s16 *m, u32 id)
{
	const u16 *p = _GET_USHORT_PTR(id);

	color_matrix_setup(m, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8]);
}

/* load the correction matrices of the WDR mode */
void color_matrix_change_CCMs(struct color_matrix_fsm *fsm)
{
	u8 mode = fsm->isp->general.wdr_mode;
	int hdr = mode == WDR_MODE_FS_HDR || mode == WDR_MODE_NATIVE;

	color_matrix_load(fsm->ccm_a, hdr ? _CALIBRATION_MT_ABSOLUTE_LS_A_CCM_HDR :
					    _CALIBRATION_MT_ABSOLUTE_LS_A_CCM_LINEAR);
	color_matrix_load(fsm->ccm_d40, hdr ? _CALIBRATION_MT_ABSOLUTE_LS_D40_CCM_HDR :
					      _CALIBRATION_MT_ABSOLUTE_LS_D40_CCM_LINEAR);
	color_matrix_load(fsm->ccm_d50, hdr ? _CALIBRATION_MT_ABSOLUTE_LS_D50_CCM_HDR :
					      _CALIBRATION_MT_ABSOLUTE_LS_D50_CCM_LINEAR);
	color_matrix_setup(fsm->ccm_one, 256, 0, 0, 0, 256, 0, 0, 0, 256);

	if (fsm->transition_left)
		color_matrix_update(fsm);
	else
		memcpy(fsm->ccm, ccm_of_source(fsm, fsm->ccm_source), sizeof(fsm->ccm));
}

void color_matrix_initialize(struct color_matrix_fsm *fsm)
{
	color_matrix_change_CCMs(fsm);
	fsm->reserved_18 = 128;
	fsm->reserved_17 = 0;
	stab.global_saturation_target = CM_SATURATION_TARGET;

	shading_mesh_load(fsm->isp->general.wdr_mode);
	fsm->shading_source = 2;
	fsm->shading_alpha = 0;
	fsm->shading_range = 3;
	mesh_alpha_bank_write(MESH_BANK_D65);
	mesh_alpha_write(0);

	fsm->temp_a_max = 3000;
	fsm->temp_tl84_min = 3900;
	fsm->temp_tl84_max = 4100;
	fsm->temp_d65_min = 4900;
	fsm->temp_a_tl84_min = 2999;
	fsm->temp_a_tl84_max = 3899;
	fsm->temp_tl84_d65_min = 4099;
	fsm->temp_tl84_d65_max = 4899;
}
