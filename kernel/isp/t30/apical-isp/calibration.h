/* SPDX-License-Identifier: GPL-2.0 */
/*
 * (C) COPYRIGHT 2011 - 2015 Apical Limited
 */

#ifndef __CALIBRATION_H__
#define __CALIBRATION_H__

#define PACK_DATE(y, m, d) (((((y)-2000) << 9)+(((m) & 0xF) << 5)+((d) & 0x1F)) & 0xFFFF)

#endif // __CALIBRATION_H__
