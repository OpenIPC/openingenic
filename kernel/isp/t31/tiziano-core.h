/*
 * The T31 ISP firmware's core: the types, the state and the services that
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
#define ISP_RESET		0x0020
#define ISP_STOP_REQ		0x0024
#define ISP_STOP_ACK		0x0028
#define ISP_IRQ_MASK		0x0030
#define ISP_START		0x0800
#define ISP_RUN_MODE		0x0804

#define ISP_MSCA_CH_EN		0x9804
#define ISP_MSCA_CH_STAT	0x9808
#define ISP_MSCA_DMAOUT_ARB	0x9818
#define ISP_MSCA_FCROP_POS	0x9860
#define ISP_MSCA_FCROP_SIZE	0x9864

/* registers of one output channel, 0 to 2 */
#define ISP_CH(ch, reg)		(((ch) + 0x98) * 0x100 + (reg))
#define ISP_CH_RSZ_OSIZE	0x100
#define ISP_CH_RSZ_STEP		0x104
#define ISP_CH_CROP_POS		0x128
#define ISP_CH_CROP_SIZE	0x12c
#define ISP_CH_FRAME_MASK_LEN	0x130
#define ISP_CH_FRAME_MASK	0x134
#define ISP_CH_MASK		0x138	/* four masks of three registers */
#define ISP_CH_MASK_YVU		0x168
#define ISP_CH_DMAOUT_Y_STRIDE	0x180
#define ISP_CH_DMAOUT_UV_STRIDE	0x198
#define ISP_CH_FIFO_CLEAR	0x19c	/* four registers */
#define ISP_CH_RSZ_COEF		0x1c0	/* four registers */

/* bits of ISP_TOP_BYPASS, a set bit turns the block off */
#define TOP_BYPASS_WDR		(1 << 3)
#define TOP_BYPASS_LSC		(1 << 6)
#define TOP_BYPASS_ADR		(1 << 7)
#define TOP_BYPASS_CCM		(1 << 9)
#define TOP_BYPASS_DEFOG	(1 << 11)
#define TOP_BYPASS_BCSH		(1 << 16)

/* bits of msca_ch_en */
#define MSCA_CH_ON(ch)		(1 << (ch))
#define MSCA_CH_MASK_ON(ch)	(1 << ((ch) + 3))
#define MSCA_CH_COEF(ch)	(1 << ((ch) + 8) | 1 << ((ch) + 11))
#define MSCA_UPDATE		0xf0000
/* bits of msca_dmaout_arb */
#define MSCA_FLIP		0x70
#define MSCA_MIRROR		0x380

/* The sensor as tisp_init() and tiziano_sync_sensor_attr() get it. */
struct tisp_sensor_info {
	u32 width;
	u32 height;
	u32 bayer;
	char name[16];
	u32 max_again;		/* log2, .16; in sensor_info linear, .10 */
	u32 max_dgain;
	u32 again;
	u32 dgain;
	u32 fps;		/* numerator << 16 | denominator */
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
	u16 reserved;
	u32 integration_time_short;
	u32 max_again_short;
	u32 again_short;
	u32 wdr_en;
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
	/* the crop before the scalers, common to all channels: channel 0's counts */
	u32 fcrop_enable;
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
};

struct tisp_ae_statis {
	u32 hist[256];
	u32 hist_5bin[5];
	u32 hist_nodes[4];
	u32 zone_hor;
	u32 zone_ver;
};

struct tisp_wb_attr {
	u32 mode;
	u32 rgain;
	u32 bgain;
	u32 stat[4];
};

struct tisp_fcrop {
	u8 enable;
	u32 top;
	u32 left;
	u32 width;
	u32 height;
};

/* one rectangle of a channel to be covered with a colour */
struct tisp_mask {
	u8 enable;
	u16 top;
	u16 left;
	u16 width;
	u16 height;
	u8 colour[3];
};

#define TISP_CHANNEL_NUM	3
#define TISP_MASK_NUM		4

struct tisp_mask_attr {
	struct tisp_mask mask[TISP_CHANNEL_NUM][TISP_MASK_NUM];
	u32 reserved;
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
	TISP_EVENT_EV		= 7,
	TISP_EVENT_AE_IR	= 8,
	TISP_EVENT_CT		= 9,
	TISP_EVENT_NUM		= 12,
};

struct tisp_event {
	struct list_head list;
	u32 id;
	u32 reserved;
	u64 arg[4];
};

typedef int (*tisp_event_cb)(u64 arg0, u64 arg1, u64 arg2, u64 arg3);

int tisp_event_init(void);
int tisp_event_exit(void);
int tisp_event_process(void);
int tisp_event_push(struct tisp_event *event);
int tisp_event_set_cb(int id, void *cb);

extern struct tisp_sensor_info sensor_info;
extern struct tisp_sensor_ctrl sensor_ctrl;
extern struct tisp_info tispinfo;
extern struct tisp_channel_attr ds0_attr, ds1_attr, ds2_attr;
extern unsigned int msca_ch_en;		/* ISP_MSCA_CH_EN, all ones before the first use */
extern unsigned int msca_dmaout_arb;	/* ISP_MSCA_DMAOUT_ARB, likewise */
extern int isp_memopt;		/* save memory: no temporal noise reduction buffers */
extern int flicker_hz;
extern int hvflip_last;
extern int cust_mode;
extern int day_night;			/* 0 day, 1 night; 2 and 3 the same in custom mode */
extern int deir_en;			/* an RGB-IR sensor */
extern struct tisp_ae_ctrls tisp_ae_ctrls;

/* a tuning tool waits on dumpQueue for tispPollValue; day/night changes report here */
struct tisp_poll_value {
	u8 ready;
	u8 reserved;
	u8 mode;
	u8 reserved1;
};
extern struct tisp_poll_value tispPollValue;
extern wait_queue_head_t dumpQueue;

int system_reg_write(unsigned int reg, unsigned int value);
unsigned int system_reg_read(unsigned int reg);
int system_irq_func_set(int irq, void *func);
int system_yvu_or_yuv(int yvu, unsigned int reg, unsigned int value);

int tisp_init(struct tisp_sensor_info *sensor, char *path);
int tisp_deinit(void);
void tisp_deinit_free(void);
extern struct mutex tisp_mem_lock;
int tisp_day_or_night_set(int mode);
int tisp_fw_process(void);
u32 tisp_top_bypass(u32 value);
int tiziano_load_parameters(char *path);
int tiziano_sync_sensor_attr(struct tisp_sensor_info *sensor);
int tisp_channel_start(int channel);
int tisp_channel_stop(int channel);
int tisp_channel_fifo_clear(int channel);
int tisp_channel_attr_set(int channel, struct tisp_channel_attr *attr);
u32 ispcore_clk_rate(void);
bool tisp_fcrop_fits(u32 fcrop_width, u32 fcrop_height, int channel, u32 width, u32 height);
bool tisp_channel_fits_fcrop(int channel, const struct tisp_channel_attr *attr);
bool tisp_channel_may_start(int channel);
extern struct mutex tisp_fcrop_mlock;

/* the tuning tool's interface */
typedef void (*tisp_net_event)(void *msg, int len);
int tisp_netlink_init(void);
void tisp_netlink_exit(void);
int tisp_netlink_event_set_cb(void *cb);
int netlink_send_msg(void *msg, u16 len);
int tisp_param_operate_init(void);
int tisp_param_operate_deinit(void);

/* implemented by the modules: copy one parameter array out or in, and tell its size */
typedef int (*tisp_array_get)(int id, void *buf, int *size);
typedef int (*tisp_array_set)(int id, void *buf, int *size);
#define TISP_ARRAY_FUNCS(name) \
	int tisp_##name##_param_array_get(int id, void *buf, int *size); \
	int tisp_##name##_param_array_set(int id, void *buf, int *size)
TISP_ARRAY_FUNCS(ae);
TISP_ARRAY_FUNCS(awb);
TISP_ARRAY_FUNCS(gamma);
TISP_ARRAY_FUNCS(gib);
TISP_ARRAY_FUNCS(lsc);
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
TISP_ARRAY_FUNCS(gb);
TISP_ARRAY_FUNCS(wdr);
TISP_ARRAY_FUNCS(rdns);

/* the settings, tiziano-api.c */
int tisp_day_or_night_s_ctrl(int mode);
int tisp_day_or_night_g_ctrl(void);
int tisp_cust_mode_s_ctrl(int enable);
int tisp_cust_mode_g_ctrl(void);
int tisp_mirror_enable(int enable);
int tisp_flip_enable(int enable);
int tisp_hv_flip_enable(int mode);
void tisp_hv_flip_get(u8 *mode);
int tisp_set_fps(int fps);
void tisp_set_brightness(u8 value);
void tisp_set_contrast(u8 value);
void tisp_set_saturation(u8 value);
void tisp_set_sharpness(u8 value);
int tisp_get_brightness(void);
int tisp_get_contrast(void);
int tisp_get_saturation(void);
int tisp_get_sharpness(void);
int tisp_top_sel(void);
u32 tisp_top_read(void);
int tisp_s_Hilightdepress(u32 strength);
int tisp_g_Hilightdepress(u32 *strength);
int tisp_g_wb_attr(struct tisp_wb_attr *attr);
int tisp_s_wb_attr(struct tisp_wb_attr attr);
int tisp_g_ae_hist(struct tisp_ae_statis *hist);
int tisp_s_ae_hist(struct tisp_ae_statis hist);
int tisp_s_wdr_en(int enable);
int tisp_g_wdr_en(u32 *enable);
int tisp_s_fcrop_control(struct tisp_fcrop crop);
void tisp_g_fcrop_control(struct tisp_fcrop *crop);
int tisp_g_module_control(u32 *control);
int tisp_g_ae_min(u32 *min);
int tisp_g_ev_attr(void *attr);
int tisp_g_wb_ct(u32 *ct);
int tisp_g_awb_start(u32 *gain);
int tisp_get_antiflicker_step(u32 *step, u32 *num);

int tisp_ae_manual_set(struct tisp_ae_ctrls ctrls);
int tisp_ae_min_max_set(struct tisp_ae_ctrls ctrls);

#endif /* __TIZIANO_CORE_H__ */
