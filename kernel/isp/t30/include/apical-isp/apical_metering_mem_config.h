/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __APICAL_METERING_MEM_CONFIG_H__
#define __APICAL_METERING_MEM_CONFIG_H__


/*
 * (C) COPYRIGHT 2011 - 2014 Apical Limited
 */

#include "apical_isp_io.h"

// ------------------------------------------------------------------------------ //
// Instance 'metering_mem' of module 'metering_mem'
// ------------------------------------------------------------------------------ //

#define APICAL_METERING_MEM_BASE_ADDR (0x8000L)
#define APICAL_METERING_MEM_SIZE (0x4000)

#define APICAL_METERING_MEM_ARRAY_DATA_DEFAULT (0x0)
#define APICAL_METERING_MEM_ARRAY_DATA_DATASIZE (32)

// args: index (0-2415), data (32-bit)
static __inline void apical_metering_mem_array_data_write(uint32_t index, uint32_t data) {
	APICAL_WRITE_32(0x8000L + (index << 2), data);
}
static __inline uint32_t apical_metering_mem_array_data_read(uint32_t index) {
	return APICAL_READ_32(0x8000L + (index << 2));
}
// ------------------------------------------------------------------------------ //
#endif //__APICAL_METERING_MEM_CONFIG_H__
