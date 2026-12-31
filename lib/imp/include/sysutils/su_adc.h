/* SPDX-License-Identifier: MIT */
/*
 * Auxiliary ADC channels (SADC).
 */
#ifndef __SU_ADC_H__
#define __SU_ADC_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * All functions return 0, or -1 on error.
 *
 * Call SU_ADC_Init() before any other function and SU_ADC_Exit() at the end.
 * Channels are numbered from 0: 8 on T10 to T31, 6 on T40 and T41, 1 on T23.
 */
int SU_ADC_Init(void);
int SU_ADC_Exit(void);

int SU_ADC_EnableChn(uint32_t chn_num);
int SU_ADC_DisableChn(uint32_t chn_num);

/* Read the current value of an enabled channel, as the driver returns it. */
int SU_ADC_GetChnValue(uint32_t chn_num, int *value);

#ifdef __cplusplus
}
#endif

#endif /* __SU_ADC_H__ */
