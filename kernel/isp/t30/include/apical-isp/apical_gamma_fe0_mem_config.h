/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __APICAL_GAMMA_FE0_MEM_CONFIG_H__
#define __APICAL_GAMMA_FE0_MEM_CONFIG_H__


/*
 * (C) COPYRIGHT 2011 - 2014 Apical Limited
 */

#include "apical_isp_io.h"

// ------------------------------------------------------------------------------ //
// Instance 'gamma_fe0_mem' of module 'gamma_fe0_mem'
// ------------------------------------------------------------------------------ //

#define APICAL_GAMMA_FE0_MEM_BASE_ADDR (0x2800L)
#define APICAL_GAMMA_FE0_MEM_SIZE (0x100)

#define APICAL_GAMMA_FE0_MEM_ARRAY_DATA_DEFAULT (0x0)
#define APICAL_GAMMA_FE0_MEM_ARRAY_DATA_DATASIZE (32)

// args: index (0-32), data (32-bit)
static __inline void apical_gamma_fe0_mem_array_data_write(uint32_t index, uint32_t data) {
	APICAL_WRITE_32(0x2800L + (index << 2), data);
}
static __inline uint32_t apical_gamma_fe0_mem_array_data_read(uint32_t index) {
	return APICAL_READ_32(0x2800L + (index << 2));
}
// ------------------------------------------------------------------------------ //
#endif //__APICAL_GAMMA_FE0_MEM_CONFIG_H__
