/*
 * The ISP firmware of T10, T20 and T30: sharpening strengths and antifog.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_isp_config.h>

#include "apical_command_api.h"
#include "apical_fw.h"
#include "apical_modulation.h"

#define ANTIFOG_HIST_SUM	10000000

/* The gamma table's index for a bin of the histogram. */
static u16 histogramspace_to_gamma_space(int bin)
{
	u32 intervals = _GET_LEN(_CALIBRATION_GAMMA_LINEAR) - 1;

	if (intervals <= ISP_FULL_HISTOGRAM_SIZE)
		return bin / (u8)(ISP_FULL_HISTOGRAM_SIZE / intervals);
	return bin * (u8)((intervals + 1) / ISP_FULL_HISTOGRAM_SIZE);
}

/* The AE's histogram, scaled to the same number of pixels and summed up. */
void au_read_histogram(struct sharpening_fsm *sharp)
{
	const struct AE_fsm *ae = &sharp->isp->ae;
	u32 scale = ANTIFOG_HIST_SUM / ae->hist_sum;
	int i;

	sharp->cum_hist[0] = scale * ae->hist[0];
	for (i = 1; i < ISP_FULL_HISTOGRAM_SIZE; i++)
		sharp->cum_hist[i] = sharp->cum_hist[i - 1] + scale * ae->hist[i];
}

void setup_parameters_to_default(struct sharpening_fsm *sharp)
{
	sharp->black = 0;
	sharp->gain = 256;
	sensor_update_black(&sharp->isp->sensor);
}

void sharpening_initialize(struct sharpening_fsm *sharp)
{
	u8 mode = sharp->isp->general.wdr_mode;
	const modulation_entry_t *table;
	const u16 *gamma;

	/* there are no tables for another mode */
	if (mode >= WDR_MODE_COUNT)
		return;

	gamma = _GET_USHORT_PTR(_CALIBRATION_GAMMA_START + mode);
	sharp->antifog_mode = ANTIFOG_DISABLE;
	sharp->gain = 1023;
	sharp->black = 0;
	sharp->gamma_bits = math_log2(gamma[_GET_LEN(_CALIBRATION_GAMMA_LINEAR) - 1] + 1, 0, 0);
	sharp->initialized = 1;

	/* the tables' ends are the default limits */
	table = _GET_MOD_ENTRY16_PTR(_CALIBRATION_SHARP_ALT_D_START + mode);
	stab.global_maximum_directional_sharpening = table[0].y;
	table += _GET_ROWS(_CALIBRATION_SHARP_ALT_D_START + mode) - 1;
	stab.global_minimum_directional_sharpening = table->y;

	table = _GET_MOD_ENTRY16_PTR(_CALIBRATION_SHARP_ALT_UD_START + mode);
	stab.global_maximum_un_directional_sharpening = table[0].y;
	table += _GET_ROWS(_CALIBRATION_SHARP_ALT_UD_START + mode) - 1;
	stab.global_minimum_un_directional_sharpening = table->y;
}

/* The first bin up to which there are count pixels; 0 if there is none. */
static u16 antifog_find_bin(const struct sharpening_fsm *sharp, u32 count)
{
	int i;

	for (i = 0; i < ISP_FULL_HISTOGRAM_SIZE; i++)
		if (sharp->cum_hist[i] >= count)
			return i;
	return 0;
}

static void antifog_update(struct sharpening_fsm *sharp)
{
	const u16 *gamma;
	u32 total, dark_div, bright_div;
	u16 dark, bright, dark_limit, bright_limit, low, high;
	int black, white, shift, range;

	au_read_histogram(sharp);
	gamma = _GET_USHORT_PTR(_GET_HDR_TABLE_INDEX(_CALIBRATION_GAMMA_START,
						     sharp->isp->general.wdr_mode));

	total = sharp->cum_hist[ISP_FULL_HISTOGRAM_SIZE - 1];
	dark_div = 100 * sharp->dark_scale;
	bright_div = 100 * sharp->bright_scale;
	dark = antifog_find_bin(sharp, sharp->dark_share * total / dark_div);
	dark_limit = antifog_find_bin(sharp, sharp->dark_limit_share * total / dark_div);
	bright_limit = antifog_find_bin(sharp, total - sharp->bright_limit_share * total / bright_div);
	bright = antifog_find_bin(sharp, total - sharp->bright_share * total / bright_div);

	dark = dark > sharp->dark_margin ? dark - sharp->dark_margin : 0;
	low = min(dark, dark_limit);
	high = bright < sharp->bright_full ? (bright << 8) / sharp->bright_full : 255;
	high = max(high, bright_limit);

	/* the tones at the lower edge of low and at the upper edge of high */
	dark = histogramspace_to_gamma_space(low);
	bright = histogramspace_to_gamma_space(high);
	shift = sharp->gamma_bits - 10;
	black = dark ? (gamma[dark] + gamma[dark - 1]) >> 1 : 0;
	black = (u16)(black >> shift);
	white = high == 255 ? gamma[bright] : (gamma[bright] + gamma[bright + 1]) >> 1;
	white = (u16)(white >> shift);

	/* at most double the contrast; both have 10 bits now */
	if (black * 2 >= white)
		white = (u16)(black * 2 + 1);

	if (white != black) {
		range = white - black;
		sharp->black = -(black * 1023 / range);
		sharp->gain = (1023 << 16) / (u32)(range << 8);
	} else {
		sharp->black = 0;
		sharp->gain = 256;
	}
}

/* A demosaic sharpening for the gain and the API's strength. */
static u8 sharpening_calc_strength(struct sharpening_fsm *sharp, u16 gain, u32 table,
				   u32 linear_table, u8 max_strength, u8 min_strength)
{
	/* the number of rows is always the linear table's */
	u32 val = calc_scaled_modulation_u16(gain, max_strength, min_strength,
					     _GET_MOD_ENTRY16_PTR(table),
					     _GET_ROWS(linear_table));

	val = val * sharp->strength_scale >> 7;
	return min_t(u16, val, 255);
}

/* The sharpening of an output from the table of the WDR mode in use. */
static u8 sharpening_lookup(struct sharpening_fsm *sharp, u32 table, u16 gain)
{
	u32 idx = _GET_HDR_TABLE_INDEX(table, sharp->isp->general.wdr_mode);

	/* the number of rows is always the linear table's */
	return calc_modulation_u16(gain, _GET_MOD_ENTRY16_PTR(idx), _GET_ROWS(table));
}

void sharpening_update(struct sharpening_fsm *sharp)
{
	const struct cmos_fsm *cmos = &sharp->isp->cmos;
	u8 mode = sharp->isp->general.wdr_mode;
	u16 gain;

	if (sharp->antifog_mode == ANTIFOG_DISABLE)
		setup_parameters_to_default(sharp);
	else if (sharp->antifog_mode == ANTIFOG_ENABLE)
		antifog_update(sharp);

	/* all gains together, log2, Q8 */
	gain = (cmos->again_log2 + cmos->dgain_log2 + cmos->isp_dgain_log2) >> 8;

	/* WDR_MODE_FS_LIN has tables of its own, but gets the linear ones */
	if (mode != WDR_MODE_FS_HDR && mode != WDR_MODE_NATIVE)
		mode = WDR_MODE_LINEAR;

	if (!stab.global_manual_directional_sharpening)
		stab.global_directional_sharpening_target =
			sharpening_calc_strength(sharp, gain,
				_CALIBRATION_SHARP_ALT_D_START + mode,
				_CALIBRATION_SHARP_ALT_D_LINEAR,
				stab.global_maximum_directional_sharpening,
				stab.global_minimum_directional_sharpening);
	if (!stab.global_manual_un_directional_sharpening)
		stab.global_un_directional_sharpening_target =
			sharpening_calc_strength(sharp, gain,
				_CALIBRATION_SHARP_ALT_UD_START + mode,
				_CALIBRATION_SHARP_ALT_UD_LINEAR,
				stab.global_maximum_un_directional_sharpening,
				stab.global_minimum_un_directional_sharpening);

	apical_isp_demosaic_sharp_alt_d_write(stab.global_directional_sharpening_target);
	apical_isp_demosaic_sharp_alt_ud_write(stab.global_un_directional_sharpening_target);

	apical_isp_fr_sharpen_strength_write(
		sharpening_lookup(sharp, _CALIBRATION_SHARPEN_FR_START, gain));
	apical_isp_ds1_sharpen_strength_write(
		sharpening_lookup(sharp, _CALIBRATION_SHARPEN_DS1_START, gain));
	apical_isp_ds2_sharpen_strength_write(
		sharpening_lookup(sharp, _CALIBRATION_SHARPEN_DS2_START, gain));
}
