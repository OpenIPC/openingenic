/*
 * The T40 ISP firmware's core: the types, the state and the services that
 * the other tiziano-*.c files and the ISP device driver share.
 *
 * The hardware has two pipelines, so two sensors can work at a time: the main
 * one is device 0 ("main" in names), the second one device 1 ("sec").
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

#define TISP_MAIN	0
#define TISP_SEC	1
#define TISP_PIPE_NUM	2	/* the hardware's */
#define TISP_DEV_NUM	3	/* the interface knows one more */

/* registers */
#define ISP_WDR_CTL		0x0020
#define WDR_CTL_START		0xc7ff1000
#define ISP_RESET		0x0024
#define ISP_RESET_WDR		(1 << 2)
#define ISP_TOP_BYPASS(dev)	(((dev) + 0x10) * 4)	/* 0x40, 0x44 */
#define ISP_TOP_BYPASS_MAIN	0x0040
#define ISP_TOP_BYPASS_SEC	0x0044
#define ISP_IRQ_MASK		0x0048
#define ISP_TOP_CTL_SEC		0x0050
#define ISP_TOP_CTL2_SEC	0x005c
#define ISP_TOP_CTL_MAIN	0x0060
#define ISP_TOP_CTL2_MAIN	0x006c
#define ISP_WDR_STAT_ADDR	0x6010
#define ISP_WDR_STAT_CTL	0x6030
#define ISP_CSC_TRIG(dev)	(0xd000 + (dev) * 0x80)
#define ISP_CSC_CTL(dev)	(0xd004 + (dev) * 0x80)
#define ISP_CSC_UV_RANGE(dev)	(0xd030 + (dev) * 0x80)	/* CSC_UV_* */
#define CSC_UV_COLOUR		0xff00ff00
#define CSC_UV_GREY		0xff008080
#define ISP_FRAME_SIZE(dev)	(0x0080 + (dev) * 4)
#define ISP_BAYER(dev)		(0x0088 + (dev) * 4)
#define ISP_BAYER_WDR		(1 << 16)
#define ISP_STOP		0x0200
#define ISP_STOP_STATE		0x0204
#define ISP_START		0x1000
#define ISP_START2		0x1004
#define ISP_RUN_MODE		0x1008
#define ISP_DUAL_MODE		0x1010
#define ISP_DUAL_MODE2		0x1014
#define ISP_DUAL_CTL		0x1060

/*
 * The blocks: the bits of ISP_TOP_BYPASS (a set bit turns the block off), of
 * the status words in a tuning file (a set bit: the file has the block's
 * parameters) and the places in tisp_tuning.top.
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
	TISP_BLOCK_BYPASS_NUM	= 22,	/* the registers' bits end here */
	/* only in tuning files */
	TISP_BLOCK_TSTP		= 22,
	TISP_BLOCK_AE		= 23,
	TISP_BLOCK_AF		= 24,
	TISP_BLOCK_TOP		= 31,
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
#define TOP_BYPASS_MASK		((1u << TISP_BLOCK_BYPASS_NUM) - 1)

/* how several sensors share the hardware */
struct tisp_dual_info {
	u32 sensor_num;
	u32 mode;		/* 0: one sensor */
	u32 reserved[3];
	u32 joint_mode;		/* both pictures in one: 1..4, 0 off */
};

/* The sensor as tisp_main_init() and tisp_sec_init() get it. The gains are log2, .16. */
struct tisp_sensor_info {
	u32 width;
	u32 height;
	u32 bayer;		/* the pattern, and TISP_INPUT_* << 16 */
	char name[16];
	u32 max_again;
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
	int (*set_fps)(u8 fps, struct tisp_sensor_limits *limits);	/* 0x194 */
	u16 (*get_id)(struct tisp_sensor_regs *regs);
	void (*disable_isp)(void);
	u32 (*get_lines_per_second)(void);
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
	struct tisp_stat_buf wdr;	/* device 0 only */
	struct tisp_stat_buf reserved;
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
	u32 ev_short;
	u32 tgain_db_short;
	u32 again_db_short;
};

/*
 * Events: tisp_event_push() queues one from any context, the firmware thread
 * of the device calls the function set for its id with the four arguments.
 */
enum tisp_event_id {
	TISP_EVENT_EXIT			= 0,
	TISP_EVENT_MAIN_TGAIN		= 6,
	TISP_EVENT_MAIN_AGAIN		= 7,
	TISP_EVENT_MAIN_EV		= 8,
	TISP_EVENT_MAIN_AE_IR		= 9,
	TISP_EVENT_MAIN_TGAIN_SHORT	= 10,
	TISP_EVENT_MAIN_EV_SHORT	= 12,
	TISP_EVENT_MAIN_CT		= 13,
	TISP_EVENT_SEC_CT		= 22,
	TISP_EVENT_SEC_EV		= 25,
	TISP_EVENT_SEC_TGAIN		= 26,
	TISP_EVENT_SEC_AGAIN		= 27,
	TISP_EVENT_SEC_AE_IR		= 28,
	TISP_EVENT_SEC_EV_SHORT		= 29,
	TISP_EVENT_SEC_TGAIN_SHORT	= 30,
	TISP_EVENT_NUM			= 32,
};

struct tisp_event {
	struct list_head list;
	u32 id;
	u32 reserved;
	u64 arg[4];
};

/* unlike on older chips it is not told the device */
typedef int (*tisp_event_cb)(u64 arg0, u64 arg1, u64 arg2, u64 arg3);

/* a queue and a thread per device */
int tisp_event_init(int dev);
int tisp_event_exit(int dev);
int tisp_event_process(int dev);
int tisp_event_push(int dev, struct tisp_event *event);
int tisp_event_set_cb(int dev, int id, void *cb);
extern int event_busy[2];		/* times that a queue had no room */

/* what the tuning tool is told when it waits for a change */
struct tisp_poll_value {
	u8 changed;
	u8 reserved;
	u8 day_night;
	u8 wdr_en;
};
extern struct tisp_poll_value tispPollValue;
extern wait_queue_head_t dumpQueue;

extern struct tisp_par_info tisp_par_info;
extern struct tisp_sensor_ctrl sensor_ctrl_main;	/* of all sensors */
extern struct tisp_info tispinfo;		/* device 0's */
extern struct tisp_info tispSecdInfo;		/* device 1's */
extern int cust_mode;
extern int day_night[2];
extern int deir_en[2];				/* an RGB-IR sensor */
extern int tiziano_enable[TISP_DEV_NUM];	/* the device's firmware runs */

/*
 * What an entry from user space needs: the blocks (1 << enum tisp_block) whose
 * module must have been started, and
 */
#define TISP_NEED_FW		(1u << 29)	/* the firmware's buffers, whatever the blocks */
#define TISP_NEED_TUNING	(1u << 30)	/* tisp_tattr */
#define TISP_NEED_AE		(1u << TISP_BLOCK_AE)
#define TISP_NEED_AF		(1u << TISP_BLOCK_AF)
extern struct tisp_ae_ctrls tisp_ae_main_ctrls;
extern struct tisp_ae_ctrls tisp_ae_sec_ctrls;

/* per device: the parameters in use, and the sets read from the tuning file */
extern struct tisp_tuning *tparamsN[2];
extern struct tisp_tuning *tparams_day[2];
extern struct tisp_tuning *tparams_night[2];

/* the blocks that a tuning file has parameters for, bits by enum tisp_block */
struct tisp_tparams_status {
	u32 day;
	u32 night;
};
extern struct tisp_tparams_status *tparams_status[2];

/* where the parameters came from */
struct tisp_bin_info {
	char version[8];
	char path[64];
	struct tisp_tparams_status status;
};
extern struct tisp_bin_info *tsbin[2];

/* a request to load another tuning file */
struct tisp_bin_switch {
	u32 enable;		/* 0: the file becomes the default */
	char path[64];
};

int system_reg_write(unsigned int reg, unsigned int value);
unsigned int system_reg_read(unsigned int reg);
/* "func" is called from the interrupt; irq is the bit in the status, for device 1 plus TISP_SEC_IRQ */
#define TISP_SEC_IRQ	42
int system_irq_func_set(int irq, void *func);

/* a matrix of 10 fraction bits, with another saturation (256: as it is) */
void cm_control(const s32 *in, u32 sat, s32 *out);

/* the bits of ISP_TOP_BYPASS and ISP_TOP_CTL2_* from the bytes of tisp_tuning.top */
static inline u32 tisp_top_bits(u32 bits, const u8 *value)
{
	int i;

	for (i = 0; i < 32; i++)
		bits = (bits & ~(1u << i)) + (value[i] << i);

	return bits;
}

/* "path" is the tuning file, or "" for the sensor's; gets the one that is used */
int tisp_main_init(struct tisp_sensor_info *sensor, char *path);
int tisp_sec_init(struct tisp_sensor_info *sensor, char *path);
int tisp_deinit(int dev);
void tisp_life_lock(void);
void tisp_life_unlock(void);
bool tisp_has(int dev, u32 need);
int tisp_hold(int dev, u32 need);
int tisp_stream_on(const struct tisp_sensor_info *sensor);
void tisp_ipc_triger(void);
void tisp_wdr_release(void);
int tisp_fw_process(int dev);
void tisp_process_init(void);
int tisp_process_deinit(int dev);
void tisp_activate_all(void);
void tisp_slake_all(void);
int tisp_function_clear(int dev);
void tisp_hardware_reg_refresh(int dev);
int tiziano_sync_sensor_attr(const struct tisp_sensor_info *sensor);
int tiziano_load_parameters(int dev, struct tisp_tparams_status *status,
			    const struct tisp_bin_switch *bin);
int tisp_core_switch_bin(int dev, struct tisp_bin_switch *bin);

int tisp_channel_main_start(int channel);
int tisp_channel_sec_start(int channel);
int tisp_channel_main_stop(int channel);
int tisp_channel_sec_stop(int channel);
int tisp_channel_main_fifo_clear(int channel);
int tisp_channel_sec_fifo_clear(int channel);
int tisp_channel_main_attr_set(int channel, const struct tisp_channel_attr *attr);
int tisp_channel_sec_attr_set(int channel, const struct tisp_channel_attr *attr);

/* the tuning tool's interface, /dev/tisp */
int tisp_code_create_tuning_node(void);
void tisp_code_destroy_tuning_node(void);

/* tiziano-sensor.c */
void sensor_init(struct tisp_sensor_ctrl *ctrl, int dev);

#endif /* __TIZIANO_CORE_H__ */
