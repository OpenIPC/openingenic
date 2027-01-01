/*
 * The white balance state machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __AWB_MESH_NBP_FSM_H__
#define __AWB_MESH_NBP_FSM_H__

#include <apical-isp/apical_types.h>

struct apical_isp;

#define AWB_ZONES_MAX (ISP_HOR_ZONES_MAX * ISP_VERT_ZONES_MAX)

/* light sources, also the colour matrix's; 0 is none: no colour correction */
enum awb_light_source {
	AWB_LIGHT_SOURCE_NONE,
	AWB_LIGHT_SOURCE_A,
	AWB_LIGHT_SOURCE_D40,
	AWB_LIGHT_SOURCE_D50,
};

enum awb_state {
	AWB_STATE_INIT,
	AWB_STATE_STOPPED,
	AWB_STATE_UNUSED,
	AWB_STATE_CALC_AVERAGE,
	AWB_STATE_CALC_ZONES,
	AWB_STATE_TEMP_AND_SHIFT,
	AWB_STATE_UPDATE,
	AWB_STATE_NORMALISE,
	AWB_STATE_READY,
	AWB_STATE_DETECT_LIGHT_SOURCE,
	AWB_STATE_PROCESS_LIGHT_SOURCE,
	AWB_STATE_WAIT_STATS,
};

/* one zone of the metering grid: G/R and G/B with 8 fractional bits, pixels counted */
struct awb_zone {
	uint16_t rg;
	uint16_t bg;
	uint32_t sum;
};

struct AWB_fsm {
	struct apical_isp *isp;			/* 0 */
	uint32_t state;				/* 4: enum awb_state */
	uint32_t irq_mask;			/* 8 */
	uint32_t repeat_irq_mask;		/* 12 */
	uint16_t zones_used;			/* 16 */
	uint8_t mode;				/* 18: kept for the command interface */
	uint32_t sum;				/* 20 */
	uint16_t rg_coef;			/* 24: gains for red and blue, 8 fractional bits */
	uint16_t bg_coef;			/* 26 */
	uint8_t p_high;				/* 28: how likely daylight is, per cent */
	uint8_t p_low;				/* 29: and artificial light */
	int32_t reserved_32[4];			/* 32 */
	int32_t stable_rg;			/* 48: smoothed gains */
	int32_t stable_bg;			/* 52 */
	int32_t avg_rg;				/* 56: this frame's averages */
	int32_t avg_bg;				/* 60 */
	uint32_t zone_pixels_tenth;		/* 64 */
	uint16_t reserved_68;			/* 68 */
	uint16_t matrix[9];			/* 70 */
	struct awb_zone zones[AWB_ZONES_MAX];	/* 88 */
	int32_t wb_log2[4];			/* 1888: R, Gr, Gb, B, 16 fractional bits */
	uint16_t static_wb[4];			/* 1904 */
	int32_t temperature;			/* 1912: kelvin */
	uint8_t light_source_prev;		/* 1916: enum awb_light_source */
	uint8_t light_source;			/* 1917 */
	uint8_t light_source_frames;		/* 1918 */
	int32_t reserved_1920;			/* 1920: written by the command interface */
	int32_t temperature_max;		/* 1924 */
	int32_t temperature_min;		/* 1928 */
	uint16_t rg_at_max;			/* 1932: gains at temperature_max */
	uint16_t bg_at_max;			/* 1934 */
	uint16_t rg_at_min;			/* 1936 */
	uint16_t bg_at_min;			/* 1938 */
	int32_t reserved_1940;			/* 1940 */
	uint32_t light_source_frames_wait;	/* 1944: a source must stay that long */
	uint32_t light_source_frames_switch;	/* 1948: length of the change-over */
};						/* 1952 bytes, at 1864 of struct apical_isp */

void awb_init(struct AWB_fsm *fsm);
void awb_set_identity(struct AWB_fsm *fsm);
void awb_read_statistics(struct AWB_fsm *fsm);
void awb_coeffs_write(struct AWB_fsm *fsm);
void awb_zones_calculate(struct AWB_fsm *fsm);
void awb_calc_avg_weighted_gr_gb(struct AWB_fsm *fsm);
void awb_calc_avg_weighted_gr_gb_mesh(struct AWB_fsm *fsm);
void awb_process_temp_and_shift(struct AWB_fsm *fsm);
void awb_detect_light_source(struct AWB_fsm *fsm);
void awb_process_light_source(struct AWB_fsm *fsm);
void awb_update(struct AWB_fsm *fsm);
void awb_normalise(struct AWB_fsm *fsm);

/* a corner of a mesh: where it is, and the value there */
struct awb_point {
	uint16_t rg;
	uint16_t bg;
	int32_t value;
};

/* the smoothed averages of the last frames */
void fifo_push(uint16_t rg, uint16_t bg);
struct awb_point get_point(void);

int32_t interpl(int32_t x, int32_t x0, int32_t y0, int32_t x1, int32_t y1);
uint32_t get_index(int32_t x, const int16_t *pos);
struct awb_point init_interp_2d_point(uint32_t rg_idx, uint32_t bg_idx, const int16_t *mesh,
				      const uint16_t *rg_pos, const uint16_t *bg_pos);
struct awb_point init_interp_2d_point_LUT(int32_t rg_idx, int32_t bg_idx, int16_t rg_min,
					  int16_t rg_max, int16_t rg_step, int16_t bg_min,
					  int16_t bg_max, int16_t bg_step, const int16_t *mesh);
int32_t AWB_mesh_LUT(struct AWB_fsm *fsm, int32_t rg, int32_t bg, int16_t rg_min, int16_t rg_max,
		     int16_t rg_step, int16_t bg_min, int16_t bg_max, int16_t bg_step,
		     const int16_t *mesh);
int32_t mesh_AWB_getKnownSourceLight_weight_LUT(struct AWB_fsm *fsm, uint16_t rg, uint16_t bg,
						int32_t source_rg, int32_t source_bg);
void compute_weight(int32_t rg_ref, uint32_t bg_ref, const uint8_t *valid, uint32_t *weight,
		    const uint8_t *percent, struct AWB_fsm *fsm);

#endif /* __AWB_MESH_NBP_FSM_H__ */
