/*
 * Curves given by points: linear between them, constant outside.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include "apical_modulation.h"

#define FRAC_ONE	256

/* The first point behind x, from point 1 on; x is less than the last one's. */
static int find_u16(uint16_t x, const modulation_entry_t *p_table, int table_len)
{
	int i;

	for (i = 1; i < table_len; i++)
		if (x < p_table[i].x)
			break;
	return i;
}

/* between the points i - 1 and i, times FRAC_ONE */
static int interpolate_u16(uint16_t x, const modulation_entry_t *p)
{
	const modulation_entry_t *prev = p - 1;
	int frac = ((x - prev->x) << 8) / (p->x - prev->x);

	return prev->y * (FRAC_ONE - frac) + p->y * frac;
}

uint16_t calc_modulation_u16(uint16_t x, const modulation_entry_t *p_table, int table_len)
{
	const modulation_entry_t *p = &p_table[table_len - 1];

	if (x <= p_table[0].x)
		return p_table[0].y;
	if (x >= p->x)
		return p->y;

	p = &p_table[find_u16(x, p_table, table_len)];
	if (p->x == p[-1].x)
		return p->y;
	return interpolate_u16(x, p) >> 8;
}

uint32_t calc_modulation_u32(uint32_t x, const modulation_entry_32_t *p_table, int table_len)
{
	const modulation_entry_32_t *p = &p_table[table_len - 1], *prev;
	uint32_t frac;
	uint16_t i;

	if (x <= p_table[0].x)
		return p_table[0].y;
	if (x >= p->x)
		return p->y;

	for (i = 1; i < table_len; i++)
		if (x < p_table[i].x)
			break;
	p = &p_table[i];
	prev = p - 1;
	if (p->x == prev->x)
		return p->y;
	frac = ((x - prev->x) << 8) / (p->x - prev->x);
	return (prev->y * (FRAC_ONE - frac) + p->y * frac) >> 8;
}

/*
 * The curve, stretched so that it begins with target_min_y and ends with
 * target_max_y; 0 when it can't be.
 */
uint16_t calc_scaled_modulation_u16(uint16_t x, uint16_t target_min_y, uint16_t target_max_y, const modulation_entry_t *p_table, int table_len)
{
	const modulation_entry_t *first = &p_table[0];
	const modulation_entry_t *last = &p_table[table_len - 1];
	const modulation_entry_t *p;
	uint32_t scale_min, scale_max, scale;
	int pos;

	if (x <= first->x)
		return target_min_y;
	if (x >= last->x)
		return target_max_y;
	if (!first->y || !last->y)
		return 0;

	p = &p_table[find_u16(x, p_table, table_len)];
	if (p->x == p[-1].x)
		return p->y;

	/* the factor goes from one end's to the other's, Q8 */
	scale_min = ((uint32_t)target_min_y << 8) / first->y;
	scale_max = ((uint32_t)target_max_y << 8) / last->y;
	pos = ((x - first->x) << 8) / (last->x - first->x);
	scale = ((FRAC_ONE - pos) * scale_min + pos * scale_max) >> 8;
	return (scale * interpolate_u16(x, p)) >> 16;
}

/* ----- the points' x are equidistant from 0 to 65536, the table has y ---- */

/*
 * The distance of the points is rounded down: with a table_len - 1 that does
 * not divide 65536, an x near the end is behind the last point, and with two
 * points the distance does not fit in 16 bits and the result is the first.
 */
uint16_t calc_equidistant_modulation_u16(uint16_t x, const uint16_t *p_table, uint16_t table_len)
{
	uint16_t step, i, frac;

	if (x == 0)
		return p_table[0];
	if (x == 0xffff)
		return p_table[table_len - 1];
	if (table_len == 1)
		return p_table[0];
	step = 0x10000 / (table_len - 1);
	if (!step)
		return p_table[0];

	i = x / step;
	frac = ((x - i * step) << 8) / step;
	return (p_table[i] * (FRAC_ONE - frac) + p_table[i + 1] * frac) / FRAC_ONE;
}

uint32_t calc_equidistant_modulation_u32(uint32_t x, const uint32_t *p_table, uint32_t table_len)
{
	uint32_t step, i, frac;

	if (x == 0)
		return p_table[0];
	if (x == 0xffff)
		return p_table[table_len - 1];
	if (table_len == 1)
		return p_table[0];
	step = 0x10000 / (table_len - 1);
	if (!step)
		return p_table[0];

	i = x / step;
	frac = ((x - i * step) << 8) / step;
	return (p_table[i] * (FRAC_ONE - frac) + p_table[i + 1] * frac) / FRAC_ONE;
}

/* the other way round: from y to x, 0 to 65535 */
uint16_t calc_inv_equidistant_modulation_u16(uint16_t x, const uint16_t *p_table, uint16_t table_len)
{
	uint16_t step, frac;
	int i;

	if (x <= p_table[0])
		return 0;
	if (x >= p_table[table_len - 1])
		return 0xffff;
	if (table_len == 1)
		return 0;

	for (i = 1; i < table_len; i++)
		if (x < p_table[i])
			break;
	step = 0x10000 / (table_len - 1);
	if (p_table[i] == p_table[i - 1])
		return step * i;
	frac = ((x - p_table[i - 1]) << 8) / (p_table[i] - p_table[i - 1]);
	return (step * (i - 1) * (FRAC_ONE - frac) + step * i * frac) / FRAC_ONE;
}

uint32_t calc_inv_equidistant_modulation_u32(uint32_t x, const uint32_t *p_table, uint32_t table_len)
{
	uint32_t step, frac, i;

	if (x <= p_table[0])
		return 0;
	if (x >= p_table[table_len - 1])
		return 0xffff;
	if (table_len == 1)
		return 0;

	for (i = 1; i < table_len; i++)
		if (x < p_table[i])
			break;
	step = 0x10000 / (table_len - 1);
	if (p_table[i] == p_table[i - 1])
		return step * i;
	frac = ((x - p_table[i - 1]) << 8) / (p_table[i] - p_table[i - 1]);
	return ((i - 1) * (FRAC_ONE - frac) + i * frac) * step / FRAC_ONE;
}
