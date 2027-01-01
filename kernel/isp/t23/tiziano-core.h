/*
 * The T23 ISP firmware's core: the types, the state and the services that
 * the other tiziano-*.c files and the ISP device driver share.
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

/* bits of ISP_TOP_BYPASS, a set bit turns the block off */
#define TOP_BYPASS_LSC		(1 << 6)
#define TOP_BYPASS_ADR		(1 << 7)
#define TOP_BYPASS_CCM		(1 << 9)
#define TOP_BYPASS_DEFOG	(1 << 11)
#define TOP_BYPASS_CLM		(1 << 13)
#define TOP_BYPASS_BCSH		(1 << 16)

#define TISP_DEV_NUM	3	/* the interface knows several sensors, the hardware has one */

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
	u32 max_again_short;
	u32 again_short;
	u32 reserved2[4];
	u32 reserved3;
	u32 day_night;		/* 0 day, 1 night: the parameters in use */
	u32 dev;
	u32 reserved4[6];
};

/* The sensors. */
struct tisp_par_info {
	struct tisp_sensor_info sensor[TISP_DEV_NUM];
	u32 reserved[6];	/* reserved4 of the one that streams */
};

/* what the tuning tool wants to know first */
struct tisp_common_par {
	char path[64];		/* the tuning file */
	char sensor[16];
	char soc[16];
	u8 reserved4[64];
	u8 reserved0;
	u8 reserved1;
	u8 day_night;
	u8 reserved2[13];
	u32 width;
	u32 height;
	u32 bayer;
	u32 reserved3;
	u32 reserved5[5];
};

/* the values for the sensor's exposure registers */
struct tisp_sensor_regs {
	u16 again;
	u16 dgain;
	u16 reserved0[5];
	u16 again_short;
	u16 integration_time;
	u16 integration_time_short;
	u16 reserved1[4];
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
	void (*set_integration_time)(u16 value, void *arg);
	void (*set_integration_time_short)(u16 value, void *arg);
	u32 reserved7[2];
	void (*set_again)(u16 value, void *arg);
	void (*set_again_short)(u16 value, void *arg);
	void (*set_dgain)(u16 value, void *arg);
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

struct tisp_info {
	u32 width;
	u32 height;
	struct tisp_stat_buf ae0, ae0_hist;
	struct tisp_stat_buf ae1, ae1_hist;
	struct tisp_stat_buf awb;
	struct tisp_stat_buf adr;
	struct tisp_stat_buf defog;
	struct tisp_stat_buf af;
	struct tisp_stat_buf wdr;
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
	TISP_EVENT_TGAIN	= 4,
	TISP_EVENT_AGAIN	= 5,
	TISP_EVENT_EV		= 6,
	TISP_EVENT_AE_IR	= 7,
	TISP_EVENT_CT		= 8,
	TISP_EVENT_AWB		= 9,
	TISP_EVENT_NUM		= 10,
};

struct tisp_event {
	struct list_head list;
	u32 id;
	u32 reserved;
	u64 arg[4];
};

typedef int (*tisp_event_cb)(int dev, u64 arg0, u64 arg1, u64 arg2, u64 arg3);

/* there is a queue per device; the thread serves device 0's */
int tisp_event_init(int dev);
int tisp_event_exit(int dev);
int tisp_event_process(int dev);
bool tisp_event_ready(int dev);
int tisp_event_push(int dev, struct tisp_event *event);
int tisp_event_set_cb(int dev, int id, void *cb);

extern struct tisp_sensor_info sensor_info;	/* device 0's, with the changes since */
extern struct tisp_par_info tisp_par_info;
extern struct tisp_common_par st_tisp_com_par;
extern struct tisp_sensor_ctrl sensor_ctrl;
extern struct tisp_info tispinfo;
extern int isp_memopt;		/* save memory: no temporal noise reduction buffers */
extern int flicker_hz;
extern int direct_mode;			/* the encoder reads channel 0 while it is written */
extern int cust_mode;
extern int day_night[2];		/* what the custom mode goes back to: 0 day, 1 night */
extern int deir_en[2];			/* an RGB-IR sensor */
extern int global_wdr_en[2];
extern struct tisp_ae_ctrls tisp_ae_ctrls;

/* the parameters in use, per device: the day's set after tisp_init() */
extern struct tisp_tuning *tparamsP[2];
/* the sets read from the tuning files */
extern struct tisp_tuning *tparams_day;
extern struct tisp_tuning *tparams_night;
extern struct tisp_tuning *tparams_cust;

int system_reg_write(unsigned int reg, unsigned int value);
unsigned int system_reg_read(unsigned int reg);
int system_irq_func_set(int dev, int irq, void *func);

int tisp_init(int dev, struct tisp_sensor_info *sensor);
int tisp_deinit(int dev);
bool tisp_is_started(void);
void tisp_deinit_free(void);
int tisp_fw_process(void);
void tisp_process_init(void);
void tisp_process_deinit(int dev);
void tisp_activate_all(void);
void tisp_slake_all(void);
int tisp_function_clear(void);
void tiziano_reserve_reg_write(void);
void tisp_ipc_triger(const struct tisp_sensor_info *sensor);
/* tiziano-sensor.c */
void sensor_init(struct tisp_sensor_ctrl *ctrl);

int tisp_stream_on(const struct tisp_sensor_info *sensor);
void tisp_top_init(int dev);
int tisp_ipc_frame_done_interrupt_static(int dev);
int tiziano_load_parameters(int dev);
int tiziano_sync_sensor_attr(const struct tisp_sensor_info *sensor);

/* a request to load another tuning file */
struct tisp_bin_switch {
	u32 enable;
	char path[64];
};
int tisp_core_switch_bin(struct tisp_bin_switch *bin);
int tisp_switch_bin(struct tisp_bin_switch *bin);

int tisp_channel_start(int channel);
int tisp_channel_main_stop(int channel);
int tisp_channel_main_fifo_clear(int channel);
int tisp_channel_main_attr_set(int channel, const struct tisp_channel_attr *attr);

/* the tuning tool's interface, /dev/tisp */
int tisp_code_create_tuning_node(void);
void tisp_code_destroy_tuning_node(void);
int tisp_enable_tuning(void);
void tisp_disable_tuning(void);
void *tisp_get_tuning(void);
int tisp_top_param_array_get(void *buf, int *size);
int tisp_top_param_array_set(int dev, void *buf);
int tisp_comn_param_array_get(void *buf, int *size);
int tisp_comn_param_array_set(int dev, void *buf);

/*
 * Implemented by the modules: copy all their parameter arrays, one after the
 * other in the order of the ids, to a buffer (and tell the size), or from one.
 */
typedef int (*tisp_array_get)(int dev, void *buf, int *size);
typedef int (*tisp_array_set)(int dev, void *buf);
#define TISP_ARRAY_FUNCS(name) \
	int tisp_##name##_param_array_get(int dev, void *buf, int *size); \
	int tisp_##name##_param_array_set(int dev, void *buf)
TISP_ARRAY_FUNCS(ae);
TISP_ARRAY_FUNCS(awb);
TISP_ARRAY_FUNCS(gamma);
TISP_ARRAY_FUNCS(gib);
/* sent in parts: "part" tells which one it is */
int tisp_lsc_param_array_get(int dev, void *buf, int *size);
int tisp_lsc_param_array_set(int dev, void *buf, int part);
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

/* the settings, tiziano-api.c */
int tisp_day_or_night_s_ctrl(int dev, int mode);
int tisp_day_or_night_g_ctrl(int dev);
int tisp_cust_mode_s_ctrl(int dev, int enable);
int tisp_cust_mode_g_ctrl(int dev);
void tisp_mirror_enable(int dev, int enable);
void tisp_flip_enable(int dev, int enable);
void tisp_hv_flip_enable(int dev, int mode);
void tisp_hv_flip_get(int dev, u8 *mode);
int tisp_set_fps(int dev, int fps);
void tisp_set_brightness(int dev, u8 value);
void tisp_set_contrast(int dev, u8 value);
void tisp_set_saturation(int dev, u8 value);
void tisp_set_sharpness(int dev, u8 value);
int tisp_get_brightness(int dev);
int tisp_get_contrast(int dev);
int tisp_get_saturation(int dev);
int tisp_get_sharpness(int dev);
int tisp_top_sel(void);
u32 tisp_top_read(void);
int tisp_s_Hilightdepress(int dev, u32 strength);
int tisp_g_Hilightdepress(int dev, u32 *strength);
int tisp_g_wb_attr(int dev, struct tisp_wb_attr *attr);
int tisp_s_wb_attr(int dev, struct tisp_wb_attr attr);
int tisp_g_ae_hist(int dev, struct tisp_ae_statis *hist);
int tisp_s_ae_hist(int dev, struct tisp_ae_statis hist);
int tisp_s_wdr_en(int dev, int enable);
int tisp_g_wdr_en(int dev, u32 *enable);
bool tisp_fcrop_is_inside(u32 left, u32 top, u32 width, u32 height);
bool tisp_fcrop_fits(int channel, u32 fcrop_width, u32 fcrop_height, u32 width, u32 height);
bool tisp_channel_may_start(int channel);
extern struct mutex tisp_fcrop_mlock;
extern struct tisp_line_rate line_rate;
u32 ispcore_clk_rate(void);
int tisp_s_fcrop_control(int dev, struct tisp_fcrop crop);
void tisp_g_fcrop_control(int dev, struct tisp_fcrop *crop);
void tisp_s_module_control(int dev, u32 control);
void tisp_g_module_control(int dev, u32 *control);
int tisp_g_ae_min(int dev, u32 *min);
int tisp_g_ev_attr(int dev, void *attr);
int tisp_g_wb_ct(int dev, u32 *ct);
int tisp_g_awb_start(int dev, u32 *gain);
int tisp_get_antiflicker_step(int dev, u32 *step, u32 *num);

int tisp_ae_manual_set(int dev, struct tisp_ae_ctrls ctrls);
int tisp_ae_min_max_set(int dev, struct tisp_ae_ctrls ctrls);

#endif /* __TIZIANO_CORE_H__ */
