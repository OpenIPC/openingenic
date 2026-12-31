/* SPDX-License-Identifier: MIT */
/*
 * What the ISP part needs from the rest of libimp and from libalog.
 * Nothing else outside this directory is called, besides the C library.
 */
#ifndef DEPS_H
#define DEPS_H

#include <stdint.h>

/* libalog */
int IMP_Log_Get_Option(void);
void imp_log_fun(int level, int option, int module, const char *tag,
		 const char *file, int line, const char *func,
		 const char *fmt, ...);

/* the allocator of the reserved memory; only these matter here */
typedef struct {
	char other[0x80];
	uint32_t vaddr;
	uint32_t paddr;
	uint32_t size;
	char reserved[0x94 - 0x8c];
} IMPAlloc;

int IMP_Alloc(IMPAlloc *alloc, int size, const char *name);
int IMP_Free(IMPAlloc *alloc, uint32_t vaddr);

enum { LOG_DEBUG = 3, LOG_INFO, LOG_WARN, LOG_ERROR };

/* the frame source */
void set_framesource_fps(int num, int den);
void set_framesource_changewait_cnt(void);

/* the encoder */
int IMP_Encoder_RequestIDR(int channel);

/* the noise reduction between the ISP and the encoder */
#if defined(CHIP_T10) || defined(CHIP_T20) || defined(CHIP_T30)
int refresh_ncu_params(uint32_t gain);
#endif
#if defined(CHIP_T10) || defined(CHIP_T20) || defined(CHIP_T21)
int IMP_Encoder_EnableAllNCUDenoise(void);
int IMP_Encoder_DisableAllNCUDenoise(void);
#endif
#if defined(CHIP_T10) || defined(CHIP_T20)
int init_ncu_params(const char *sensor);
#endif

#ifdef CHIP_T30
int ncu_hal_init(const char *sensor, int width, int height);
int ncu_hal_buf_size(void);
int ncu_hal_buf_init(uint32_t vaddr, uint32_t paddr, uint32_t size);
int ncu_ctrl_bypass(int on);
int ncu_ctrl_update(uint32_t gain);
int ncu_ctrl_update_mode(int night);
int read_reg_32(uint32_t addr, uint32_t *value);
int write_reg_32(uint32_t addr, uint32_t value);
int get_cpu_id(void);
#endif

#ifdef CHIP_T21
int _get_encoder_max_resolution(int *width, int *height);
int set_sensor_resolution(int width, int height);
int get_cpu_id(void);
#endif

#if defined(CHIP_T23) || defined(CHIP_T40) || defined(CHIP_T41)
#define CHIP_HAS_ISP_OSD
/* the OSD of the ISP; the arguments are passed on as they are */
int IMP_OSD_SetPoolSize_ISP(int size);
int IMP_OSD_CreateRgn_ISP(int channel, void *attr);
int IMP_OSD_SetRgnAttr_PicISP(int channel, int handle, void *attr);
int IMP_OSD_GetRgnAttr_ISPPic(int channel, int handle, void *attr);
int IMP_OSD_ShowRgn_ISP(int channel, int handle, int show);
int IMP_OSD_DestroyRgn_ISP(int channel, int handle);
#endif
#endif
