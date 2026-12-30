/*
 * What the T41 ISP's modules offer each other and the core.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MODULES_H__
#define __TIZIANO_MODULES_H__

#include <linux/types.h>
#include "tiziano-math.h"
#include "tiziano-core.h"
#include "tiziano-api.h"

/* what a module does about a suspend: the core walks through tpm_cb */
enum tisp_pm_module {
	TISP_PM_AE,
	TISP_PM_AWB,
	TISP_PM_BLC,
	TISP_PM_GIB,
	TISP_PM_LSC,
	TISP_PM_TMO,
	TISP_PM_DPC,
	TISP_PM_ADR,
	TISP_PM_DMSC,
	TISP_PM_GAMMA,
	TISP_PM_DEFOG,
	TISP_PM_LCE,
	TISP_PM_MDNS,
	TISP_PM_AF,
	TISP_PM_YDNS,
	TISP_PM_CDNS,
	TISP_PM_SDNS,
	TISP_PM_YSP,
	TISP_PM_BCSH,
	TISP_PM_CLM,
	TISP_PM_CCM,
	TISP_PM_GSM,
	TISP_PM_HLDC,
	TISP_PM_TSTP,
	TISP_PM_RAW,
	TISP_PM_CSC,
	TISP_PM_MSCA,
	TISP_PM_WDR,
	TISP_PM_NUM,
};

struct tisp_pm_cb {
	int (*get_regsize)(int dev, u32 *num);	/* adds the registers that suspend saves */
	int (*suspend)(int dev, u32 **buf);	/* writes pairs of address and value */
	int (*resume)(int dev);			/* after the registers were written back */
};
extern struct tisp_pm_cb tpm_cb[TISP_PM_NUM];

/*
 * Modules without a header of their own. init and deinit are for a sensor,
 * dn_params_refresh follows a switch between day and night ("mode" 1), and the
 * param_arrays are for the tuning tool. Gains are log2, .16.
 */
int tisp_dpc_init(int dev);
int tisp_dpc_deinit(int dev);
int tisp_dpc_dn_params_refresh(int dev, int mode);
int tisp_dpc_wdr_en(int dev, int enable);
int tisp_dpc_l_gain_update(int dev, u64 gain);
int tisp_dpc_s_gain_update(int dev, u64 gain);
int tisp_dpc_param_array_get(int dev, void *buf, u32 *size);
int tisp_dpc_param_array_set(int dev, const void *buf);
void tisp_s_dpc_ratio(int dev);

int tisp_dmsc_init(int dev);
int tisp_dmsc_deinit(int dev);
int tisp_dmsc_dn_params_refresh(int dev, int mode);
int tisp_dmsc_refresh(int dev, u32 gain);
int tisp_dmsc_param_array_get(int dev, void *buf, u32 *size);
int tisp_dmsc_param_array_set(int dev, const void *buf);

#define GAMMA_POINTS		129
#define GAMMA_EV_POINTS		10
/* as in the tuning file */
struct gamma_params {
	u16 ir_lut[GAMMA_POINTS];
	u32 ev[GAMMA_EV_POINTS];
	u16 lut[GAMMA_POINTS];
	u8 strength[GAMMA_EV_POINTS];	/* at these exposures */
};

struct gamma_attr;
#define TISP_GAMMA_ATTR_SIZE	0x108
int tisp_gamma_init(int dev);
int tisp_gamma_deinit(int dev);
int tisp_gamma_dn_params_refresh(int dev, int mode);
int tisp_gamma_wdr_en(int dev, int enable);
int tisp_gamma_ev_update(int dev, u64 ev);
int tisp_gamma_param_array_get(int dev, void *buf, u32 *size);
int tisp_gamma_param_array_set(int dev, const void *buf);
int tisp_gamma_set_attr(int dev, const struct gamma_attr *attr, int ir);
int tisp_gamma_get_attr(int dev, struct gamma_attr *attr, int ir);

int tisp_mdns_init(int dev, const struct tisp_sensor_info *sensor);
int tisp_mdns_deinit(int dev);
int tisp_mdns_dn_params_refresh(int dev, int mode);
int tisp_mdns_wdr_en(int dev, int enable);
int tisp_mdns_refresh(int dev, u32 gain);
/* before and after the block is switched on or off */
void tisp_mdns_start(int dev);
void tisp_mdns_reg_trig(int dev);
int tisp_mdns_param_array_get(int dev, void *buf, u32 *size);
int tisp_mdns_param_array_set(int dev, const void *buf);
void tisp_s_mdns_ratio(int dev);

int tisp_ydns_init(int dev);
int tisp_ydns_deinit(int dev);
int tisp_ydns_dn_params_refresh(int dev);
int tisp_ydns_refresh(int dev, u32 gain);
int tisp_ydns_param_array_get(int dev, void *buf, u32 *size);
int tisp_ydns_param_array_set(int dev, const void *buf);

int tisp_cdns_init(int dev);
int tisp_cdns_deinit(int dev);
int tisp_cdns_dn_params_refresh(int dev);
int tisp_cdns_refresh(int dev, u32 gain);
int tisp_cdns_param_array_get(int dev, void *buf, u32 *size);
int tisp_cdns_param_array_set(int dev, const void *buf);

int tisp_sdns_init(int dev);
int tisp_sdns_deinit(int dev);
int tisp_sdns_refresh(int dev, u32 gain);
int tisp_sdns_param_array_get(int dev, void *buf, u32 *size);
int tisp_sdns_param_array_set(int dev, const void *buf);
void tisp_s_sdns_ratio(int dev);

int tisp_ysp_init(int dev);
int tisp_ysp_deinit(int dev);
int tisp_ysp_dn_params_refresh(int dev);
int tisp_ysp_refresh(int dev, u32 gain);
int tisp_ysp_param_array_get(int dev, void *buf, u32 *size);
int tisp_ysp_param_array_set(int dev, const void *buf);
int tisp_ysp_sharpness_set(int dev, int value);

/* the range conversion behind the scaler */
void tisp_csccr_default_mode(void);
void tisp_csccr_range_stretch_mode(void);
void tisp_csccr_range_compress_mode(void);

/* for an algorithm in user space, see tiziano-ae.h */
struct tisp_ae_algo_init;
struct tisp_ae_algo_attr;
void tisp_ae_algo_init(int dev, int enable, struct tisp_ae_algo_init *init);
void tisp_ae_algo_handle(int dev, const struct tisp_ae_algo_attr *attr);

/* ---- raw pictures between the pipeline and memory, tiziano-raw.c ---- */

/* one direction */
struct tisp_raw_chan {
	u32 addr;
	u32 enable;
	u32 mode;		/* bytes of a pixel; of tisp_raw_ctl one less */
	u32 format;		/* the register's value */
};

struct tisp_raw_frame {
	u32 width;
	u32 height;
	u32 wdr;
	struct tisp_raw_chan read;
	struct tisp_raw_chan write;
};

#define TISP_RAW_BUF_NUM	4
struct tisp_raw_ctl {
	u32 enable;
	struct tisp_raw_frame frame;
	u32 buf[TISP_RAW_BUF_NUM];	/* to write to, the first 0 ends the list */
};

/* for the debug node */
struct tisp_raw_info {
	u32 reserved[3];
	u32 read_frames;
	u32 written_frames;
	u32 set_calls;
	u32 get_calls;
	u32 read_addr;
};
extern struct tisp_raw_info tisp_raw_info;

int tisp_raw_init(int dev, const struct tisp_sensor_info *sensor);
int tisp_raw_deinit(int dev);
int tisp_raw_pm_get_regsize(int dev, u32 *num);
int tisp_raw_pm_suspend(int dev, u32 **buf);
int tisp_raw_pm_resume(int dev);
int tisp_raw_rdma_fd_interrupt(int dev);
int tisp_raw_wdma_fd_interrupt(int dev);
int tisp_ddr_to_isp_raw(int dev, const struct tisp_raw_frame *frame);
int tisp_isp_to_ddr_raw(int dev, const struct tisp_raw_frame *frame);
/* a frame was written, *addr gets where */
int tisp_raw_get_rw_handler(int dev, u32 *addr);
/* the next frame to read */
int tisp_raw_set_rw_handler(int dev, u32 *addr);
int tisp_raw_set_rw_control(int dev, const struct tisp_raw_ctl *ctl);
int tisp_raw_set_row_control(int dev, const struct tisp_raw_ctl *ctl);

#endif /* __TIZIANO_MODULES_H__ */
