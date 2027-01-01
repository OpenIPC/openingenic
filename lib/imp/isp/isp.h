/* SPDX-License-Identifier: MIT */
/* Shared by the files of the ISP part, for the chips T10 to T31. */
#ifndef ISP_H
#define ISP_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "deps.h"
#include "isp_ioctl.h"
#include "isp_types.h"

#define ISP_MASKS	24

/* IMPISPTemperDenoiseAttr: noise reduction over time */
struct isp_temper {
	int mode;		/* off, automatic, by hand */
	uint8_t strength;
#if ISP_GEN == 0
	uint8_t max, min;	/* with TEMPER_RANGE */
#endif
};
enum { TEMPER_OFF, TEMPER_AUTO, TEMPER_MANUAL, TEMPER_RANGE };

/* IMPISPDrcAttr */
struct isp_raw_drc {
	int mode;		/* 0: by hand; T10 and T20, 6: between slope_min and slope_max */
	uint8_t strength;
	uint8_t slope_max;
	uint8_t slope_min;
	uint16_t black_level;
	uint16_t white_level;
};

/* what was set last */
struct isp_tuning {
	int antiflicker[ISP_SENSORS];
	uint8_t brightness[ISP_SENSORS];
	uint8_t contrast[ISP_SENSORS];
	uint8_t saturation[ISP_SENSORS];
	uint8_t sharpness[ISP_SENSORS];
	int fps_num;
	int fps_den;
	int isp_process;
	int fw_freeze;
#if ISP_GEN < 3
	struct isp_temper temper;
#if ISP_GEN == 1
	int strength_unknown;	/* temper.strength is not from the user */
#endif
	struct isp_raw_drc drc;
	int wdr;
#endif
#ifdef ISP_HAS_BLOCKS
	struct isp_mask_block mask[ISP_MASKS];
	struct isp_draw_block draw;	/* block 0 */
#endif
};

/* ispdev.state */
#define ISP_OPEN	1
#define ISP_RUN		2	/* added while the sensor is enabled */

/* ispdev.tuning_state */
#define TUNING_RUN	2

struct ispdev {
	char name[32];
	int fd;
	unsigned int state;
	IMPSensorInfo sensor;
	char tuning_name[32];
	int tuning_fd;
	struct isp_tuning *tuning;
	int mem_fd;
	void *regs;
	int tuning_state;
	IMPAlloc *ncubuf;
#ifdef ISP_HAS_NCU
	int ncu_mode;
#endif
#ifdef ISP_HAS_WDR
	int wdr;
	IMPAlloc *wdrbuf;
#endif
#if ISP_GEN >= 3
	struct isp_algo_ops ae;
	struct isp_algo_ops awb;
#endif
};

/* the API as used between the files */
int IMP_ISP_SetAeAlgoFunc_internal(struct isp_algo_ops *ops);
int IMP_ISP_SetAwbAlgoFunc_internal(struct isp_algo_ops *ops);
void IMP_ISP_SetAeAlgoFunc_close(void);
void IMP_ISP_SetAwbAlgoFunc_close(void);
int IMP_ISP_Tuning_GetISPRunningMode(int *mode);
int IMP_ISP_Tuning_GetISPRunningMode_Sec(int *mode);
int IMP_ISP_Tuning_GetTotalGain(uint32_t *gain);

#if ISP_GEN < 3
int IMP_ISP_Tuning_SetTemperDnsAttr(const struct isp_temper *attr);
#endif

#pragma GCC visibility push(hidden)
/* ispdev.tuning points to it while tuning is on.  It is never freed: a call may still be at it then. */
extern struct isp_tuning isp_tuning_data;
extern struct ispdev *gISPdev;
void isp_buffer_free(IMPAlloc **buf);

#if ISP_GEN < 3
/* while the encoder reduces the noise the driver must not */
extern uint8_t denoise_by_encoder;
#endif

#ifdef ISP_HAS_NCU
int isp_has_ncu(void);
void isp_ncu_sensor_size(unsigned int width, unsigned int height);
int isp_ncu_start(struct ispdev *dev, uint32_t isp_size, const char *func, int line);
int isp_ncu_tuning(struct ispdev *dev, const char *func, int line);
void isp_ncu_day(struct ispdev *dev);
void isp_ncu_changed(struct ispdev *dev, int mode);
int isp_ncu_update(uint32_t gain);
#endif

/* the second one of two functions, for the second sensor */
#if ISP_SENSORS > 1
#define SECOND(function)	function
#else
#define SECOND(function)
#endif

/* 3A algorithms of the user */
extern int isp_ae_algo_on, isp_awb_algo_on;
extern struct isp_algo_ops *ae_func_tmp, *awb_func_tmp;
void isp_ae_algo_notify(struct ispdev *dev, int event, void *data);

/* the thread that looks after the picture once a second */
struct isp_daemon_job {
	const char *name;
	int (*func)(void *arg);
};

int isp_tuning_deamon_init(void);
int isp_tuning_deamon_deinit(void);
int isp_tuning_deamon_func_add(const char *name, int (*func)(void *));
int isp_tuning_deamon_func_del(const char *name, int (*func)(void *));
unsigned int isp_tuning_deamon_mask(void);
#define ISP_DAEMON_JOBS	(ISP_GEN < 2 ? 4 : 3)
extern const struct isp_daemon_job isp_daemon_jobs[ISP_DAEMON_JOBS];

/* tuning */
int isp_tuning_ctrl(struct ispdev *dev, int dir, unsigned int cid, int sensor, uint32_t *value);
int isp_tuning_check(const void *arg, int need_arg, const char *func, int line);
void isp_movestate_load(const char *sensor);
extern pthread_mutex_t isp_mode_mutex;
#pragma GCC visibility pop

/* 1 by day; the encoder reads it before each picture, so it is exported */
extern int is_isp_day;
#endif
