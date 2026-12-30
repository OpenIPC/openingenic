/*
 * The T21 ISP firmware's core: the types, the state and the services that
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

#include "tiziano-tparams.h"

/* registers */
#define ISP_FRAME_SIZE		0x0004
#define ISP_BAYER		0x0008
#define ISP_TOP_BYPASS		0x000c
#define ISP_TOP_CTL		0x0010
#define ISP_IR_CTL		0x001c
#define ISP_START		0x0100
#define ISP_RUN_MODE		0x0104

#define ISP_CSC_CTL		0x1700
#define ISP_CSC_IN_OFFSET	0x1704	/* taken from R, G and B, 8 bits each */
#define ISP_CSC_COEF		0x1710
#define ISP_CSC_OUT_OFFSET	0x1720	/* added to Y (low byte) and to U and V */
#define ISP_CSC_CLIP		0x1730

#define ISP_MSCA_CH_EN		0x2304
#define ISP_MSCA_CH_STAT	0x2308
#define ISP_MSCA_DMAOUT_ARB	0x2318

/* registers of one output channel, 0 to 2 */
#define ISP_CH(ch, reg)		(((ch) + 0x23) * 0x100 + (reg))
#define ISP_CH_RSZ_OSIZE	0x100
#define ISP_CH_RSZ_STEP		0x104
#define ISP_CH_CROP_POS		0x128
#define ISP_CH_CROP_SIZE	0x12c
#define ISP_CH_DMAOUT_Y_STRIDE	0x180
#define ISP_CH_DMAOUT_UV_STRIDE	0x198

/* bits of ISP_TOP_CTL */
#define TOP_CTL_AE		(1 << 26)
#define TOP_CTL_RGBIR		(1 << 28)

/* bits of msca_ch_en */
#define MSCA_CH_ON(ch)		(1 << (ch))
#define MSCA_CH_ALL		0x7
/* bits of msca_dmaout_arb */
#define MSCA_ARB_CH(ch)		(2 << (ch))
#define MSCA_FLIP		0x70
#define MSCA_MIRROR		0x380

/* The sensor as tisp_init() gets it. */
struct tisp_sensor_info {
	u32 width;
	u32 height;
	u32 bayer;
	char name[16];
	u32 max_again;		/* log2, .16 */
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
	u16 reserved;
};

/* the values for the sensor's exposure registers */
struct tisp_sensor_regs {
	u16 again;
	u16 dgain;
	u16 reserved[14];
};

/* The sensor's limits and functions as AE uses them. */
struct tisp_sensor_ctrl {
	u8 mode;
	u16 hts;
	u16 vts;
	u16 width;
	u16 height;
	u16 reserved0[7];
	u32 max_again;
	u32 max_dgain;
	u32 min_integration_time;
	u32 max_integration_time;
	u32 max_integration_time_long;
	u32 integration_time_limit;
	u16 reserved1;
	u8 integration_time_apply_delay;
	u8 again_apply_delay;
	u8 dgain_apply_delay;
	u8 reserved2[19];
	void (*hw_reset_disable)(void);
	void (*hw_reset_enable)(void);
	/* find the register value next to a gain (log2, .16), and return what it really gives */
	u32 (*alloc_again)(u32 gain, struct tisp_sensor_regs *regs);
	u32 (*alloc_dgain)(u32 gain, struct tisp_sensor_regs *regs);
	/* bring a time into the sensor's limits */
	void (*alloc_integration_time)(u16 *lines);
	/* write a register value */
	void (*set_integration_time)(u16 value, void *arg);
	void (*start_changes)(void *arg);
	void (*end_changes)(void *arg);
	void (*set_again)(u16 value, void *arg);
	void (*set_dgain)(u16 value, void *arg);
	u16 (*get_normal_fps)(void);
	int (*read_black_pedestal)(void);
	void (*set_mode)(int mode, struct tisp_sensor_ctrl *ctrl);
	void (*set_wdr_mode)(int mode);
	int (*fps_control)(int fps, struct tisp_sensor_ctrl *ctrl);
	u16 (*get_id)(void);
	void (*disable_isp)(void);
	int (*get_lines_per_second)(void);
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
	struct tisp_stat_buf ae, ae_hist;
	struct tisp_stat_buf awb;
	struct tisp_stat_buf adr;
	struct tisp_stat_buf defog;
	struct tisp_stat_buf af;
};

/* an output channel: the picture is scaled, then cropped */
struct tisp_channel_attr {
	u32 scaler_enable;
	u32 scaler_width;
	u32 scaler_height;
	u32 crop_enable;
	u32 crop_x;
	u32 crop_y;
	u32 crop_width;
	u32 crop_height;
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

/*
 * Events: tisp_event_push() queues one from any context, the firmware thread
 * calls the function set for its id with the four arguments.
 */
enum tisp_event_id {
	TISP_EVENT_EXIT		= 0,
	TISP_EVENT_AE		= 1,
	TISP_EVENT_ADR		= 2,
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

typedef int (*tisp_event_cb)(u64 arg0, u64 arg1, u64 arg2, u64 arg3);

int tisp_event_init(void);
int tisp_event_exit(void);
int tisp_event_process(void);
int tisp_event_push(struct tisp_event *event);
int tisp_event_set_cb(int id, void *cb);

extern struct tisp_sensor_info sensor_info;
extern struct tisp_sensor_ctrl sensor_ctrl;
extern struct tisp_info tispinfo;
extern int flicker_hz;
extern int day_night;			/* 0 day, 1 night */
extern u32 topreg_val;		/* ISP_TOP_CTL */
extern int deir_en;			/* an RGB-IR sensor */
extern struct tisp_ae_ctrls tisp_ae_ctrls;

/* the user's picture settings, 128 is neutral, and the parameters that they scale */
struct tisp_custom_eff {
	u8 brightness;
	u8 sharpness;
	u8 contrast;
	u8 saturation;
	struct {
		u32 at_list[10];
		u32 ev_list[10];
	} ae[2];			/* day and night, as the next */
	u32 ccm_sat_list[9];		/* the day's */
	struct {
		u32 sp_d_w_stren[9];
		u32 sp_d_b_stren[9];
		u32 sp_ud_w_stren[9];
		u32 sp_ud_b_stren[9];
	} dmsc[2];
};
extern struct tisp_custom_eff custom_eff;

/* the same for the strength of the temporal noise reduction */
struct tisp_mdns_ratio {
	u32 y_sad_thres[9];
	u32 y_sta_thres[9];
	u32 y_pbt_thres[9];
	u32 y_ref_wei_max[9];
	u32 y_ref_wei_min[9];
};
extern struct tisp_mdns_ratio mdns_ratio[2];

int system_reg_write(unsigned int reg, unsigned int value);
unsigned int system_reg_read(unsigned int reg);
int system_irq_func_set(int irq, void *func);

int tisp_init(struct tisp_sensor_info *sensor);
int tisp_deinit(void);
int tisp_fw_process(void);
u32 tisp_top_bypass(u32 value);
int tiziano_load_parameters(void);
int tisp_channel_start(int channel);
int tisp_channel_stop(int channel);
/* stop all channels, and start those again */
int tisp_channel_stop_save(void);
int tisp_channel_start_restore(void);
int tisp_channel_attr_set(int channel, const struct tisp_channel_attr *attr);
int tisp_channel_attr_set_crop_scaler(int channel, const struct tisp_channel_attr *attr);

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

/* the settings, tiziano-api.c */
int tisp_day_or_night_s_ctrl(int mode);
int tisp_day_or_night_g_ctrl(void);
void tisp_mirror_enable(int enable);
void tisp_flip_enable(int enable);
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
void tisp_g_module_control(u32 *control);
int tisp_g_ae_min(u32 *min);
int tisp_g_ev_attr(void *attr);

int tisp_ae_manual_set(struct tisp_ae_ctrls ctrls);

#endif /* __TIZIANO_CORE_H__ */
