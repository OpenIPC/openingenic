/*
 * The ISP firmware of T10, T20 and T30: tables for the image stabilisation.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "dis.h"

/* exp(-i / sigma), 2^24 is one */
u32 exp_lut_16fx[DIS_GAUSS_LUT_SIZE] = {
	16777216, 15760735, 14805841, 13908800,
	13066109, 12274473, 11530800, 10832185,
	10175896, 9559369, 8980197, 8436114,
	7924995, 7444844, 6993784, 6570052,
};

u32 exp_lut_8fx[DIS_GAUSS_LUT_SIZE] = {
	16777216, 14805841, 13066109, 11530800,
	10175896, 8980197, 7924995, 6993784,
	6171993, 5446764, 4806753, 4241944,
	3743503, 3303629, 2915442, 2572869,
};

u32 exp_lut_4fx[DIS_GAUSS_LUT_SIZE] = {
	16777216, 13066109, 10175896, 7924995,
	6171993, 4806753, 3743503, 2915442,
	2270549, 1768305, 1377157, 1072531,
	835288, 650523, 506628, 394562,
};

u32 exp_lut_2fx[DIS_GAUSS_LUT_SIZE] = {
	16777216, 10175896, 6171993, 3743503,
	2270549, 1377157, 835288, 506628,
	307285, 186378, 113043, 68564,
	41586, 25223, 15298, 9279,
};
