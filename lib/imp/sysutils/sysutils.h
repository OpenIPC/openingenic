/* SPDX-License-Identifier: MIT */
/*
 * Common to all files of libsysutils.so: logging and what differs by SoC.
 */
#ifndef SYSUTILS_H
#define SYSUTILS_H

#include <errno.h>
#include <string.h>

#include <imp/imp_log.h>

#define SU_API		__attribute__((visibility("default")))
#define ARRAY_SIZE(a)	(sizeof(a) / sizeof((a)[0]))

/*
 * SU_VERSION		what SU_Base_GetVersion() reports
 * ADC_CHANNELS		number of ADC device files
 * HAVE_EFUSE_PROC	the chip ID comes from /proc, else as in efuse.c
 * HAVE_ADC_VREF	the ADC driver wants its reference voltage
 */
#if defined(SOC_T10) || defined(SOC_T20)
#define SU_VERSION	"3.12.0"
#define ADC_CHANNELS	8
#define HAVE_EFUSE_PROC	1
#elif defined(SOC_T21)
#define SU_VERSION	"1.0.33"
#define ADC_CHANNELS	8
#elif defined(SOC_T23)
#define SU_VERSION	"1.1.0"
#define ADC_CHANNELS	1
#define HAVE_ADC_VREF	1
#elif defined(SOC_T30)
#define SU_VERSION	"1.0.5"
#define ADC_CHANNELS	8
#define HAVE_EFUSE_PROC	1
#elif defined(SOC_T31)
#define SU_VERSION	"1.1.6"
#define ADC_CHANNELS	8
#elif defined(SOC_T40) || defined(SOC_T41)
#define SU_VERSION	"1.2.0"
#define ADC_CHANNELS	6
#else
#error "SOC is not set"
#endif

#ifdef HAVE_EFUSE_PROC
int read_efuse_id(unsigned int id[4]);
#endif

/* For messages that do not come from the function they name. */
#define su_log_as(func, tag, level, ...)				\
	imp_log_fun(level, IMP_Log_Get_Option(), IMP_LOG_OUT_SERVER,	\
		    tag, __FILE__, __LINE__, func, __VA_ARGS__)

#define su_log(tag, level, ...)	su_log_as(__func__, tag, level, __VA_ARGS__)

#endif /* SYSUTILS_H */
