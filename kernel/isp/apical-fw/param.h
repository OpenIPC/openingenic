/*
 * The ISP firmware of T10, T20 and T30: constants that no calibration table has.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __PARAM_H__
#define __PARAM_H__

#include <linux/types.h>

extern const u16 sensor_calibration_date;
extern const u8 sensor_no;

/* the presets of the iridix command: maximum strength ... */
extern const u8 iridix_unlimit_strength_maximum_linear;
extern const u8 iridix_low_strength_maximum_linear;
extern const u8 iridix_medium_strength_maximum_linear;
extern const u8 iridix_high_strength_maximum_linear;
/* ... and the exposure, log2 in Q16, from which on there is no iridix */
extern const u32 iridix_unlimit_ev_lim_no_str_linear;
extern const u32 iridix_low_ev_lim_no_str_linear;
extern const u32 iridix_medium_ev_lim_no_str_linear;
extern const u32 iridix_high_ev_lim_no_str_linear;

#endif /* __PARAM_H__ */
