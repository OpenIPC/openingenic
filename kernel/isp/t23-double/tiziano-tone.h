/*
 * Tone mapping part of the two-sensor T23 ISP: lens distortion correction
 * (HLDC), defog, adaptive dynamic range (ADR) and colour lookup mapping (CLM).
 * The argument "vi" is the sensor's number.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TONE_H__
#define __TIZIANO_TONE_H__

#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/string.h>
#include <linux/errno.h>

#include <tx-isp-debug.h>
#include <txx-funcs.h>

#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-tparams.h"

static inline void write_pairs(u32 reg, const u32 *v, int n, u32 mask)
{
	int i;

	for (i = 0; i < n; i += 2)
		system_reg_write(reg + i * 2, (v[i + 1] & mask) << 16 | (v[i] & mask));
}

/* four fields at bits 0, 8, 16 and 24 */
static inline void write_quad(u32 reg, const u32 *v)
{
	system_reg_write(reg, v[3] << 24 | v[2] << 16 | v[1] << 8 | v[0]);
}

/* y at x on the line from (x0, y0) to (x1, y1), for any order of the values */
static inline u32 tone_interpolate(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	u32 dx = x1 > x0 ? x1 - x0 : x0 - x1;
	u32 d = x > x0 ? x - x0 : x0 - x;

	return y1 < y0 ? y0 - d * (y0 - y1) / dx : y0 + d * (y1 - y0) / dx;
}

/* ---- tables of tuning parameters, one per sensor ---- */

/* data = NULL: a place in the parameters that is not used */
struct tone_param {
	void *data;			/* the first sensor's table */
	u32 size;			/* of one sensor's */
};

#define TONE_PARAM(a)	{ (a)[0], sizeof((a)[0]) }

/* sensor vi's table, from the first sensor's and the size of one */
static inline void *tone_table(const void *first, u8 vi, u32 size)
{
	return (u8 *)first + vi * size;
}

/* takes a module's tables from a message */
static inline void tone_params_load(const struct tone_param *p, int n, u8 vi, const void *from)
{
	for (; n; n--, p++) {
		if (p->data)
			memcpy(tone_table(p->data, vi, p->size), from, p->size);
		from += p->size;
	}
}

/* writes a module's tables to buf, and their size to *size */
static inline void tone_params_store(const struct tone_param *p, int n, u8 vi, void *buf, int *size)
{
	*size = 0;
	for (; n; n--, p++) {
		if (p->data)
			memcpy(buf + *size, tone_table(p->data, vi, p->size), p->size);
		*size += p->size;
	}
}

/* ---- the buffers for the hardware's statistics ---- */

#define TONE_STAT_SIZE		0x1000
#define TONE_STAT_BUFS		4

struct tone_stat_buf {
	u32 count;			/* of TONE_STAT_SIZE: 4, or 1 if there are two sensors */
	void *vaddr;
	u32 paddr;
};

/* Keeps the buffers that are there.  ctrl_reg: the number of buffers - 1, and
 * after it the four addresses */
int tone_stat_alloc(struct tone_stat_buf **stat, int count, u32 ctrl_reg);
void tone_stat_free(struct tone_stat_buf **stat);
/* the first buffer for all four addresses */
void tone_stat_write_addr(const struct tone_stat_buf *stat, u32 ctrl_reg);
/* the buffer at the physical address addr, ready to be read, or NULL */
void *tone_stat_filled(const struct tone_stat_buf *stat, u32 addr);

/* ---- HLDC ---- */

int tisp_hldc_con_par_cfg(u8 vi);
void tisp_hldc_all_par_cfg(u8 vi);
int tisp_hldc_par_refresh(u8 vi, int enable);
int tiziano_hldc_params_refresh(u8 vi);
int tisp_hldc_init(u8 vi);

/* ---- CLM ---- */

int tisp_clm_init(u8 vi);
int tiziano_clm_params_refresh(u8 vi);
int tiziano_clm_dn_params_refresh(u8 vi);
int tiziano_set_parameter_clm(u8 vi);
void tisp_clm_set_all_reg_cfg(u8 vi);
int tisp_clm_param_array_get(u8 vi, void *buf, int *size);
int tisp_clm_param_array_set(u8 vi, void *buf);

/* ---- defog ---- */

/* single = 1: the sensor has the hardware for itself */
int tisp_defog_init(u8 vi, u32 width, u32 height, u8 single);
void tisp_defog_deinit(u8 vi);
int tisp_defog_malloc_cfg(int vi);
int tisp_defog_multi_sensor_malloc_cfg(int vi);
int tiziano_defog_params_refresh(u8 vi);
int tiziano_defog_dn_params_refresh(u8 vi);
int tisp_defog_ev_update(u8 vi, u64 ev);
int tiziano_defog_interrupt_static(u8 vi);
int tisp_defog_process(u8 vi);
/* when it is the sensor's turn */
void tisp_defog_all_reg_cfg(u8 vi);
int tisp_defog_set_reg_params(u8 vi);
int tisp_defog_params_init(u8 vi);
int tisp_defog_param_array_get(u8 vi, void *buf, int *size);
int tisp_defog_param_array_set(u8 vi, void *buf);
int tisp_g_defog_str_internal(u8 vi, u8 *strength);
int tisp_s_defog_str_internal(u8 vi, const u8 *strength);

/* ---- ADR ---- */

/* Tables of tone_block_weights(), each of 32 entries (radius: 31). */
struct tone_weights {
	int unit;			/* of the distances: 8 or 4 pixels */
	u32 *radius;
	u32 *count[3];			/* scratch */
	u32 *sum[5];			/* scratch */
	u32 *lut[5];			/* the result: 22, 12, 21, 02, 20 */
};

int tone_distance_class(int y, int x, int cy, int cx, const u32 *radius, int unit);
void tone_block_weights(const struct tone_weights *t, int w, int h, u32 size);

int tisp_adr_init(u8 vi, u32 width, u32 height, u8 single);
void tisp_adr_deinit(u8 vi);
int tisp_adr_malloc_cfg(int vi);
int tisp_adr_multi_sensor_malloc_cfg(int vi);
int tiziano_adr_params_refresh(u8 vi);
int tiziano_adr_dn_params_refresh(u8 vi);
int tiziano_adr_gamma_refresh(u8 vi);
int tisp_adr_wdr_en(u8 vi, int enable);
int tisp_adr_ev_update(u64 ev, u8 vi);		/* in this order */
int tiziano_adr_interrupt_static(u8 vi);
int tisp_adr_process(u8 vi);
int tisp_adr_all_reg_cfg(u8 vi);		/* when it is the sensor's turn */
int tisp_adr_param_array_get(u8 vi, void *buf, int *size);
int tisp_adr_param_array_set(u8 vi, void *buf);
int tisp_g_adr_str_internal(u8 vi, u32 *strength);
int tisp_s_adr_str_internal(u8 vi, u32 strength);

int tisp_push_gamma_for_adr(u8 vi, u16 *gamma);

#endif
