/*
 * The T23 ISP firmware's core: start and stop, the tuning files, the switch
 * between two sensors and the event queues.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/completion.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>

#include "include/tx-isp-debug.h"
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

struct tisp_sensor_info sensor_info[TISP_SENSORS];
struct tisp_par_info tisp_par_info;
struct tisp_sensor_ctrl sensor_ctrl[TISP_SENSORS];
int deir_en[TISP_SENSORS];
int global_wdr_en[TISP_SENSORS];
u32 st_top_cfg[TISP_SENSORS][TOP_NUM];
int isp_memopt;			/* a module parameter */

struct tisp_tuning *tparamsP[TISP_SENSORS];
struct tisp_tuning *tparams_day[TISP_SENSORS];
struct tisp_tuning *tparams_night[TISP_SENSORS];

/* ------------------------------- updates -------------------------------- */

/*
 * XXX some blocks get an update only if their st_top_cfg says that they are off.
 * It was so in the original, and the other blocks' updates are not that important.
 */
static u64 tgain_last[TISP_SENSORS];

int tisp_long_tgain_update(u8 vi, u64 gain, u64 arg1, u64 arg2, u64 arg3)
{
	if (gain != tgain_last[vi]) {
		tisp_gib_gain_interpolation(vi, gain);
		tisp_dmsc_refresh(vi, gain);
		tisp_sharpen_refresh(vi, gain);
		tisp_sdns_refresh(vi, gain);
		tisp_dpc_refresh(vi, gain);
		if (st_top_cfg[vi][TOP_LSC])
			tisp_lsc_gain_update(vi, gain);
		tisp_ydns_gain_update(vi, gain);
		tisp_mdns_refresh(vi, gain);
		tgain_last[vi] = gain;
	}

	return 0;
}

int tisp_long_again_update(u8 vi, u64 gain, u64 arg1, u64 arg2, u64 arg3)
{
	return 0;
}

int tisp_short_tgain_update(void)
{
	return 0;
}

int tisp_short_ev_update(void)
{
	return 0;
}

static u64 ev_last[TISP_SENSORS];

int tisp_long_ev_update(u8 vi, u64 ev, u64 arg1, u64 arg2, u64 arg3)
{
	const u32 *top = st_top_cfg[vi];

	if (ev != ev_last[vi]) {
		tisp_awb_ev_update(vi, ev);
		if (top[TOP_CCM])
			tisp_ccm_ev_update(vi, ev);
		/* the original took vi for the value, and the value's last byte for the index */
		if (top[TOP_ADR])
			tisp_adr_ev_update(ev, vi);
		if (top[TOP_DEFOG])
			tisp_defog_ev_update(vi, ev);
		if (top[TOP_BCSH])
			tisp_bcsh_ev_update(vi, ev);
		ev_last[vi] = ev;
	}

	return 0;
}

int tisp_ct_update(u8 vi, u64 ct, u64 arg1, u64 arg2, u64 arg3)
{
	const u32 *top = st_top_cfg[vi];

	if (top[TOP_CCM])
		tisp_ccm_ct_update(vi, ct);
	if (top[TOP_LSC])
		tisp_lsc_ct_update(vi, ct);
	if (top[TOP_BCSH])
		tisp_bcsh_ct_update(vi, ct);

	return 0;
}

int tisp_ae_ir_update(u8 vi, u64 ir, u64 arg1, u64 arg2, u64 arg3)
{
	tisp_gib_deir_ir_update(vi, ir);

	return 0;
}

/* ----------------------------- tuning files ----------------------------- */

#define TISP_FILE_VERSION	"2.10"
#define TISP_FILE_FLAG		"header0"

/* A tuning file: this header, then the parameters, for day and for night. */
struct tisp_file_header {
	char version[8];
	char flag[8];
	u32 len;		/* of what the checksum covers */
	u32 crc;
};

#define TISP_FILE_SIZE	(sizeof(struct tisp_file_header) + 2 * sizeof(struct tisp_tuning))

static const u32 crc_table[8] = {
	0x00000000, 0x77073096, 0xee0e612c, 0x990951ba, 0x076dc419, 0x706af48f, 0xe963a535, 0x9e6495a3,
};

static u32 crc32(const u32 *data, u32 num)
{
	u32 crc = 0;

	for (; num; num--, data++)
		crc ^= *data ^ crc_table[(crc ^ *data) & 7];

	return crc;
}

/* Read a whole file into a new buffer, and close it. */
static void *tisp_file_read(struct file *filp, loff_t *size)
{
	mm_segment_t fs;
	void *buf;
	int len;

	*size = i_size_read(filp->f_path.dentry->d_inode);
	buf = *size > INT_MAX ? NULL : private_vmalloc(*size);
	if (!buf) {
		ISP_ERROR("%s[%d]: Failed to alloc %lld KB buffer!\n", __func__, __LINE__, *size >> 10);
		private_filp_close(filp, NULL);
		return NULL;
	}
	fs = private_get_fs();
	private_set_fs(KERNEL_DS);
	len = private_vfs_read(filp, buf, *size, &filp->f_pos);
	private_filp_close(filp, NULL);
	private_set_fs(fs);
	if (len != *size) {		/* was not checked */
		ISP_ERROR("The file can't be read: %d of %lld bytes\n", len, *size);
		private_vfree(buf);
		return NULL;
	}

	return buf;
}

/* The file's parameters for day and night, if it is a good one. */
static const struct tisp_tuning *tisp_file_check(const void *buf, loff_t size)
{
	const struct tisp_file_header *h = buf;
	const u32 *data = buf + sizeof(*h);

	if (size < TISP_FILE_SIZE) {	/* was not checked */
		ISP_ERROR("The size of file has been modify!\n");
		return NULL;
	}
	if (strncmp(TISP_FILE_VERSION, h->version, sizeof(h->version))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The version of bin doesn't match with driver! ####\n");
		ISP_ERROR("#### The version of bin is %.8s, the driver is %s ####\n",
			  h->version, TISP_FILE_VERSION);
		ISP_ERROR("####################################################################\n");
		return NULL;
	}
	if (strncmp(TISP_FILE_FLAG, h->flag, sizeof(h->flag))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The first flag of bin doesn't match with driver! ####\n");
		ISP_ERROR("####################################################################\n");
		return NULL;
	}
	/* the length was not checked */
	if (h->len > size - sizeof(*h) || crc32(data, h->len / 4) != h->crc) {
		ISP_ERROR("%s[%d]: Failed to CRC sensor setting!\n", __func__, __LINE__);
		return NULL;
	}
	return (const void *)data;
}

/* Read the sensor's tuning file. */
int tiziano_load_parameters(int vi)
{
	const struct tisp_tuning *sets;
	struct file *filp;
	char path[64];
	loff_t size;
	void *buf;

	snprintf(path, sizeof(path), "/etc/sensor/%.16s-t23.bin", tisp_par_info.sensor[vi].name);
	filp = private_filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_ERROR("ISP: open %s file for isp calibrate read failed\n", path);
		return -1;
	}
	buf = tisp_file_read(filp, &size);
	if (!buf)
		return -1;
	sets = tisp_file_check(buf, size);
	if (sets) {
		memcpy(tparams_day[vi], &sets[0], sizeof(*sets));
		memcpy(tparams_night[vi], &sets[1], sizeof(*sets));
	}
	private_vfree(buf);

	return sets ? 0 : -1;
}

/* ------------------------- blocks on and off ---------------------------- */

#define TOP_BIT(n)	(1U << (n))

/* the register's value: these bits are the same for all */
static u32 tisp_top_value(u32 value)
{
	return (value & ~TOP_BIT(23)) | TOP_BIT(0);
}

int tisp_ipc_frame_done_interrupt_static(int vi)
{
	return 2;
}

int tisp_top_init(int vi)
{
	u32 value = 0;
	int i;

	memcpy(st_top_cfg[vi], tparamsP[vi]->top_bypass, sizeof(st_top_cfg[vi]));
	for (i = 0; i < TOP_NUM; i++)
		value |= (st_top_cfg[vi][i] != 0) << i;
	system_reg_write(ISP_TOP_BYPASS, tisp_top_value(value));

	return system_irq_func_set(vi, 13, tisp_ipc_frame_done_interrupt_static);
}

void tisp_top_dn_params_refresh(u8 vi)
{
	memcpy(st_top_cfg[vi], tparamsP[vi]->top_bypass, sizeof(st_top_cfg[vi]));
}

int tisp_top_par_reg_cfg(u8 vi)
{
	u32 value = 0;
	int i;

	for (i = 0; i < TOP_NUM; i++)
		value |= st_top_cfg[vi][i] << i;

	return system_reg_write(ISP_TOP_BYPASS, tisp_top_value(value));
}

int tisp_top_par_array_get(u8 vi, void *buf, int *size)
{
	memcpy(buf, st_top_cfg[vi], sizeof(st_top_cfg[vi]));
	*size = sizeof(st_top_cfg[vi]);

	return 0;
}

int tisp_top_par_array_set(u8 vi, void *buf)
{
	memcpy(st_top_cfg[vi], buf, sizeof(st_top_cfg[vi]));

	return 0;
}

/* ------------------------- one ISP for two sensors ---------------------- */

/*
 * The hardware has one set of registers: all of them get the sensor's settings
 * before its picture comes.  In the interrupt: nothing here may sleep.
 */
void tisp_rcfg_cfg_trig(u8 vi)
{
	/* the other sensor's tisp_init() may still run: was not checked */
	if (!tisp_msca_is_ready(vi))
		return;

	tisp_top_par_reg_cfg(vi);
	tisp_mdns_buf_switch_cfg(vi);
	tisp_csc_switch_reg(vi);
	tisp_ae_all_reg_cfg(vi);
	tisp_awb_set_all_reg_cfg(vi);
	tisp_af_all_reg_cfg(vi);
	tisp_gib_all_reg_cfg(vi);
	tisp_gamma_lut_parameter(vi);
	tisp_ysp_all_reg_cfg(vi);
	tisp_dmsc_all_reg_cfg(vi);
	tisp_hldc_all_par_cfg(vi);
	tisp_ydns_all_reg_cfg(vi);
	tisp_sdns_all_reg_cfg(vi);
	tisp_clm_set_all_reg_cfg(vi);
	tisp_lsc_set_all_reg_cfg(vi);
	tisp_dpc_all_reg_cfg(vi);
	tisp_bcsh_all_reg_cfg(vi);
	tisp_ccm_all_reg_cfg(vi);
	tisp_defog_all_reg_cfg(vi);
	tisp_defog_set_reg_params(vi);
	tisp_defog_params_init(vi);
	tisp_csccr_write_reg(vi);
	tisp_adr_all_reg_cfg(vi);
	tisp_msca_set_all_reg_cfg(vi);
	tisp_msca_api_set_all_reg_cfg(vi);
}

/* nothing to do for these */
void tisp_rcfg_init(void)
{
}

void tisp_rcfg_deinit(void)
{
}

/* ----------------------------- start and stop --------------------------- */

static struct tisp_tuning *tisp_tuning_alloc(void)
{
	struct tisp_tuning *t = private_vmalloc(sizeof(*t));

	if (t)			/* was not checked */
		memset(t, 0, sizeof(*t));

	return t;
}

/* The parameters and buffers are there from tisp_init() to tisp_deinit(). */
bool tisp_is_started(int vi)
{
	return tisp_vi_valid(vi) && tparams_day[vi] && tparams_night[vi];
}

/* start, with the first sensor's picture */
void tisp_ipc_triger(void)
{
	tisp_rcfg_cfg_trig(0);
	system_reg_write(ISP_RUN_MODE, 0x1c);
	system_reg_write(ISP_START, 1);
}

/* the lines per second that the sensor sends, blanking included */
struct tisp_line_rate line_rate[TISP_SENSORS];

/*
 * A new rate changes the height of the sensor driver's frame, in data that stays
 * after the stream.  The next start sets the rate back to the first one, but not
 * the height.  Such a pair is wrong: a new rate with the old height.  The lines
 * per second are then what they were.
 */
static void tisp_note_line_rate(int vi, const struct tisp_sensor_info *sensor)
{
	struct tisp_line_rate *rate = &line_rate[vi];
	u32 num = sensor->fps >> 16, den = sensor->fps & 0xffff;

	if (!num || !den || !sensor->total_height)
		return;
	if (!strncmp(rate->name, sensor->name, sizeof(rate->name)) &&
	    rate->total_height == sensor->total_height && rate->fps != sensor->fps)
		return;
	strlcpy(rate->name, sensor->name, sizeof(rate->name));
	rate->fps = sensor->fps;
	rate->total_height = sensor->total_height;
	rate->lines = sensor->total_height * num / den;
}

/*
 * The hardware's value of the sensor's bayer: 4 patterns, then 16 with infrared
 * pixels.
 */
#define TISP_BAYER_RGBIR	4

u8 bayer_remap[20] = {
	0, 1, 2, 3, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
};

int tisp_init(int vi, struct tisp_sensor_info *sensor)
{
	struct tisp_sensor_info *info = &tisp_par_info.sensor[vi];
	u32 bayer = sensor->bayer & 0x1f;
	u32 width, height;
	u8 single;		/* the sensor has the ISP for itself */

	memcpy(info, sensor, sizeof(*info));
	memcpy(&sensor_info[vi], sensor, sizeof(sensor_info[vi]));
	tisp_note_line_rate(vi, sensor);
	width = info->width;
	height = info->height;
	single = sensor_info[vi].sensor_num;

	tparams_day[vi] = tisp_tuning_alloc();
	tparams_night[vi] = tisp_tuning_alloc();
	if (!tparams_day[vi] || !tparams_night[vi])
		return -1;

	if (tiziano_load_parameters(vi)) {
		ISP_ERROR("[[ %s:%d ]] no bin file on the system!!!\n", __func__, __LINE__);
		return -1;
	}
	tparamsP[vi] = tparams_day[vi];

	system_reg_write(ISP_FRAME_SIZE, width << 16 | height);
	deir_en[vi] = bayer >= TISP_BAYER_RGBIR;
	if (bayer < ARRAY_SIZE(bayer_remap)) {
		bayer = bayer_remap[bayer];
	} else {		/* was not checked */
		ISP_ERROR("\n [%s:%d] Error Not support this bayer type %d !!!\n",
			  __func__, __LINE__, bayer);
		bayer = 0;
	}
	system_reg_write(ISP_BAYER, bayer);
	system_reg_write(ISP_IR_CTL, 0);
	system_reg_write(ISP_WDR_CTL, 0);

	sensor_init(&sensor_ctrl[vi]);
	tisp_set_csc_version(vi, 0);
	system_reg_write(ISP_TOP_CTL, deir_en[vi] ? 0x1f3 : 0xf3);
	system_reg_write(ISP_IRQ_MASK, 0xf3);

	tisp_top_init(vi);
	if (tisp_ae_init(vi, height, width, sensor->min_integration_time, 0,
			 sensor->min_integration_time_short, 0, single) == -ENOMEM)
		return -1;		/* was not checked, and the AE writes there */
	tisp_awb_init(vi, height, width, single);
	tisp_gib_init(vi, bayer);
	tisp_lsc_init(vi);
	tisp_dmsc_init(vi);
	tisp_gamma_init(vi);
	tisp_ysp_init(vi);
	tisp_mdns_init(vi, width, height);
	tisp_ydns_init(vi);
	tisp_sdns_init(vi);
	tisp_hldc_init(vi);
	tisp_clm_init(vi);
	tisp_dpc_init(vi);
	tisp_bcsh_init(vi);
	tisp_ccm_init(vi);
	tisp_af_init(vi, height, width, single);	/* "single" was not set */
	if (tisp_defog_init(vi, width, height, single) == -ENOMEM)	/* was not checked */
		return -1;
	tisp_csccr_init(vi);
	if (tisp_adr_init(vi, width, height, single) == -ENOMEM)	/* was not checked */
		return -1;
	global_wdr_en[vi] = 0;
	if (tisp_msca_init(vi, width, height))	/* was not checked */
		return -1;

	tisp_ipc_triger();
	/*
	 * The queue is for both sensors: not again while the other one uses it.
	 * (The original lost its events, and the thread that waited for them.)
	 */
	if ((!tisp_is_started(!vi) || !tisp_event_ready(0)) && tisp_event_init(0))
		ISP_ERROR("[[ %s:%d ]] event init failed!!!\n", __func__, __LINE__);
	if (!vi)
		tisp_code_create_tuning_node();

	/* the sensor gives pictures: from now on the updates come */
	tisp_event_set_cb(vi, TISP_EVENT_TGAIN, tisp_long_tgain_update);
	tisp_event_set_cb(vi, TISP_EVENT_AGAIN, tisp_long_again_update);
	tisp_event_set_cb(vi, TISP_EVENT_EV, tisp_long_ev_update);
	tisp_event_set_cb(vi, TISP_EVENT_CT, tisp_ct_update);
	tisp_event_set_cb(vi, TISP_EVENT_AE_IR, tisp_ae_ir_update);

	return 0;
}

void tisp_process_init(void)
{
	int ret = tisp_code_create_tuning_node();

	if (ret)
		ISP_ERROR("[[ %s:%d ]] tisp_code_create_node error %d\n", __func__, __LINE__, ret);
}

void tisp_process_deinit(int vi)
{
	int ret = tisp_event_exit(vi);

	if (ret)
		ISP_ERROR("[[ %s:%d ]] tisp_event_exit error %d\n", __func__, __LINE__, ret);
}

/* nothing to do for these */
void tisp_activate_all(void)
{
}

void tisp_slake_all(void)
{
}

int tisp_function_clear(void)
{
	return 0;
}

void tiziano_reserve_reg_write(void)
{
}

static void tisp_tuning_free(struct tisp_tuning **t)
{
	if (*t) {
		private_vfree(*t);
		*t = NULL;
	}
}

/* May be called without a tisp_init() before: when the module is removed. */
int tisp_deinit(int vi)
{
	/* first, so that the interrupt leaves the sensor's settings alone; was after the modules */
	tisp_msca_deinit(vi);
	tisp_ae_deinit(vi);
	tisp_af_deinit(vi);
	tisp_awb_deinit(vi);
	tisp_adr_deinit(vi);
	tisp_defog_deinit(vi);
	tisp_tuning_free(&tparams_day[vi]);
	tisp_tuning_free(&tparams_night[vi]);
	if (!vi)
		tisp_code_destroy_tuning_node();

	return 0;
}

int tisp_fw_process(void)
{
	tisp_event_process(0);

	return 0;
}

/* The sensor driver changed the sensor's limits, for example with the frame rate. */
void tisp_sync_sensor_attr(u8 vi, const struct tisp_sensor_info *sensor)
{
	struct tisp_sensor_info *info = &sensor_info[vi];
	struct tisp_sensor_ctrl *ctrl = &sensor_ctrl[vi];

	if (!tisp_vi_valid(vi))		/* was not checked */
		return;
	tisp_note_line_rate(vi, sensor);

	info->width = sensor->width;
	info->height = sensor->height;
	info->max_again = tisp_math_exp2(sensor->max_again, 16, 10);
	info->max_dgain = tisp_math_exp2(sensor->max_dgain, 16, 10);
	info->fps = sensor->fps;
	info->reserved1[0] = sensor->reserved1[0];
	info->reserved1[1] = sensor->reserved1[1];
	info->min_integration_time = sensor->min_integration_time;
	info->min_integration_time_native = sensor->min_integration_time_native;
	info->max_integration_time_native = sensor->max_integration_time_native;
	info->integration_time_limit = sensor->integration_time_limit;
	info->total_width = sensor->total_width;
	info->total_height = sensor->total_height;
	info->max_integration_time = sensor->max_integration_time;
	info->integration_time_apply_delay = sensor->integration_time_apply_delay;
	info->again_apply_delay = sensor->again_apply_delay;
	info->dgain_apply_delay = sensor->dgain_apply_delay;
	info->one_line_expr_in_us = sensor->one_line_expr_in_us;
	info->min_integration_time_short = sensor->min_integration_time_short;
	info->max_integration_time_short = sensor->max_integration_time_short;
	info->max_again_short = tisp_math_exp2(sensor->max_again_short, 16, 10);
	info->max_dgain_short = tisp_math_exp2(sensor->max_dgain_short, 16, 10);
	info->reserved5[0] = sensor->reserved5[0];
	info->reserved5[1] = sensor->reserved5[1];
	info->reserved5[2] = sensor->reserved5[2];

	ctrl->max_again = sensor->max_again;
	ctrl->max_dgain = sensor->max_dgain;
	ctrl->integration_time_apply_delay = info->integration_time_apply_delay;
	ctrl->again_apply_delay = info->again_apply_delay;
	ctrl->dgain_apply_delay = info->dgain_apply_delay;
	ctrl->min_integration_time = info->min_integration_time;
	ctrl->max_integration_time = info->max_integration_time;
	ctrl->min_integration_time_short = info->min_integration_time_short;
	ctrl->max_integration_time_short = info->max_integration_time_short;
	ctrl->max_again_short = sensor->max_again_short;

	tisp_ae_par_sensor_trig(vi);
}

/* -------------------------------- events -------------------------------- */

#define TISP_EVENT_QUEUE	80

static DEFINE_SPINLOCK(event_slock);	/* for all queues */

/* times that a queue had no event, or no room for one */
u32 event_empty[TISP_SENSORS];
u32 event_busy[TISP_SENSORS];

static tisp_event_cb cb[TISP_SENSORS][TISP_EVENT_NUM];

static struct {
	struct completion ready;		/* completed once per queued event */
	struct tisp_event event[TISP_EVENT_QUEUE];
	struct list_head queued;
	struct list_head free;
} tevent_info[TISP_SENSORS];

int tisp_event_init(int vi)
{
	int i;

	INIT_LIST_HEAD(&tevent_info[vi].queued);
	INIT_LIST_HEAD(&tevent_info[vi].free);
	for (i = 0; i < TISP_EVENT_QUEUE; i++)
		INIT_LIST_HEAD(&tevent_info[vi].event[i].list);
	for (i = 0; i < TISP_EVENT_QUEUE; i++)
		list_add_tail(&tevent_info[vi].event[i].list, &tevent_info[vi].free);
	init_completion(&tevent_info[vi].ready);
	private_spin_lock_init(&event_slock);

	return 0;
}

int tisp_event_set_cb(int vi, int id, void *func)
{
	cb[vi][id] = func;

	return 0;
}

/* the lists are there from the first tisp_event_init() on, also after a stop */
bool tisp_event_ready(int vi)
{
	return tevent_info[vi].free.next;
}

/* Both sensors' events go to the first queue, which the thread serves. */
int tisp_event_push(u8 vi, struct tisp_event *event)
{
	struct tisp_event *e;
	unsigned long flags;

	__private_spin_lock_irqsave(&event_slock, &flags);
	if (list_empty(&tevent_info[0].free)) {
		event_busy[0]++;
		private_spin_unlock_irqrestore(&event_slock, flags);
		return -1;
	}
	e = list_first_entry(&tevent_info[0].free, struct tisp_event, list);
	list_del(&e->list);
	e->id = event->id;
	e->vi = vi;
	memcpy(e->arg, event->arg, sizeof(e->arg));
	list_add_tail(&e->list, &tevent_info[0].queued);
	private_complete(&tevent_info[0].ready);
	private_spin_unlock_irqrestore(&event_slock, flags);

	return 0;
}

int tisp_event_exit(int vi)
{
	struct tisp_event event = { .id = TISP_EVENT_EXIT };	/* the rest was not initialised */

	/* nobody to wake up, and no lists, before the first tisp_event_init() */
	if (tisp_event_ready(0))
		tisp_event_push(vi, &event);

	return 0;
}

int tisp_event_process(int vi)
{
	struct tisp_event *e;
	unsigned long flags;
	tisp_event_cb func;
	int ret;

	ret = private_wait_for_completion_timeout(&tevent_info[vi].ready, 20);
	if (ret == -ERESTARTSYS) {
		ISP_ERROR("%s,%d: wake up by signal\n", __func__, __LINE__);
		return 0;
	}
	if (!ret)
		return 0;

	__private_spin_lock_irqsave(&event_slock, &flags);
	if (list_empty(&tevent_info[vi].queued)) {
		event_empty[vi]++;
		private_spin_unlock_irqrestore(&event_slock, flags);
		return -1;
	}
	e = list_first_entry(&tevent_info[vi].queued, struct tisp_event, list);
	list_del(&e->list);
	private_spin_unlock_irqrestore(&event_slock, flags);

	func = cb[vi][e->id];
	if (func)
		func(e->vi, e->arg[0], e->arg[1], e->arg[2], e->arg[3]);

	__private_spin_lock_irqsave(&event_slock, &flags);
	list_add_tail(&e->list, &tevent_info[vi].free);
	private_spin_unlock_irqrestore(&event_slock, flags);

	return 0;
}
