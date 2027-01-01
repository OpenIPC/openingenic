/*
 * The white balance.  The metering unit gives G/R and G/B of up to 15 x 15
 * zones.  Each zone gets a weight: how near its colour is to that of a known
 * light source, and how likely that source is at this brightness.  The weighted
 * mean of the zones, smoothed over the frames, gives the colour temperature and
 * the gains for red and blue.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include <apical-isp/apical_ext_config.h>
#include <apical-isp/apical_isp_config.h>
#include <apical-isp/apical_metering_mem_config.h>

#define ONE			256	/* 1.0 of ratios and gains */
#define RECIPROCAL_ONE		0xffff	/* 1 / x of a ratio is this / x */
#define KELVIN_ONE		1000000	/* the temperature mesh holds this / kelvin */

#define METERING_AWB_START	464	/* words; two for each zone */
#define ZONE_PIXELS_MIN		256	/* a zone with no more is left out */

#define ZONE_WEIGHT_MIN		60
#define SOURCE_WEIGHT_MIN	20
#define SOURCE_WEIGHT_MARGIN	15	/* over the mesh's weight */
#define SOURCE_RADIUS		30
#define MESH_BORDER		20	/* where the mesh goes on beyond its last node */

/* brightness steps */
#define LUX_NIGHT		80
#define LUX_DIM			100
#define LUX_INDOOR		900
#define LUX_OUTDOOR		1850
#define LUX_BRIGHT		5000
#define LUX_UNKNOWN		500
#define PERCENT_MARGIN		15	/* until one kind of light has won */

/* what is known about the zones in one calculation */
struct awb_work {
	u32 weight[AWB_ZONES_MAX];	/* 0 where the zone is not valid */
	u8 valid[AWB_ZONES_MAX];
	u8 first_source[AWB_ZONES_MAX];	/* nearest to the first known light source */
	u8 percent_high[AWB_ZONES_MAX];	/* likelihood of daylight */
	u8 percent_low[AWB_ZONES_MAX];	/* and of artificial light */
};

struct awb_range {
	int rg_min, rg_max;
	int bg_min, bg_max;
};

/* sums of the averages, times the filter coefficient */
static u32 rg_avg;
static u32 gb_avg;

static u16 table_first(u32 id)
{
	return _GET_USHORT_PTR(id)[0];
}

static u16 table_last(u32 id)
{
	return _GET_USHORT_PTR(id)[_GET_LEN(id) - 1];
}

/* the entry of table 'id' that the one-element table 'position' names */
static u16 table_at(u32 id, u32 position)
{
	return _GET_USHORT_PTR(id)[table_first(position)];
}

/* min, max and step describe the x of the table; step 0: no table */
static int luts_fetch(u32 x, u32 min_id, u32 max_id, u32 step_id, u32 lut_id)
{
	u32 min = table_first(min_id);
	int step = table_first(step_id);

	if (!step)
		return x;
	if (x < min)
		return table_first(lut_id);
	if (x > table_first(max_id))
		return table_last(lut_id);
	return _GET_USHORT_PTR(lut_id)[(int)(x - min) / step];
}

void fifo_push(u16 rg, u16 bg)
{
	u32 coef = *_GET_UCHAR_PTR(_CALIBRATION_AWB_AVG_COEF);

	if (!coef) {
		rg_avg = rg;
		gb_avg = bg;
	} else if (!rg_avg && !gb_avg) {
		rg_avg = coef * rg;
		gb_avg = coef * bg;
	} else {
		rg_avg += rg - rg_avg / coef;
		gb_avg += bg - gb_avg / coef;
	}
}

struct awb_point get_point(void)
{
	u32 coef = *_GET_UCHAR_PTR(_CALIBRATION_AWB_AVG_COEF);
	struct awb_point point = { .value = 0 };

	point.rg = coef ? rg_avg / coef : rg_avg;
	point.bg = coef ? gb_avg / coef : gb_avg;
	return point;
}

int32_t interpl(int32_t x, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
	if (x1 == x0)
		return y0;
	return y0 + (y1 - y0) * (x - x0) / (x1 - x0);
}

/* node of the mesh; one beyond the end is the last one, further out */
struct awb_point init_interp_2d_point(u32 rg_idx, u32 bg_idx, const s16 *mesh,
				      const u16 *rg_pos, const u16 *bg_pos)
{
	u32 len = _GET_LEN(_CALIBRATION_RG_POS);
	struct awb_point point;

	if (rg_idx > len) {
		rg_idx = len - 1;
		point.rg = rg_pos[rg_idx] + MESH_BORDER;
	} else if ((s32)rg_idx < 0) {
		rg_idx = 0;
		point.rg = rg_pos[0] - MESH_BORDER;
	} else {
		point.rg = rg_pos[rg_idx];
	}
	if (bg_idx > len) {
		bg_idx = len - 1;
		point.bg = bg_pos[bg_idx] + MESH_BORDER;
	} else if ((s32)bg_idx < 0) {
		bg_idx = 0;
		point.bg = bg_pos[0] - MESH_BORDER;
	} else {
		point.bg = bg_pos[bg_idx];
	}
	point.value = mesh[bg_idx * len + rg_idx];
	return point;
}

/* the last interval that begins at or below x */
u32 get_index(int32_t x, const s16 *pos)
{
	u32 len = _GET_LEN(_CALIBRATION_RG_POS);
	u32 i;

	for (i = 1; i < len; i++)
		if (x < pos[i])
			return i - 1;
	return len - 2;
}

/* between four nodes */
static int interpolate_2d(int rg, int bg, const struct awb_point *p00,
			  const struct awb_point *p10, const struct awb_point *p01,
			  const struct awb_point *p11)
{
	int low = interpl(rg, p00->rg, p00->value, p10->rg, p10->value);
	int high = interpl(rg, p01->rg, p01->value, p11->rg, p11->value);

	return interpl(bg, p00->bg, low, p01->bg, high);
}

/* a mesh over the whole colour plane, its nodes at RG_POS and BG_POS */
static int AWB_mesh(u32 rg, u32 bg, u32 mesh_id)
{
	const u16 *rg_pos = _GET_USHORT_PTR(_CALIBRATION_RG_POS);
	const u16 *bg_pos = _GET_USHORT_PTR(_CALIBRATION_BG_POS);
	const s16 *mesh = (const s16 *)_GET_USHORT_PTR(mesh_id);
	u32 i = get_index(rg, (const s16 *)rg_pos);
	u32 j = get_index(bg, (const s16 *)bg_pos);
	struct awb_point p00 = init_interp_2d_point(i, j, mesh, rg_pos, bg_pos);
	struct awb_point p10 = init_interp_2d_point(i + 1, j, mesh, rg_pos, bg_pos);
	struct awb_point p01 = init_interp_2d_point(i, j + 1, mesh, rg_pos, bg_pos);
	struct awb_point p11 = init_interp_2d_point(i + 1, j + 1, mesh, rg_pos, bg_pos);

	rg = max_t(u32, rg, table_first(_CALIBRATION_RG_POS));
	rg = min_t(u32, rg, table_last(_CALIBRATION_RG_POS));
	bg = max_t(u32, bg, table_first(_CALIBRATION_BG_POS));
	bg = min_t(u32, bg, table_last(_CALIBRATION_BG_POS));
	return interpolate_2d(rg, bg, &p00, &p10, &p01, &p11);
}

/* the same for nodes at even distances */
struct awb_point init_interp_2d_point_LUT(int32_t rg_idx, int32_t bg_idx, s16 rg_min, s16 rg_max,
					  s16 rg_step, s16 bg_min, s16 bg_max, s16 bg_step,
					  const s16 *mesh)
{
	u32 len = _GET_LEN(_CALIBRATION_RG_POS);
	struct awb_point point;

	if (rg_idx < 0) {
		rg_idx = 0;
		point.rg = rg_min - MESH_BORDER;
	} else if (rg_idx >= len) {
		rg_idx = len - 1;
		point.rg = rg_max + MESH_BORDER;
	} else {
		point.rg = rg_idx * rg_step + rg_min;
	}
	if (bg_idx < 0) {
		bg_idx = 0;
		point.bg = bg_min - MESH_BORDER;
	} else if (bg_idx >= len) {
		bg_idx = len - 1;
		point.bg = bg_max + MESH_BORDER;
	} else {
		point.bg = bg_idx * bg_step + bg_min;
	}
	point.value = mesh[bg_idx * len + rg_idx];
	return point;
}

/* the interval of x, which is limited to the mesh */
static int mesh_index(int32_t *x, int min, int max, int step, u32 last)
{
	int i = (*x - min) / step;

	if (i < 0) {
		*x = min;
		return 0;
	}
	if (i > last) {
		*x = max;
		return last;
	}
	return i;
}

int32_t AWB_mesh_LUT(struct AWB_fsm *fsm, int32_t rg, int32_t bg, s16 rg_min, s16 rg_max,
		     s16 rg_step, s16 bg_min, s16 bg_max, s16 bg_step, const s16 *mesh)
{
	u32 last = _GET_LEN(_CALIBRATION_RG_POS) - 1;
	struct awb_point p00, p10, p01, p11;
	int i, j;

	if (!rg_step || !bg_step)
		return rg;
	i = mesh_index(&rg, rg_min, rg_max, rg_step, last);
	j = mesh_index(&bg, bg_min, bg_max, bg_step, last);
	p00 = init_interp_2d_point_LUT(i, j, rg_min, rg_max, rg_step, bg_min, bg_max, bg_step,
				       mesh);
	p10 = init_interp_2d_point_LUT(i + 1, j, rg_min, rg_max, rg_step, bg_min, bg_max, bg_step,
				       mesh);
	p01 = init_interp_2d_point_LUT(i, j + 1, rg_min, rg_max, rg_step, bg_min, bg_max, bg_step,
				       mesh);
	p11 = init_interp_2d_point_LUT(i + 1, j + 1, rg_min, rg_max, rg_step, bg_min, bg_max,
				       bg_step, mesh);
	return interpolate_2d(rg, bg, &p00, &p10, &p01, &p11);
}

/* the weight of a zone near a known light source, 0 if it is not near */
int32_t mesh_AWB_getKnownSourceLight_weight_LUT(struct AWB_fsm *fsm, u16 rg, u16 bg,
						int32_t source_rg, int32_t source_bg)
{
	u32 len = _GET_LEN(_CALIBRATION_RG_POS);
	int rg_min = source_rg - SOURCE_RADIUS, rg_max = source_rg + SOURCE_RADIUS;
	int bg_min = source_bg - SOURCE_RADIUS, bg_max = source_bg + SOURCE_RADIUS;
	u32 step;

	if (rg < rg_min || rg > rg_max || bg < bg_min || bg > bg_max)
		return 0;
	step = 2 * SOURCE_RADIUS / (len - 1);
	return AWB_mesh_LUT(fsm, rg, bg, rg_min, rg_max, step, bg_min, bg_max, step,
			    (const s16 *)_GET_USHORT_PTR(_CALIBRATION_MESH_LS_WEIGHT));
}

void awb_coeffs_write(struct AWB_fsm *fsm)
{
}

void awb_init(struct AWB_fsm *fsm)
{
	u32 width, height;
	int i;

	fsm->rg_coef = ONE;
	fsm->bg_coef = ONE;
	/* zones_used is not taken from here; the reads are only repeated */
	apical_isp_metering_awb_nodes_used_horiz_read();
	apical_isp_metering_awb_nodes_used_vert_read();
	for (i = 0; i < 4; i++)
		fsm->wb_log2[i] = 0;

	width = apical_ext_sync_active_width_read();
	height = apical_ext_sync_active_height_read();
	fsm->zone_pixels_tenth = 0;
	if (fsm->zones_used)
		fsm->zone_pixels_tenth = width * height / (fsm->zones_used * 10);

	if (!table_first(_CALIBRATION_COLOR_TEMP) || !table_last(_CALIBRATION_COLOR_TEMP) ||
	    !table_first(_CALIBRATION_CT_RG_POS_CALC) ||
	    !table_first(_CALIBRATION_CT_BG_POS_CALC) ||
	    !table_last(_CALIBRATION_CT_RG_POS_CALC) || !table_last(_CALIBRATION_CT_BG_POS_CALC))
		return;
	fsm->temperature_min = KELVIN_ONE / table_last(_CALIBRATION_COLOR_TEMP);
	fsm->temperature_max = KELVIN_ONE / table_first(_CALIBRATION_COLOR_TEMP);
	fsm->rg_at_max = RECIPROCAL_ONE / table_first(_CALIBRATION_CT_RG_POS_CALC);
	fsm->bg_at_max = RECIPROCAL_ONE / table_first(_CALIBRATION_CT_BG_POS_CALC);
	fsm->rg_at_min = RECIPROCAL_ONE / table_last(_CALIBRATION_CT_RG_POS_CALC);
	fsm->bg_at_min = RECIPROCAL_ONE / table_last(_CALIBRATION_CT_BG_POS_CALC);
}

void awb_set_identity(struct AWB_fsm *fsm)
{
	int i;

	for (i = 0; i < 9; i++)
		fsm->matrix[i] = i % 4 ? 0 : ONE;
}

/* a metered ratio without the gain that is in use, and its reciprocal */
static u16 zone_ratio(u32 metered, u16 coef)
{
	u16 ratio = (metered & 0xfff) * coef >> 8;

	return RECIPROCAL_ONE / (ratio ? ratio : 1);
}

void awb_read_statistics(struct AWB_fsm *fsm)
{
	/* the calculation accepts any number the registers give, the array does not */
	int zones = min_t(int, fsm->zones_used, AWB_ZONES_MAX);
	int i;

	fsm->sum = 0;
	for (i = 0; i < zones; i++) {
		struct awb_zone *zone = &fsm->zones[i];
		u32 ratios = apical_metering_mem_array_data_read(METERING_AWB_START + 2 * i);

		zone->rg = zone_ratio(ratios, fsm->rg_coef);
		zone->bg = zone_ratio(ratios >> 16, fsm->bg_coef);
		zone->sum = apical_metering_mem_array_data_read(METERING_AWB_START + 2 * i + 1);
		fsm->sum += zone->sum;
	}
}

void AWB_fsm_process_interrupt(struct AWB_fsm *fsm, u8 irq)
{
	if (irq != APICAL_IRQ_AWB_STATS)
		return;
	awb_read_statistics(fsm);
	apical_isp_raise_event(fsm->isp, EVENT_AWB_STATS_READY);
}

void awb_zones_calculate(struct AWB_fsm *fsm)
{
}

/*
 * Multiply each zone's weight by its percentage, and drop those whose G/B is
 * below the line through the reference point; its slope comes from the way from
 * there to (1.0, 1.0).
 */
void compute_weight(int32_t rg_ref, u32 bg_ref, const u8 *valid, u32 *weight, const u8 *percent,
		    struct AWB_fsm *fsm)
{
	int i;

	for (i = 0; i < fsm->zones_used; i++) {
		const struct awb_zone *zone = &fsm->zones[i];
		int distance;
		u32 limit;

		if (!zone->rg || !zone->bg || bg_ref == ONE)
			continue;
		if (!valid[i]) {
			weight[i] = 0;
			continue;
		}
		distance = (zone->rg - rg_ref) * (rg_ref - ONE);
		limit = (u32)abs(distance) / (ONE - bg_ref);
		if (distance < 0)
			limit = -limit;
		limit += bg_ref;
		weight[i] = zone->bg < limit ? 0 : weight[i] * percent[i];
	}
}

/* the brightness of the scene from the exposure, by a table for each WDR mode */
static u16 awb_get_lux(struct apical_isp *isp)
{
	u8 id = _GET_HDR_TABLE_INDEX(_CALIBRATION_EVTOLUX_EV_LUT_START, isp->general.wdr_mode);
	const u32 *ev = _GET_UINT_PTR(id);
	const u32 *lux = _GET_UINT_PTR(_CALIBRATION_EVTOLUX_LUX_LUT);
	u32 exposure = isp->cmos.exposure_log2;
	u32 len = _GET_LEN(id);
	u32 i;

	if (exposure < ev[0])
		return lux[0];
	if (exposure >= ev[len - 1])
		return lux[len - 1];
	for (i = 1; i < len; i++)
		if (exposure < ev[i])
			break;
	return interpl(exposure, ev[i - 1], lux[i - 1], ev[i], lux[i]);
}

/* the colours that can be light: the mesh and all known light sources */
static struct awb_range awb_get_range(const u16 *sources, u32 cols)
{
	struct awb_range range = {
		.rg_min = table_first(_CALIBRATION_RG_POS),
		.rg_max = table_last(_CALIBRATION_RG_POS),
		.bg_min = table_first(_CALIBRATION_BG_POS),
		.bg_max = table_last(_CALIBRATION_BG_POS),
	};
	u32 rows = _GET_ROWS(_CALIBRATION_LIGHT_SRC);
	u32 i = 0;

	/* the first source counts even if there are no rows */
	do {
		const u16 *source = &sources[i * cols];

		range.rg_min = min_t(int, range.rg_min, source[0]);
		range.rg_max = max_t(int, range.rg_max, source[0]);
		range.bg_min = min_t(int, range.bg_min, source[1]);
		range.bg_max = max_t(int, range.bg_max, source[1]);
	} while (++i < rows);
	return range;
}

static int zone_in_range(const struct awb_zone *zone, const struct awb_range *range)
{
	return zone->rg >= range->rg_min && zone->rg <= range->rg_max &&
	       zone->bg >= range->bg_min && zone->bg <= range->bg_max &&
	       zone->sum > ZONE_PIXELS_MIN;
}

/* the mesh's weight of a zone, or that of a known light source if it is clearly higher */
static int awb_zone_weight(struct AWB_fsm *fsm, const struct awb_zone *zone, const u16 *sources,
			   u32 cols, u8 *first_source)
{
	int weight = AWB_mesh(zone->rg, zone->bg, _CALIBRATION_MESH_RGBG_WEIGHT);
	u32 rows = _GET_ROWS(_CALIBRATION_LIGHT_SRC);
	u32 i;

	for (i = 0; i < rows; i++) {
		int w = mesh_AWB_getKnownSourceLight_weight_LUT(fsm, zone->rg, zone->bg,
								sources[i * cols],
								sources[i * cols + 1]);

		if (w >= SOURCE_WEIGHT_MIN && w > weight + SOURCE_WEIGHT_MARGIN) {
			weight = w;
			if (i == 0)
				*first_source = 1;
		}
	}
	return weight;
}

/*
 * The first pass: which zones are valid, their weights, and for each how likely
 * daylight and artificial light are, by the brightness and by its colour.  The
 * means of these go to p_high and p_low.
 */
static void awb_weigh_zones(struct AWB_fsm *fsm, struct awb_work *work, u32 lux)
{
	const u16 *sources = _GET_USHORT_PTR(_CALIBRATION_LIGHT_SRC);
	u32 cols = _GET_COLS(_CALIBRATION_LIGHT_SRC);
	struct awb_range range = awb_get_range(sources, cols);
	u32 lux_high = 99, lux_low = 1;
	u32 sum_high = 0, sum_low = 0, count = 0;
	int i;

	if (lux <= LUX_BRIGHT) {
		lux_high = luts_fetch(lux, _CALIBRATION_LUXHIGH_LUT_MIN,
				      _CALIBRATION_LUXHIGH_LUT_MAX, _CALIBRATION_LUXHIGH_LUT_STEP,
				      _CALIBRATION_LUXHIGH_LUT);
		lux_low = luts_fetch(lux, _CALIBRATION_LUXLOW_LUT_MIN, _CALIBRATION_LUXLOW_LUT_MAX,
				     _CALIBRATION_LUXLOW_LUT_STEP, _CALIBRATION_LUXLOW_LUT);
	}

	for (i = 0; i < fsm->zones_used; i++) {
		const struct awb_zone *zone = &fsm->zones[i];
		u32 high, low;
		int weight;

		if (!zone_in_range(zone, &range))
			continue;
		weight = awb_zone_weight(fsm, zone, sources, cols, &work->first_source[i]);
		if (weight < ZONE_WEIGHT_MIN)
			continue;
		work->valid[i] = 1;
		work->weight[i] = weight;

		high = luts_fetch(zone->rg, _CALIBRATION_RGHIGH_LUT_MIN, _CALIBRATION_RGHIGH_LUT_MAX,
				  _CALIBRATION_RGHIGH_LUT_STEP, _CALIBRATION_RGHIGH_LUT);
		low = luts_fetch(zone->rg, _CALIBRATION_RGLOW_LUT_MIN, _CALIBRATION_RGLOW_LUT_MAX,
				 _CALIBRATION_RGLOW_LUT_STEP, _CALIBRATION_RGLOW_LUT);
		high *= 50 * lux_high;
		low *= 50 * lux_low;
		work->percent_high[i] = high * 100 / (high + low ? high + low : 1);
		work->percent_low[i] = low * 100 / (high + low ? high + low : 1);
		sum_high += work->percent_high[i];
		sum_low += work->percent_low[i];
		count++;
	}

	fsm->p_high = count ? sum_high / count : 50;
	fsm->p_low = count ? sum_low / count : 50;
}

static void awb_multiply_weights(struct AWB_fsm *fsm, struct awb_work *work, const u8 *factor)
{
	int i;

	for (i = 0; i < fsm->zones_used; i++)
		work->weight[i] *= factor[i];
}

static void awb_weight_by_line(struct AWB_fsm *fsm, struct awb_work *work)
{
	int rg = table_at(_CALIBRATION_CT_RG_POS_CALC, _CALIBRATION_CT40POS);
	u32 bg = table_at(_CALIBRATION_CT_BG_POS_CALC, _CALIBRATION_CT40POS);

	compute_weight((rg + ONE) >> 1, (bg + ONE) >> 1, work->valid, work->weight,
		       work->percent_high, fsm);
}

/* neither kind of light has won: go by the brightness */
static void awb_weight_by_lux(struct AWB_fsm *fsm, struct awb_work *work, u32 lux)
{
	int i;

	if (lux >= LUX_NIGHT && lux <= LUX_OUTDOOR) {
		for (i = 0; i < fsm->zones_used; i++)
			work->weight[i] *= 100;
	} else if (lux > LUX_OUTDOOR) {
		awb_weight_by_line(fsm, work);
	} else {
		u16 rg_min = table_at(_CALIBRATION_CT_RG_POS_CALC, _CALIBRATION_CT65POS);
		u16 bg_max = table_at(_CALIBRATION_CT_BG_POS_CALC, _CALIBRATION_CT65POS);

		for (i = 0; i < fsm->zones_used; i++) {
			if (fsm->zones[i].rg < rg_min || fsm->zones[i].bg > bg_max)
				work->weight[i] = 0;
			else
				work->weight[i] *= work->percent_low[i];
		}
	}
}

/* under a blue sky: only zones around 6500 K, in up to three steps of a growing window */
static void awb_weight_by_sky(struct AWB_fsm *fsm, struct awb_work *work)
{
	int rg_min = table_at(_CALIBRATION_CT_RG_POS_CALC, _CALIBRATION_CT65POS);
	int bg_65 = table_at(_CALIBRATION_CT_BG_POS_CALC, _CALIBRATION_CT65POS);
	int rg_40 = table_at(_CALIBRATION_CT_RG_POS_CALC, _CALIBRATION_CT40POS);
	u16 rg_max = 0, bg_max = 0;
	int permille, i;

	for (permille = 975; permille <= 1015; permille += 20) {
		u32 total = 0;

		rg_max = permille * ((rg_40 + ONE) >> 1) / 1000;
		bg_max = permille <= 1000 ? permille * bg_65 / 1000 : bg_65;
		for (i = 0; i < fsm->zones_used; i++) {
			const struct awb_zone *zone = &fsm->zones[i];

			if (zone->rg >= rg_min && zone->rg <= rg_max && zone->bg <= bg_max)
				total += work->weight[i] * work->percent_high[i];
		}
		if (total)
			break;
	}

	for (i = 0; i < fsm->zones_used; i++) {
		const struct awb_zone *zone = &fsm->zones[i];

		if (zone->rg >= rg_min && zone->rg <= rg_max && zone->bg <= bg_max)
			work->weight[i] *= work->percent_high[i];
		else
			work->weight[i] = 0;
	}
}

static u32 awb_mean_bg(struct AWB_fsm *fsm)
{
	u32 sum = 0;
	int i;

	for (i = 0; i < fsm->zones_used; i++)
		sum += fsm->zones[i].bg;
	return i ? sum / i : 0;
}

/*
 * The second pass: weights by the kind of light.  Returns 1 if it is daylight
 * and bright enough for the sky's correction.
 */
static int awb_weigh_light(struct AWB_fsm *fsm, struct awb_work *work, u32 lux)
{
	int difference = fsm->p_high - fsm->p_low;
	int sky;

	if (difference <= -PERCENT_MARGIN) {
		awb_multiply_weights(fsm, work, work->percent_low);
		return 0;
	}
	if (difference < PERCENT_MARGIN) {
		awb_weight_by_lux(fsm, work, lux);
		return 0;
	}

	sky = lux > table_first(_CALIBRATION_SKY_LUX_TH);
	if (sky && awb_mean_bg(fsm) > ONE)
		awb_weight_by_sky(fsm, work);
	else if (lux <= LUX_OUTDOOR)
		awb_multiply_weights(fsm, work, work->percent_high);
	else
		awb_weight_by_line(fsm, work);
	return sky;
}

/*
 * Many zones at the first known light source: indoors, if artificial light is the
 * likelier one, only they count; outdoors they do not count at all.
 */
static void awb_apply_first_source(struct AWB_fsm *fsm, struct awb_work *work, u32 lux)
{
	u32 count = 0;
	int use, i;

	for (i = 0; i < fsm->zones_used; i++)
		count += work->first_source[i];

	if (lux > LUX_INDOOR)
		use = 0;
	else if (count > fsm->zones_used >> 3 && fsm->p_high < fsm->p_low && lux > LUX_DIM)
		use = 1;
	else
		return;
	for (i = 0; i < fsm->zones_used; i++)
		if (work->first_source[i] != use)
			work->weight[i] = 0;
}

/* the weighted mean; the gains to use when no zone has a weight */
static void awb_average(struct AWB_fsm *fsm, struct awb_work *work, u32 *rg, u32 *bg)
{
	u32 total = 0, sum_rg = 0, sum_bg = 0;
	int zones = fsm->zones_used;
	int i;

	for (i = 0; i < zones; i++) {
		total += work->weight[i];
		sum_rg += fsm->zones[i].rg * work->weight[i];
		sum_bg += fsm->zones[i].bg * work->weight[i];
	}
	if (total) {
		*rg = sum_rg / total;
		*bg = sum_bg / total;
		fsm->avg_rg = *rg;
		fsm->avg_bg = *bg;
		return;
	}

	sum_rg = 0;
	for (i = 0; i < zones; i++)
		sum_rg += fsm->zones[i].rg;
	if (zones)
		sum_rg /= zones;
	if (sum_rg > table_at(_CALIBRATION_CT_RG_POS_CALC, _CALIBRATION_CT30POS)) {
		*rg = table_at(_CALIBRATION_CT_RG_POS_CALC, _CALIBRATION_CT30POS);
		*bg = table_at(_CALIBRATION_CT_BG_POS_CALC, _CALIBRATION_CT30POS);
	} else {
		*rg = ONE;
		*bg = ONE;
	}
}

/* 0 if the mesh has no temperature there */
static int awb_get_temperature(u32 rg, u32 bg)
{
	int mired = AWB_mesh(rg, bg, _CALIBRATION_MESH_COLOR_TEMPERATURE);

	return mired ? KELVIN_ONE / mired : 0;
}

/* from the smoothed gains: the temperature and the gains, within the calibrated range */
static void awb_set_gains(struct AWB_fsm *fsm, int sky)
{
	int temperature;

	if (!fsm->stable_rg || !fsm->stable_bg) {
		fsm->temperature = 0;
		return;
	}
	temperature = awb_get_temperature(RECIPROCAL_ONE / fsm->stable_rg,
					  RECIPROCAL_ONE / fsm->stable_bg);
	/* daylight is never that warm */
	if (sky && temperature < 5000)
		temperature = 10000 - temperature;

	if (temperature < fsm->temperature_min) {
		temperature = fsm->temperature_min;
		fsm->rg_coef = fsm->rg_at_min;
		fsm->bg_coef = fsm->bg_at_min;
	} else if (temperature > fsm->temperature_max) {
		temperature = fsm->temperature_max;
		fsm->rg_coef = fsm->rg_at_max;
		fsm->bg_coef = fsm->bg_at_max;
	} else {
		fsm->rg_coef = fsm->stable_rg;
		fsm->bg_coef = fsm->stable_bg;
	}
	fsm->temperature = temperature;
}

void awb_calc_avg_weighted_gr_gb_mesh(struct AWB_fsm *fsm)
{
	/* only the firmware's thread comes here; too large for its stack */
	static struct awb_work work;
	struct awb_point point;
	u32 lux, rg, bg;
	u8 horiz, vert;
	int sky;

	horiz = apical_isp_metering_awb_nodes_used_horiz_read();
	vert = apical_isp_metering_awb_nodes_used_vert_read();
	fsm->zones_used = horiz * vert;
	if (fsm->zones_used > AWB_ZONES_MAX)
		return;

	memset(&work, 0, sizeof(work));
	lux = awb_get_lux(fsm->isp);
	awb_weigh_zones(fsm, &work, lux);
	if (!*_GET_UCHAR_PTR(_CALIBRATION_EVTOLUX_PROBABILITY_ENABLE)) {
		fsm->p_high = 50;
		fsm->p_low = 50;
		lux = LUX_UNKNOWN;
	}
	sky = awb_weigh_light(fsm, &work, lux);
	awb_apply_first_source(fsm, &work, lux);
	awb_average(fsm, &work, &rg, &bg);

	if (sky) {
		/* multipliers for red and blue, and their divisor */
		const u16 *strength = _GET_USHORT_PTR(_CALIBRATION_WB_STRENGTH);

		if (strength[2]) {
			rg = strength[0] * rg / strength[2];
			bg = strength[1] * bg / strength[2];
		}
	}
	if (!rg)
		rg = fsm->avg_rg;
	if (!bg)
		bg = fsm->avg_bg;
	if (rg && bg)
		fifo_push(RECIPROCAL_ONE / rg, RECIPROCAL_ONE / bg);
	else
		fifo_push(0, 0);

	point = get_point();
	fsm->stable_rg = point.rg;
	fsm->stable_bg = point.bg;
	if (stab.global_manual_awb)
		fsm->temperature = awb_get_temperature(
			fsm->rg_coef ? RECIPROCAL_ONE / fsm->rg_coef : RECIPROCAL_ONE,
			fsm->bg_coef ? RECIPROCAL_ONE / fsm->bg_coef : RECIPROCAL_ONE);
	else
		awb_set_gains(fsm, sky);
}

void awb_calc_avg_weighted_gr_gb(struct AWB_fsm *fsm)
{
	awb_calc_avg_weighted_gr_gb_mesh(fsm);
}

void awb_process_temp_and_shift(struct AWB_fsm *fsm)
{
}

void awb_detect_light_source(struct AWB_fsm *fsm)
{
	if (fsm->temperature <= 3425)
		fsm->light_source = AWB_LIGHT_SOURCE_A;
	else if (fsm->temperature <= 4500)
		fsm->light_source = AWB_LIGHT_SOURCE_D40;
	else
		fsm->light_source = AWB_LIGHT_SOURCE_D50;
}

/* tell the colour matrix about another light source once it has lasted */
void awb_process_light_source(struct AWB_fsm *fsm)
{
	struct cmos_fsm *cmos = &fsm->isp->cmos;
	struct color_matrix_fsm *matrix = &fsm->isp->color_matrix;
	int gain = (cmos->again_log2 + cmos->dgain_log2 + cmos->isp_dgain_log2) >> 16;
	/* no colour correction at high gains: it makes noise */
	int high_gain = gain >= table_first(_CALIBRATION_CCM_ONE_GAIN_THRESHOLD);
	int daylight = fsm->p_high > 60;

	if (!daylight) {
		if (fsm->light_source != fsm->light_source_prev) {
			fsm->light_source_frames = 0;
			goto out;
		}
		if (matrix->light_source == fsm->light_source &&
		    high_gain == (matrix->ccm_source == AWB_LIGHT_SOURCE_NONE))
			goto out;
	}

	fsm->light_source_frames++;
	if (fsm->light_source_frames >= fsm->light_source_frames_wait) {
		matrix->light_source_prev = matrix->light_source;
		matrix->light_source = fsm->light_source;
		matrix->ccm_source_prev = matrix->ccm_source;
		matrix->ccm_source = high_gain ? AWB_LIGHT_SOURCE_NONE : fsm->light_source;
		if (!daylight)
			matrix->transition_frames = fsm->light_source_frames_switch;
		matrix->transition_left = fsm->light_source_frames_switch;
	}
out:
	fsm->light_source_prev = fsm->light_source;
}

void awb_update(struct AWB_fsm *fsm)
{
}

/*
 * The four gains, log2.  They are scaled so that the smallest just fills the
 * range that the black level leaves.
 */
void awb_normalise(struct AWB_fsm *fsm)
{
	s32 gain[4], smallest;
	int i;

	for (i = 0; i < 4; i++)
		gain[i] = log2_fixed_to_fixed(fsm->static_wb[i], 8, LOG2_GAIN_SHIFT);

	if (stab.global_manual_awb) {
		/* 7 fractional bits there */
		gain[0] += log2_fixed_to_fixed(stab.global_awb_red_gain, 7, LOG2_GAIN_SHIFT);
		gain[3] += log2_fixed_to_fixed(stab.global_awb_blue_gain, 7, LOG2_GAIN_SHIFT);
		fsm->rg_coef = stab.global_awb_red_gain << 1;
		fsm->bg_coef = stab.global_awb_blue_gain << 1;
	} else {
		gain[0] += log2_fixed_to_fixed(fsm->rg_coef, 8, LOG2_GAIN_SHIFT);
		gain[3] += log2_fixed_to_fixed(fsm->bg_coef, 8, LOG2_GAIN_SHIFT);
		stab.global_awb_red_gain = fsm->rg_coef >> 1;
		stab.global_awb_blue_gain = fsm->bg_coef >> 1;
	}

	smallest = min(min(gain[0], gain[3]), min(gain[1], gain[2]));
	smallest += log2_fixed_to_fixed((1 << ISP_INPUT_BITS) - fsm->isp->sensor.black_level, 0,
					LOG2_GAIN_SHIFT);
	for (i = 0; i < 4; i++)
		fsm->wb_log2[i] = gain[i] + (ISP_INPUT_BITS << LOG2_GAIN_SHIFT) - smallest;
}
