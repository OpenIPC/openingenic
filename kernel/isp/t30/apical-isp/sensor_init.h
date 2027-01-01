/* SPDX-License-Identifier: GPL-2.0 */
/*
 * (C) COPYRIGHT 2011 - 2015 Apical Limited
 */

#ifndef __SENSOR_INIT_H__
#define __SENSOR_INIT_H__

#include "apical_sbus.h"
#include <apical-isp/apical_configuration.h>

#if SENSOR_BINARY_SEQUENCE == 1
#define sensor_load_sequence sensor_load_binary_sequence
#else
#define sensor_load_sequence sensor_load_array_sequence
#endif

typedef struct sensor_reg_t {
	uint16_t address ;
	uint16_t value ;
} sensor_reg_t ;

void sensor_load_binary_sequence(apical_sbus_ptr_t p_sbus, const char *sequence, int group);
void sensor_load_array_sequence(apical_sbus_ptr_t p_sbus, const sensor_reg_t **sequence, int group);

#endif /* __SENSOR_INIT_H__ */
