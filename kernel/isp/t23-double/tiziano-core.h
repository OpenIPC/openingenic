/*
 * The T23 ISP firmware's core: the types, the state and the services that
 * the other tiziano-*.c files and the ISP device driver share.
 *
 * Two sensors share the ISP, which makes a picture of one, then of the other.
 * All settings exist once per sensor; before each picture tisp_rcfg_cfg_trig()
 * writes those of its sensor to the registers.  "vi" is the sensor's index.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_CORE_H__
#define __TIZIANO_CORE_H__

#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/types.h>
#include <linux/wait.h>

#include "tiziano-tparams.h"

/* registers */
#define ISP_FRAME_SIZE		0x0004
#define ISP_BAYER		0x0008
#define ISP_TOP_BYPASS		0x000c
#define ISP_TOP_CTL		0x0010
#define ISP_IR_CTL		0x001c
#define ISP_WDR_CTL		0x002c
#define ISP_IRQ_MASK		0x0030
#define ISP_START		0x0800
#define ISP_RUN_MODE		0x0804

#define TISP_SENSORS	2
#define TISP_DEV_NUM	3	/* the interface knows one more */

static inline bool tisp_vi_valid(int vi)
{
	return vi >= 0 && vi < TISP_SENSORS;
}

/* st_top_cfg[vi][TOP_*]: 1 turns the block off */
enum tisp_top_block {
	TOP_LSC		= 6,
	TOP_ADR		= 7,
	TOP_CCM		= 9,
	TOP_DEFOG	= 11,
	TOP_CLM		= 13,
	TOP_BCSH	= 16,
	TOP_MODULES	= 19,	/* the user can turn those before it on and off */
	TOP_SHADOW	= 31,
	TOP_NUM		= 32,
};

/* The sensor as tisp_init() gets it. */
struct tisp_sensor_info {
	u32 width;
	u32 height;
	u32 bayer;
	u8 reserved0;
	char name[16];
	u32 max_again;		/* log2, .16 */
	u32 max_dgain;
	u32 again;
	u32 dgain;
	u32 fps;		/* numerator << 16 | denominator */
	u32 reserved1[2];
	u16 min_integration_time;
	u16 min_integration_time_native;
	u16 max_integration_time_native;
	u16 integration_time_limit;
	u32 integration_time;
	u16 total_width;
	u16 total_height;
	u16 max_integration_time;
	u16 integration_time_apply_delay;
	u16 again_apply_delay;
	u16 dgain_apply_delay;
	u16 one_line_expr_in_us;
	u16 min_integration_time_short;
	u16 max_integration_time_short;
	u32 integration_time_short;
	u32 max_again_short;	/* log2, .16 */
	u32 again_short;
	u32 max_dgain_short;	/* log2, .16 */
	u32 reserved2;
	u16 reserved5[4];
	u32 reserved3;
	u32 day_night;		/* 0 day, 1 night: the parameters in use */
	u32 dev;
	u32 sensor_num;		/* 1: this sensor has the ISP for itself */
	u32 reserved4[5];
};

/* The sensors. */
struct tisp_par_info {
	struct tisp_sensor_info sensor[TISP_DEV_NUM];
	u32 reserved[6];
};

/* what the tuning tool wants to know first */
struct tisp_common_par {
	char path[64];		/* the tuning file */
	char sensor[16];
	char soc[16];
	u8 reserved4[64];
	u32 width;
	u32 height;
	u32 bayer;
	u32 reserved0;
	u32 day_night;		/* only the first byte is taken back */
	u32 reserved3;
	u32 reserved5[5];
};

/* the values for the sensor's exposure registers */
struct tisp_sensor_regs {
	u8 vi;			/* the sensor that they are for */
	u16 again;
	u16 dgain;
	u16 reserved0[5];
	u16 again_short;
	u16 integration_time;
	u16 integration_time_short;
	u16 reserved1[3];
};

/* The sensor's limits and functions as AE uses them. */
struct tisp_sensor_ctrl {
	u16 reserved0;
	u16 hts;
	u16 vts;
	u16 reserved1[13];
	u32 max_again;
	u32 max_dgain;
	u32 min_integration_time;
	u32 max_integration_time;
	u32 max_integration_time_long;
	u32 integration_time_limit;
	u16 reserved3;
	u8 integration_time_apply_delay;
	u8 again_apply_delay;
	u8 dgain_apply_delay;
	u8 reserved4[19];
	u32 min_integration_time_short;
	u32 max_integration_time_short;
	u32 max_again_short;
	u32 reserved5[2];
	/* find the register value next to a gain (log2, .16) or time, and return what it really gives */
	u32 (*alloc_again)(u32 gain, struct tisp_sensor_regs *regs);
	u32 (*alloc_again_short)(u32 gain, struct tisp_sensor_regs *regs);
	u32 (*alloc_dgain)(u32 gain, struct tisp_sensor_regs *regs);
	u32 (*alloc_integration_time)(u32 lines, struct tisp_sensor_regs *regs);
	u32 (*alloc_integration_time_short)(u32 lines, struct tisp_sensor_regs *regs);
	/* write a register value */
	void (*set_integration_time)(u8 vi, u16 value);
	void (*set_integration_time_short)(u16 value, const u8 *arg);	/* arg[10]: the sensor */
	u32 reserved7[2];
	void (*set_again)(u8 vi, u32 value);
	void (*set_again_short)(u32 value, const struct tisp_sensor_regs *regs);
	void (*set_dgain)(u32 value, const struct tisp_sensor_regs *regs);
	u32 reserved8[4];
	int (*set_fps)(int fps, struct tisp_sensor_ctrl *ctrl);
	u32 reserved6[3];
};

/* a buffer the hardware writes statistics to */
struct tisp_stat_buf {
	u32 count;
	void *vaddr;
	u32 paddr;
};

/* an output channel: the picture is cropped, scaled, then cropped again */
struct tisp_channel_attr {
	u32 scaler_enable;
	u32 scaler_width;
	u32 scaler_height;
	u32 crop_enable;
	u32 crop_x;
	u32 crop_y;
	u32 crop_width;
	u32 crop_height;
	u32 fcrop_enable;	/* the crop before the scaler */
	u32 fcrop_x;
	u32 fcrop_y;
	u32 fcrop_width;
	u32 fcrop_height;
};

struct tisp_ae_ctrls {
	u32 manual;			/* all of the first four settings are the user's */
	u32 again;
	u32 dgain;
	u32 integration_time;
	u32 isp_dgain;
	u32 max_again;
	u32 max_dgain;
	u32 max_integration_time;
	u32 max_isp_dgain;
	u32 ev;
	u32 tgain_db;
	u32 again_db;
	u32 reserved0;
	u32 integration_time_manual;	/* only this one is */
	u32 again_manual;
	u32 isp_dgain_manual;
	u32 integration_time_short_manual;
	u32 again_short_manual;
	u32 again_short;
	u32 integration_time_short;
	u32 max_again_short;
	u32 max_integration_time_short;
	u32 max_dgain_short;
	u32 max_isp_dgain_short;
	u32 freeze;			/* as "manual", for the short exposure */
	u32 dgain_short;
	u32 isp_dgain_short_manual;
	u32 isp_dgain_short;
	u32 min_again;
	u32 min_dgain;
	u32 min_integration_time;
	u32 min_isp_dgain;
	u32 min_again_short;
	u32 min_integration_time_short;
	u32 min_dgain_short;
	u32 min_isp_dgain_short;
	u32 dgain_manual;
	u32 dgain_short_manual;
	u32 reserved1[3];
};

struct tisp_ae_statis {
	u32 hist[256];
	u32 hist_5bin[5];
	u8 hist_nodes[4];
	u8 zone_hor;
	u8 zone_ver;
};

struct tisp_wb_attr {
	u32 mode;
	u32 rgain;
	u32 bgain;
	u32 stat[4];
};

struct tisp_line_rate {
	char name[16];		/* of the sensor */
	u32 fps;
	u32 total_height;
	u32 lines;		/* per second; 0: not known */
};

struct tisp_fcrop {
	u8 enable;
	u32 top;
	u32 left;
	u32 width;
	u32 height;
};

#define TISP_CHANNEL_NUM	3

/* one rectangle of a channel to be covered with a colour, as the user has it */
struct tisp_mask_block {
	u8 channel;
	u8 index;
	u8 enable;
	u16 top;
	u16 left;
	u16 width;
	u16 height;
	u32 reserved;
	u8 colour[3];		/* Y, U, V */
};

/* pictures over all channels: what they have in common, and one */
struct tisp_osd_attr {
	u32 format;
	u32 order;		/* of the colours */
	u32 pixel_alpha_disable;
};

struct tisp_osd_block {
	u8 index;
	u8 enable;
	u16 left;
	u16 top;
	u16 width;
	u16 height;
	u32 paddr;
	u16 stride;
};

/* a line or frame over all channels */
enum tisp_draw_type {
	TISP_DRAW_FRAME		= 0,
	TISP_DRAW_CORNERS	= 1,
	TISP_DRAW_LINE		= 2,
};

struct tisp_draw_block {
	u8 index;
	u32 type;
	u32 reserved;
	u8 enable;
	u16 left;		/* or one end of the line and ... */
	u16 top;
	u16 width;		/* ... the other */
	u16 height;
	u8 colour[3];
	u8 alpha;
	u8 line_width;
	u16 corner;		/* length of the corners' lines */
};

struct tisp_frame_drop {
	int enable;
	u8 lsize;
	u32 fmark;
};

/*
 * Events: tisp_event_push() queues one from any context, the firmware thread
 * calls the function set for its id with the four arguments.
 */
enum tisp_event_id {
	TISP_EVENT_EXIT		= 0,
	TISP_EVENT_AE		= 1,
	TISP_EVENT_ADR		= 2,
	TISP_EVENT_DEFOG	= 3,
	TISP_EVENT_TGAIN	= 4,
	TISP_EVENT_AGAIN	= 5,
	TISP_EVENT_EV		= 6,
	TISP_EVENT_AE_IR	= 7,
	TISP_EVENT_CT		= 11,
	TISP_EVENT_AWB		= 12,
	TISP_EVENT_NUM		= 18,
};

struct tisp_event {
	struct list_head list;
	u32 id;
	u8 vi;			/* set by tisp_event_push() */
	u64 arg[4];
};

typedef int (*tisp_event_cb)(u8 vi, u64 arg0, u64 arg1, u64 arg2, u64 arg3);

/*
 * There is a queue and a table of functions per sensor, but all events go to the
 * first queue, which the thread serves, and to the functions set for sensor 0.
 */
int tisp_event_init(int vi);
int tisp_event_exit(int vi);
int tisp_event_process(int vi);
bool tisp_event_ready(int vi);
int tisp_event_push(u8 vi, struct tisp_event *event);
int tisp_event_set_cb(int vi, int id, void *cb);

extern struct tisp_sensor_info sensor_info[TISP_SENSORS];	/* with the changes since tisp_init() */
extern struct tisp_par_info tisp_par_info;
extern struct tisp_common_par st_tisp_com_par;
extern struct tisp_sensor_ctrl sensor_ctrl[TISP_SENSORS];
extern u32 st_top_cfg[TISP_SENSORS][TOP_NUM];
extern int isp_memopt;		/* save memory: no temporal noise reduction buffers */
extern int flicker_hz;
extern int direct_mode;			/* the encoder reads channel 0 while it is written */
extern int cust_mode;
extern int day_night[TISP_SENSORS];
extern int deir_en[TISP_SENSORS];	/* an RGB-IR sensor */
extern int global_wdr_en[TISP_SENSORS];
extern struct tisp_ae_ctrls tisp_ae_ctrls[TISP_SENSORS];

/* the parameters in use: the day's set after tisp_init() */
extern struct tisp_tuning *tparamsP[TISP_SENSORS];
/* the sets read from the tuning files */
extern struct tisp_tuning *tparams_day[TISP_SENSORS];
extern struct tisp_tuning *tparams_night[TISP_SENSORS];

int system_reg_write(unsigned int reg, unsigned int value);
unsigned int system_reg_read(unsigned int reg);
int system_irq_func_set(int dev, int irq, void *func);

int tisp_init(int vi, struct tisp_sensor_info *sensor);
int tisp_deinit(int vi);
bool tisp_is_started(int vi);
void tisp_deinit_free(void);
int tisp_fw_process(void);
void tisp_process_init(void);
void tisp_process_deinit(int vi);
void tisp_activate_all(void);
void tisp_slake_all(void);
int tisp_function_clear(void);
void tiziano_reserve_reg_write(void);
void tisp_ipc_triger(void);
/* all registers for the next picture, which is sensor vi's; from the interrupt */
void tisp_rcfg_cfg_trig(u8 vi);
void tisp_rcfg_init(void);
void tisp_rcfg_deinit(void);
/* tiziano-sensor.c */
void sensor_init(struct tisp_sensor_ctrl *ctrl);

int tisp_top_init(int vi);
void tisp_top_dn_params_refresh(u8 vi);
int tisp_top_par_reg_cfg(u8 vi);
int tisp_top_par_array_get(u8 vi, void *buf, int *size);
int tisp_top_par_array_set(u8 vi, void *buf);
int tisp_ipc_frame_done_interrupt_static(int vi);
int tiziano_load_parameters(int vi);
/* the sensor driver changed the sensor's limits, for example with the frame rate */
void tisp_sync_sensor_attr(u8 vi, const struct tisp_sensor_info *sensor);

int tisp_channel_main_stop(u8 vi, int channel);	/* channel 0 to 2 */

/* the tuning tool's interface, /dev/tisp */
int tisp_code_create_tuning_node(void);
void tisp_code_destroy_tuning_node(void);
int tisp_enable_tuning(void);
void tisp_disable_tuning(void);
void *tisp_get_tuning(void);
int tisp_comn_param_array_get(u8 vi, void *buf, int *size);
int tisp_comn_param_array_set(int vi, void *buf);

/*
 * Implemented by the modules: copy all their parameter arrays, one after the
 * other in the order of the ids, to a buffer (and tell the size), or from one.
 */
typedef int (*tisp_array_get)(u8 vi, void *buf, int *size);
typedef int (*tisp_array_set)(u8 vi, void *buf);
#define TISP_ARRAY_FUNCS(name) \
	int tisp_##name##_param_array_get(u8 vi, void *buf, int *size); \
	int tisp_##name##_param_array_set(u8 vi, void *buf)
TISP_ARRAY_FUNCS(ae);
TISP_ARRAY_FUNCS(awb);
TISP_ARRAY_FUNCS(gamma);
TISP_ARRAY_FUNCS(gib);
/* sent in parts: "part" tells which one it is */
int tisp_lsc_param_array_get(u8 vi, void *buf, int *size);
int tisp_lsc_param_array_set(u8 vi, void *buf, u16 part);
TISP_ARRAY_FUNCS(dmsc);
TISP_ARRAY_FUNCS(ccm);
TISP_ARRAY_FUNCS(sharpen);
TISP_ARRAY_FUNCS(dpc);
TISP_ARRAY_FUNCS(sdns);
TISP_ARRAY_FUNCS(mdns);
TISP_ARRAY_FUNCS(clm);
TISP_ARRAY_FUNCS(defog);
TISP_ARRAY_FUNCS(adr);
TISP_ARRAY_FUNCS(hldc);
TISP_ARRAY_FUNCS(af);
TISP_ARRAY_FUNCS(bcsh);
TISP_ARRAY_FUNCS(ydns);
TISP_ARRAY_FUNCS(msca);
TISP_ARRAY_FUNCS(csccr);

#endif /* __TIZIANO_CORE_H__ */
