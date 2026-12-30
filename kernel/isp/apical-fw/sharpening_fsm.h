/*
 * The ISP firmware of T10, T20 and T30: the sharpening and antifog machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __SHARPENING_FSM_H__
#define __SHARPENING_FSM_H__

#include <linux/types.h>

#include <apical-isp/apical_firmware_config.h>

struct apical_isp;

enum sharpening_state {
	SHARPENING_STATE_INIT		= 0,
	SHARPENING_STATE_STOPPED	= 1,
	SHARPENING_STATE_READY		= 2,
	SHARPENING_STATE_UPDATE		= 3,
	SHARPENING_STATE_REQUEST	= 4,	/* does nothing */
};

/*
 * Antifog stretches the contrast: it looks for the darkest and the brightest
 * tones of the histogram and works out a black level and a gain.
 */
struct sharpening_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	u32 reserved[3];			/*   16 */
	u8 initialized;				/*   28: only set */
	u16 reserved1;
	u16 strength_scale;			/*   32: Q7 */
	u8 strength;				/*   34: what the API was given */
	u32 reserved2[10];			/*   36 */
	u8 antifog_mode;			/*   76: ANTIFOG_ENABLE, _DISABLE or 0 */
	u8 dark_margin;				/*   77: histogram bins */
	u8 bright_full;				/*   78: from this bin on it is white */
	/* shares of the pixels in percent, each divided by a scale below */
	u16 dark_share;				/*   80: may be darker than black */
	u16 bright_share;			/*   82: may be brighter than white */
	u16 dark_limit_share;			/*   84 */
	u16 bright_limit_share;			/*   86 */
	u32 dark_scale;				/*   88 */
	u32 bright_scale;			/*   92 */
	u8 reserved3;				/*   96: only cleared */
	s16 black;				/*   98: <= 0, added */
	u16 gain;				/*  100: Q8 */
	u8 gamma_bits;				/*  102: of the gamma table's values */
	u32 cum_hist[ISP_FULL_HISTOGRAM_SIZE];	/*  104: of about 10000000 pixels */
};						/* 1128 */

void au_read_histogram(struct sharpening_fsm *sharp);
void setup_parameters_to_default(struct sharpening_fsm *sharp);
void sharpening_initialize(struct sharpening_fsm *sharp);
void sharpening_update(struct sharpening_fsm *sharp);

#endif /* __SHARPENING_FSM_H__ */
