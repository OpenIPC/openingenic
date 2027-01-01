/* SPDX-License-Identifier: GPL-2.0 */
/* Removed in Linux 3.11; the T10 and T20 sensor drivers still tell the ISP driver their chip this way. */
#ifndef __MEDIA_V4L2_CHIP_IDENT_H__
#define __MEDIA_V4L2_CHIP_IDENT_H__

enum {
	V4L2_IDENT_NONE		= 0,
	V4L2_IDENT_AMBIGUOUS	= 1,
	V4L2_IDENT_UNKNOWN	= 2,
};

#endif
