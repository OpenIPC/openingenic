/*
 * The ISP firmware of T10, T20 and T30: constants that no calibration table has.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "param.h"

const u16 sensor_calibration_date = 0;
const u8 sensor_no = 4;

const u8 iridix_unlimit_strength_maximum_linear = 255;
const u8 iridix_low_strength_maximum_linear = 110;
const u8 iridix_medium_strength_maximum_linear = 190;
const u8 iridix_high_strength_maximum_linear = 255;

const u32 iridix_unlimit_ev_lim_no_str_linear = 0xf76fa2;
const u32 iridix_low_ev_lim_no_str_linear = 0x12a3dd;
const u32 iridix_medium_ev_lim_no_str_linear = 0x12a3dd;
const u32 iridix_high_ev_lim_no_str_linear = 0x18be5d;
