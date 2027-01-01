/*
 * The T41 ISP firmware's core: the types, the state and the services that
 * the other tiziano-*.c files and the ISP device driver share.
 *
 * The hardware has one pipeline, for device 0. The interface and most tables
 * have a place for a second one.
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

#define TISP_MAIN	0
#define TISP_SEC	1
#define TISP_PIPE_NUM	2	/* most tables' size */
#define TISP_DEV_NUM	3	/* sensors that the interface knows */

/* registers */
#define ISP_WDR_CTL		0x0020
#define WDR_CTL_START		0xc7ff1000
#define ISP_RESET		0x0024
#define ISP_RESET_WDR		(1 << 2)
#define ISP_TOP_BYPASS(dev)	(((dev) + 0x10) * 4)	/* 0x40 */
#define ISP_TOP_BYPASS_MAIN	ISP_TOP_BYPASS(TISP_MAIN)
#define ISP_IRQ_MASK		0x0048
#define ISP_TOP_CTL		0x0060
#define TOP_CTL_RGBIR		(1 << 2)
#define ISP_TOP_CTL2		0x006c
#define ISP_WDR_STAT_ADDR	0x6010
#define ISP_WDR_STAT_CTL	0x6030
#define ISP_CSC_TRIG(dev)	(0xd000 + (dev) * 0x80)
#define ISP_CSC_CTL(dev)	(0xd004 + (dev) * 0x80)
#define ISP_CSC_UV_RANGE(dev)	(0xd030 + (dev) * 0x80)	/* CSC_UV_* */
#define CSC_UV_COLOUR		0xff00ff00
#define CSC_UV_GREY		0xff008080
#define ISP_FRAME_SIZE		0x0080
#define ISP_BAYER(dev)		(0x0088 + (dev) * 4)
#define ISP_BAYER_WDR		(1 << 16)
#define ISP_BAYER_RGBIR		(1 << 20)
#define ISP_STOP		0x0200
#define ISP_STOP_STATE		0x0204
#define ISP_START		0x1000
#define ISP_START2		0x1004
#define ISP_RUN_MODE		0x1008
#define ISP_DUAL_MODE		0x1010
#define ISP_DUAL_MODE2		0x1014
#define ISP_DUAL_CTL		0x1060

/*
 * The blocks: the bits of ISP_TOP_BYPASS (a set bit turns the block off) and
 * the places in tisp_tuning.top.bypass.
 */
enum tisp_block {
	TISP_BLOCK_BLC		= 0,
	TISP_BLOCK_LSC		= 1,
	TISP_BLOCK_AWB		= 2,
	TISP_BLOCK_WDR		= 3,
	TISP_BLOCK_DPC		= 4,
	TISP_BLOCK_GIB		= 5,
	TISP_BLOCK_AWB_GAIN	= 6,	/* the second half of the white balance */
	TISP_BLOCK_ADR		= 7,
	TISP_BLOCK_DMSC		= 8,
	TISP_BLOCK_CCM		= 9,
	TISP_BLOCK_GAMMA	= 10,
	TISP_BLOCK_DEFOG	= 11,
	TISP_BLOCK_RGB2YUV	= 12,	/* no parameters */
	TISP_BLOCK_MDNS		= 13,
	TISP_BLOCK_YDNS		= 14,
	TISP_BLOCK_BCSH		= 15,
	TISP_BLOCK_CLM		= 16,
	TISP_BLOCK_YSP		= 17,
	TISP_BLOCK_SDNS		= 18,
	TISP_BLOCK_CDNS		= 19,
	TISP_BLOCK_HLDC		= 20,
	TISP_BLOCK_LCE		= 21,
	TISP_BLOCK_BYPASS_NUM	= 22,	/* the user can switch the ones up to here */
	TISP_BLOCK_TMO		= 22,
	TISP_BLOCK_DPC_SHORT	= 23,	/* dead pixels of the short exposure */
};

#define TOP_BYPASS_BLC		(1u << TISP_BLOCK_BLC)
#define TOP_BYPASS_LSC		(1u << TISP_BLOCK_LSC)
#define TOP_BYPASS_AWB		(1u << TISP_BLOCK_AWB | 1u << TISP_BLOCK_AWB_GAIN)
#define TOP_BYPASS_WDR		(1u << TISP_BLOCK_WDR)
#define TOP_BYPASS_DPC		(1u << TISP_BLOCK_DPC)
#define TOP_BYPASS_GIB		(1u << TISP_BLOCK_GIB)
#define TOP_BYPASS_ADR		(1u << TISP_BLOCK_ADR)
#define TOP_BYPASS_DMSC		(1u << TISP_BLOCK_DMSC)
#define TOP_BYPASS_CCM		(1u << TISP_BLOCK_CCM)
#define TOP_BYPASS_GAMMA	(1u << TISP_BLOCK_GAMMA)
#define TOP_BYPASS_DEFOG	(1u << TISP_BLOCK_DEFOG)
#define TOP_BYPASS_MDNS		(1u << TISP_BLOCK_MDNS)
#define TOP_BYPASS_YDNS		(1u << TISP_BLOCK_YDNS)
#define TOP_BYPASS_BCSH		(1u << TISP_BLOCK_BCSH)
#define TOP_BYPASS_CLM		(1u << TISP_BLOCK_CLM)
#define TOP_BYPASS_YSP		(1u << TISP_BLOCK_YSP)
#define TOP_BYPASS_SDNS		(1u << TISP_BLOCK_SDNS)
#define TOP_BYPASS_CDNS		(1u << TISP_BLOCK_CDNS)
#define TOP_BYPASS_HLDC		(1u << TISP_BLOCK_HLDC)
#define TOP_BYPASS_LCE		(1u << TISP_BLOCK_LCE)
#define TOP_BYPASS_TMO		(1u << TISP_BLOCK_TMO)
#define TOP_BYPASS_DPC_SHORT	(1u << TISP_BLOCK_DPC_SHORT)
#define TOP_BYPASS_MASK		((1u << TISP_BLOCK_BYPASS_NUM) - 1)
#define TOP_BYPASS_UNUSED	0xfc000000	/* always set */

/* how several sensors share the hardware */
struct tisp_dual_info {
	u32 sensor_num;
	u32 mode;		/* 0: one sensor */
	u32 reserved[3];
	u32 joint_mode;		/* both pictures in one: 1..4, 0 off */
};

/* The sensor as tisp_init() gets it. The gains are log2, .16. */
struct tisp_sensor_info {
	u32 width;
	u32 height;
	u32 bayer;		/* the pattern, and TISP_INPUT_* << 16 */
	u8 pattern;		/* 1: it has infrared pixels, as deir_en */
	char name[16];
	u32 max_again;		/* 0x20 */
	u32 max_dgain;
	u32 again;
	u32 dgain;
	u32 fps;		/* numerator << 16 | denominator, as the next two */
	u32 min_fps;
	u32 max_fps;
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
	u32 max_dgain_short;
	u32 dgain_short;
	u16 integration_time_short_apply_delay;
	u16 again_short_apply_delay;
	u16 dgain_short_apply_delay;
	u32 wdr_en;
	u32 day_night;		/* 0 day, 1 night: the parameters in use */
	u32 dev;
	struct tisp_dual_info dual;
	u32 ivdc_mode;		/* 0x9c, direct_mode of the IVDC driver */
};

#define TISP_BAYER_MASK		0xffff
#define TISP_BAYER_RGBIR	4	/* from here to 19 it has infrared pixels */
#define TISP_BAYER_NUM		20
#define TISP_INPUT(bayer)	((bayer) >> 16)
#define TISP_INPUT_YUV		3

/* The sensors; the gains of tiziano_sync_sensor_attr() are linear, .10. */
struct tisp_par_info {
	struct tisp_sensor_info sensor[TISP_DEV_NUM];
	struct tisp_dual_info dual;	/* from the sensor that streams */
};

/* the values for a sensor's exposure registers */
struct tisp_sensor_regs {
	u32 dev;
	u16 again;
	u16 dgain;
	u16 reserved0[5];
	u16 again_short;
	u16 integration_time;
	u16 integration_time_short;
	u16 dgain_short;
	u16 reserved1[3];
};

/* A sensor's limits as AE uses them. */
struct tisp_sensor_limits {
	u8 mode;
	u16 hts;
	u16 vts;
	u16 width;
	u16 height;
	u32 dev;				/* 0x0c */
	u32 reserved1[6];
	u32 max_again;				/* 0x28 */
	u32 max_dgain;
	u32 min_integration_time;		/* 0x30 */
	u32 max_integration_time;
	u32 max_integration_time_long;
	u32 integration_time_limit;
	u16 reserved3;				/* 0x40 */
	u8 integration_time_apply_delay;
	u8 again_apply_delay;
	u8 dgain_apply_delay;
	u8 reserved4[19];
	u32 min_integration_time_short;		/* 0x58 */
	u32 max_integration_time_short;
	u32 max_again_short;			/* 0x60 */
	u32 max_dgain_short;
	u8 integration_time_short_apply_delay;	/* 0x68 */
	u8 again_short_apply_delay;
	u8 dgain_short_apply_delay;
	u8 reserved5;
};

/*
 * The sensors' limits, and the functions that reach the sensor drivers.  They
 * find the sensor by the "dev" in the structure they are given.
 */
struct tisp_sensor_ctrl {
	struct tisp_sensor_limits dev[TISP_DEV_NUM];
	void (*hw_reset_disable)(void);				/* 0x144 */
	void (*hw_reset_enable)(void);
	/* find the register value next to a gain (log2, .16) or time; return the real one */
	u32 (*alloc_again)(u32 gain, struct tisp_sensor_regs *regs);
	u32 (*alloc_again_short)(u32 gain, struct tisp_sensor_regs *regs);
	u32 (*alloc_dgain)(u32 gain, struct tisp_sensor_regs *regs);	/* 0x154 */
	u32 (*alloc_dgain_short)(u32 gain, struct tisp_sensor_regs *regs);
	u32 (*alloc_integration_time)(u32 lines, struct tisp_sensor_regs *regs);
	u32 (*alloc_integration_time_short)(u32 lines, struct tisp_sensor_regs *regs);
	/* write a register value */
	void (*set_integration_time)(u16 value, struct tisp_sensor_limits *limits);	/* 0x164 */
	void (*set_integration_time_short)(u16 value, struct tisp_sensor_limits *limits);
	void (*start_changes)(void);
	void (*end_changes)(void);
	void (*set_again)(u16 value, struct tisp_sensor_regs *regs);	/* 0x174 */
	void (*set_again_short)(u16 value, struct tisp_sensor_regs *regs);
	void (*set_dgain)(u16 value, struct tisp_sensor_regs *regs);
	void (*set_dgain_short)(u16 value, struct tisp_sensor_regs *regs);
	u32 (*get_normal_fps)(struct tisp_sensor_limits *limits);	/* 0x184 */
	u32 (*read_black_pedestal)(void);
	void (*set_mode)(u8 mode, struct tisp_sensor_limits *limits);
	void (*set_wdr_mode)(void);
	int (*fps_control)(u8 fps, struct tisp_sensor_limits *limits);	/* 0x194 */
	u16 (*get_id)(struct tisp_sensor_regs *regs);
	void (*disable_isp)(void);
	u32 (*get_lines_per_second)(void);
	void (*set_fps)(u32 fps, struct tisp_sensor_limits *limits);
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

#define TISP_CHANNEL_NUM	3	/* per device */

/*
 * Events: tisp_event_push() queues one from any context, the firmware thread
 * of the device calls the function set for its id with the four arguments.
 */
enum tisp_event_id {
	TISP_EVENT_EXIT		= 0,
	TISP_EVENT_AE		= 1,	/* a histogram is there */
	TISP_EVENT_TGAIN	= 4,	/* gains: log2, .16 */
	TISP_EVENT_AGAIN	= 5,
	TISP_EVENT_EV		= 6,
	TISP_EVENT_AE_IR	= 7,
	TISP_EVENT_TGAIN_SHORT	= 8,
	TISP_EVENT_AGAIN_SHORT	= 9,
	TISP_EVENT_EV_SHORT	= 10,
	TISP_EVENT_CT		= 11,	/* the colour temperature */
	TISP_EVENT_AF		= 15,
	TISP_EVENT_NUM		= 18,
};

struct tisp_event {
	struct list_head list;
	u32 id;
	u32 reserved;
	u64 arg[4];
};

typedef int (*tisp_event_cb)(int dev, u64 arg0, u64 arg1, u64 arg2, u64 arg3);

/* a queue and a thread per device */
int tisp_event_init(int dev);
int tisp_event_exit(int dev);
int tisp_event_process(int dev);
int tisp_event_push(int dev, struct tisp_event *event);
int tisp_event_set_cb(int dev, int id, void *func);
extern int event_busy[TISP_PIPE_NUM];	/* times that a queue had no room, */
extern int event_empty[TISP_PIPE_NUM];	/* and that it was empty when it should not be */

extern struct tisp_par_info tisp_par_info;
extern struct tisp_sensor_ctrl sensor_ctrl_main;	/* of all sensors */
extern u32 top_bypass_global[TISP_PIPE_NUM];	/* the state of ISP_TOP_BYPASS */
extern int global_wdr_en[TISP_PIPE_NUM];	/* WDR is on */
extern int cust_mode;
extern int day_night[TISP_PIPE_NUM];
extern int deir_en[TISP_PIPE_NUM];		/* an RGB-IR sensor */

/* the parameters in use, and the sets in the tuning file, which have another layout */
extern struct tisp_tuning *tparamsP[TISP_PIPE_NUM];
extern struct tisp_tuning *tparams_day[TISP_PIPE_NUM];
extern struct tisp_tuning *tparams_night[TISP_PIPE_NUM];

/* what a tuning file says about its two sets */
struct tisp_set_flags {
	u8 day_regs;		/* 1: write the registers in the set, */
	u8 day_refresh;		/* 1: without WDR take its part again, see tisp_params_copy() */
	u8 night_regs;
	u8 night_refresh;
};
extern struct tisp_set_flags dnw;

/* the tuning file in memory */
struct tisp_bin_file {
	char version[8];	/* what the driver supports */
	char soc[8];
	u8 reserved0[0x20];
	u32 len;		/* 0x30, of both sets */
	u8 reserved1[8];
	u32 crc;
	void *buf;		/* 0x40 */
	u32 size;
	void *data;		/* the first set */
};
extern struct tisp_bin_file *m_bin;

/* where the parameters came from */
struct tisp_bin_info {
	char version[8];
	char path[72];
	char user_version[68];	/* from the file */
};
extern struct tisp_bin_info *tsbin[TISP_PIPE_NUM];

/* a request to load another tuning file */
struct tisp_bin_switch {
	u32 enable;		/* 0: the file becomes the default */
	char path[128];
};

int system_reg_write(unsigned int reg, unsigned int value);
unsigned int system_reg_read(unsigned int reg);
/* "func" is called from the interrupt; irq is the bit in the three status registers */
#define TISP_IRQ_NUM		96
#define TISP_SEC_IRQ		42	/* what a second device's numbers begin with */
int system_irq_func_set(int dev, int irq, void *func);

/* a matrix of 10 fraction bits, with another saturation (256: as it is) */
void cm_control(const s32 *in, u32 sat, s32 *out);

/* the bits of ISP_TOP_* from the bytes of tisp_tuning.top */
static inline u32 tisp_top_bits(u32 bits, const u8 *value)
{
	int i;

	for (i = 0; i < 32; i++)
		bits = (bits & ~(1u << i)) + (value[i] << i);

	return bits;
}

/* "path" is the tuning file, or "" for the sensor's; gets the one that is used */
int tisp_init(int dev, const struct tisp_sensor_info *sensor, char *path);
int tisp_deinit(int dev);
void tisp_stream_on(const struct tisp_sensor_info *sensor);
void tisp_ipc_triger(void);
int tisp_fw_process(int dev);
void tisp_process_init(void);
void tisp_process_deinit(int dev);
void tisp_activate_all(void);
void tisp_slake_all(void);
int tisp_suspend_all(int dev);
int tisp_resume_all(int dev);
int tisp_function_clear(int dev);
int tiziano_sync_sensor_attr(const struct tisp_sensor_info *sensor);
int tisp_sync_ivdc_state(int dev, int mode);

int tiziano_load_parameters(int dev, const struct tisp_bin_switch *bin);
void tiziano_reserve_reg_write(int enable, const struct tisp_set_regs *regs);
int tisp_core_switch_bin(int dev, struct tisp_bin_switch *bin);
/* Take a set of a file into use: all of it, or with wdr_only what WDR changes. */
void tisp_params_copy(int dev, const void *set, int wdr, int wdr_only, int refresh);

/* how the scalers' output range is converted, from tisp_tuning.top */
void tisp_csccr_mode_update(int dev);
/* the sensor's pattern to ISP_BAYER and deir_en */
void tisp_bayer_pattern_set(int dev, u32 bayer);
/* let WDR start, after WDR_CTL_START */
void tisp_wdr_release(void);

/*
 * The modules' memory is there from tisp_init() to tisp_deinit().  Whoever uses
 * it from a system call takes this lock; it isn't taken if the device does not
 * run.  tisp_deinit()'s caller has already stopped the interrupts and threads.
 */
bool tisp_state_lock(int dev);
void tisp_state_unlock(void);

int tisp_channel_main_start(int channel);
int tisp_channel_main_stop(int channel);
int tisp_channel_main_fifo_clear(int channel);
int tisp_channel_main_attr_set(int channel, const struct tisp_channel_attr *attr);

/* the tuning tool's interface, /dev/tisp */
void tisp_common_path_set(const char *path);	/* the tuning file, for the tool to show */
int tisp_code_create_tuning_node(void);
void tisp_code_destroy_tuning_node(void);

/* tiziano-sensor.c */
void sensor_init(struct tisp_sensor_ctrl *ctrl, int dev);

#endif /* __TIZIANO_CORE_H__ */
