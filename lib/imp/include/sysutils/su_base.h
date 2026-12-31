/* SPDX-License-Identifier: MIT */
/*
 * Device identity, real time clock, alarm and power control.
 */
#ifndef __SU_BASE_H__
#define __SU_BASE_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVICE_ID_MAGIC		"53ef"
#define DEVICE_ID_MAGIC_LEN	4
#define DEVICE_ID_LEN		32
#define MAX_INFO_LEN		64

/* Device model, a string. */
typedef struct {
	char chr[MAX_INFO_LEN];
} SUModelNum;

/* Version of this library, a string. */
typedef struct {
	char chr[MAX_INFO_LEN];
} SUVersion;

/* Chip ID, a string of hexadecimal digits. */
typedef union {
	char chr[MAX_INFO_LEN];
	uint8_t hex[MAX_INFO_LEN];
} SUDevID;

typedef struct {
	int sec;	/* 0 to 59 */
	int min;	/* 0 to 59 */
	int hour;	/* 0 to 23 */
	int mday;	/* 1 to 31 */
	int mon;	/* 1 to 12 */
	int year;	/* full year, above 1900 */
} SUTime;

typedef enum {
	WKUP_KEY = 1,	/* wake up by key */
	WKUP_ALARM,	/* wake up by RTC alarm */
} SUWkup;

/* All functions return 0, or a negative value on error. */

int SU_Base_GetModelNumber(SUModelNum *modelNum);
int SU_Base_GetVersion(SUVersion *version);
int SU_Base_GetDevID(SUDevID *devID);

/* Read and set the RTC. The system time is not changed. */
int SU_Base_GetTime(SUTime *time);
int SU_Base_SetTime(SUTime *time);

/* Seconds since 1970-01-01 00:00:00 from an SUTime. */
int SU_Base_SUTime2Raw(SUTime *suTime, uint32_t *rawTime);

/*
 * The other direction. Careful: here mon counts from 0 and year from 1900,
 * as in struct tm. The result does not fit the other functions unchanged.
 */
int SU_Base_Raw2SUTime(uint32_t *rawTime, SUTime *suTime);

/*
 * RTC alarm. Set the time first, then enable it; enabling fails when the
 * alarm is not later than the RTC time.
 */
int SU_Base_SetAlarm(SUTime *time);
int SU_Base_GetAlarm(SUTime *time);
int SU_Base_EnableAlarm(void);
int SU_Base_DisableAlarm(void);

/* Wait for the alarm. Also returns 0 after timeoutMsec without an alarm. */
int SU_Base_PollingAlarm(uint32_t timeoutMsec);

/* Ask init to power off or to restart. Both return before it happens. */
int SU_Base_Shutdown(void);
int SU_Base_Reboot(void);

/* Suspend to RAM. Returns after the wake-up. */
int SU_Base_Suspend(void);

/* Select the wake-up source before SU_Base_Suspend(). T41 only. */
int SU_Base_SetWkupMode(SUWkup mode);

#ifdef __cplusplus
}
#endif

#endif /* __SU_BASE_H__ */
