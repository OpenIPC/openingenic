/*
 * The T21 ISP firmware's core: start and stop, the tuning files, the output
 * channels and the event queue.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "include/tx-isp-debug.h"
#include "include/txx-funcs.h"
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

struct tisp_sensor_info sensor_info;
struct tisp_sensor_ctrl sensor_ctrl;
struct tisp_info tispinfo;
int deir_en;
int ae_switch;				/* never set: 1 turns TOP_CTL_AE on */
u32 topreg_val = 0x3f00;		/* ISP_TOP_CTL */

/* the parameters that the user's settings scale, as they were tuned */
struct tisp_custom_eff custom_eff;
struct tisp_mdns_ratio mdns_ratio[2];

/* implemented by the modules */
void sensor_init(struct tisp_sensor_ctrl *ctrl);

/* ------------------------------- updates -------------------------------- */

int tisp_again_update(u64 gain)
{
	tisp_gib_gain_interpolation(gain);
	return 0;
}

int tisp_tgain_update(u64 gain)
{
	tisp_dmsc_refresh(gain);
	tisp_sharpen_refresh(gain);
	tisp_sdns_refresh(gain);
	tisp_dpc_refresh(gain);
	tisp_mdns_refresh(gain);
	tisp_lsc_gain_update(gain);
	return 0;
}

int tisp_ev_update(u64 ev)
{
	if (!ev)
		return 0;
	tisp_awb_ev_update(ev);
	tisp_ccm_ev_update(ev);
	tisp_adr_ev_update(ev);
	tisp_defog_ev_update(ev);
	return 0;
}

int tisp_ct_update(u64 ct)
{
	tisp_ccm_ct_update(ct);
	tisp_lsc_ct_update(ct);
	return 0;
}

int tisp_ae_ir_update(u64 ir)
{
	tisp_gib_deir_ir_update(ir);
	return 0;
}

/* ----------------------------- tuning files ----------------------------- */

#define TISP_FILE_VERSION	"1.03"
#define TISP_FILE_FLAG		"header0"

/* A tuning file: this header, then the parameters, for day and for night. */
struct tisp_file_header {
	char version[8];
	char flag[8];
	u32 len;		/* of what the checksum covers */
	u32 crc;
};

static const u32 crc_table[8] = {
	0x00000000, 0x77073096, 0xee0e612c, 0x990951ba, 0x076dc419, 0x706af48f, 0xe963a535, 0x9e6495a3,
};

static u32 tisp_file_crc(const u32 *data, u32 len)
{
	u32 crc = 0;

	for (len /= 4; len; len--, data++)
		crc ^= *data ^ crc_table[(crc ^ *data) & 7];
	return crc;
}

/* Read a whole file into a new buffer. */
static void *tisp_file_read(struct file *filp, loff_t *size)
{
	mm_segment_t fs;
	void *buf;

	*size = i_size_read(filp->f_path.dentry->d_inode);
	buf = *size > INT_MAX ? NULL : private_kmalloc(*size, GFP_KERNEL);
	if (!buf) {
		ISP_ERROR("%s[%d]: Failed to alloc %lld KB buffer!\n", "tiziano_load_parameters",
			  __LINE__, *size >> 10);
		return NULL;
	}
	fs = get_fs();
	set_fs(KERNEL_DS);
	vfs_read(filp, buf, *size, &filp->f_pos);
	set_fs(fs);
	return buf;
}

/* The file's two sets of parameters, if it is a good one. */
static const struct tisp_tuning *tisp_file_check(const void *buf, loff_t size)
{
	const struct tisp_file_header *h = buf;
	const u32 *data = buf + sizeof(*h);

	if (size < sizeof(*h) + 2 * sizeof(struct tisp_tuning)) {	/* was not checked */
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
	if (h->len > size - sizeof(*h) || tisp_file_crc(data, h->len) != h->crc) {
		ISP_ERROR("%s[%d]: Failed to CRC sensor setting!\n", "tiziano_load_parameters",
			  __LINE__);
		return NULL;
	}
	return (const struct tisp_tuning *)data;
}

/* Read the sensor's tuning file; without a good one the built-in parameters stay. */
int tiziano_load_parameters(void)
{
	const struct tisp_tuning *sets;
	char path[64];
	struct file *filp;
	loff_t size;
	void *buf;
	int ret = -1;

	snprintf(path, sizeof(path), "/etc/sensor/%s-t21.bin", sensor_info.name);
	filp = filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_ERROR("ISP: open %s file for isp calibrate read failed\n", path);
		return -1;
	}
	buf = tisp_file_read(filp, &size);
	filp_close(filp, NULL);
	if (!buf)
		return -1;
	sets = tisp_file_check(buf, size);
	if (sets) {
		memcpy(&tparams_day.cur, &sets[0], sizeof(*sets));
		memcpy(&tparams_night.cur, &sets[1], sizeof(*sets));
		ret = 0;
	}
	private_kfree(buf);
	return ret;
}

/* ----------------------------- start and stop --------------------------- */

/* The parameters say which blocks to bypass. */
#define TISP_TOP_BLOCKS		16

u32 tisp_top_bypass(u32 value)
{
	int i;

	for (i = 0; i < TISP_TOP_BLOCKS; i++)
		value = (value & ~(1 << i)) + (tparams.cur.top_bypass[i] << i);
	return value;
}

/* ISP_BAYER for the values of the sensor's bayer; from 4 on it has infrared pixels, too */
#define TISP_BAYER_RGBIR	4
#define TISP_BAYER_NUM		20

static void tisp_bayer_init(u32 bayer)
{
	static const u8 rgb[TISP_BAYER_RGBIR] = { 0, 2, 1, 3 };

	if (bayer < TISP_BAYER_RGBIR) {
		system_reg_write(ISP_BAYER, rgb[bayer]);
		deir_en = 0;
	} else if (bayer < TISP_BAYER_NUM) {
		system_reg_write(ISP_BAYER, bayer - TISP_BAYER_RGBIR + 8);
		deir_en = 1;
	} else {
		ISP_ERROR("%s:%d:Not support this bayer!!!\n", "tisp_init", __LINE__);
	}
}

static void tisp_custom_init(void)
{
	const struct tisp_tparams *set;
	int i;

	memset(&custom_eff, 128, sizeof(custom_eff));
	memset(mdns_ratio, 128, sizeof(mdns_ratio));
	memcpy(custom_eff.ccm_sat_list, tparams_day.cur.ccm_sat_list, sizeof(custom_eff.ccm_sat_list));
	for (i = 0; i < 2; i++) {
		set = i ? &tparams_night : &tparams_day;
#define SAVE(to, from)	memcpy(to, set->cur.from, sizeof(to))
		SAVE(custom_eff.ae[i].at_list, ae_at_list);
		SAVE(custom_eff.ae[i].ev_list, ae_ev_list);
		SAVE(custom_eff.dmsc[i].sp_d_w_stren, dmsc_sp_d_w_stren_array);
		SAVE(custom_eff.dmsc[i].sp_d_b_stren, dmsc_sp_d_b_stren_array);
		SAVE(custom_eff.dmsc[i].sp_ud_w_stren, dmsc_sp_ud_w_stren_array);
		SAVE(custom_eff.dmsc[i].sp_ud_b_stren, dmsc_sp_ud_b_stren_array);
		SAVE(mdns_ratio[i].y_sad_thres, mdsn_y_sad_thres_array);
		SAVE(mdns_ratio[i].y_sta_thres, mdsn_y_sta_thres_array);
		SAVE(mdns_ratio[i].y_pbt_thres, mdsn_y_pbt_thres_array);
		SAVE(mdns_ratio[i].y_ref_wei_max, mdsn_y_ref_wei_max_array);
		SAVE(mdns_ratio[i].y_ref_wei_min, mdsn_y_ref_wei_min_array);
#undef SAVE
	}
}

/* RGB to YUV, limited range BT.601 */
static void tisp_csc_init(void)
{
	static const struct {
		u16 reg;
		u32 value;
	} init[] = {
		{ ISP_CSC_CTL, 31 },
		{ ISP_CSC_IN_OFFSET, 0 },
		{ ISP_CSC_COEF + 0, 0x07596532 },
		{ ISP_CSC_COEF + 4, 0x20054cad },
		{ ISP_CSC_COEF + 8, 0x0536b600 },
		{ ISP_CSC_OUT_OFFSET, 0x8000 },
		{ ISP_CSC_CLIP, 0xff00ff00 },
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(init); i++)
		system_reg_write(init[i].reg, init[i].value);
}

/* a block's statistics: memory for the hardware, in parts */
struct tisp_stat_desc {
	struct tisp_stat_buf *buf;
	u16 size;
	u16 step;		/* between the parts */
	u16 addr_reg;		/* four registers, one per part */
	u16 ctl_reg;
	u16 ctl;
};

static int tisp_stat_alloc(const struct tisp_stat_desc *d)
{
	void *mem = private_kmalloc(d->size, GFP_KERNEL);
	int i;

	if (!mem)
		return -ENOMEM;
	for (i = 0; i < 4; i++)
		system_reg_write(d->addr_reg + i * 4, virt_to_phys(mem) + i * d->step);
	d->buf->count = 4;
	d->buf->vaddr = mem;
	d->buf->paddr = virt_to_phys(mem);
	return 0;
}

/* AE has four more parts, for the histograms. */
#define AE_HIST_OFFSET	0x4000
#define AE_HIST_STEP	0x800
#define AE_HIST_REG	0x073c

static int tisp_stats_init(void)
{
	static const struct tisp_stat_desc desc[] = {
		{ &tispinfo.ae, 0x6000, 0x1000, 0x072c, 0x074c, 0x33 },
		{ &tispinfo.awb, 0x4000, 0x1000, 0x083c, 0x084c, 3 },
		{ &tispinfo.adr, 0x2000, 0x800, 0x0e28, 0x0e38, 3 },
		{ &tispinfo.defog, 0x4000, 0x1000, 0x1464, 0x1460, 3 },
		{ &tispinfo.af, 0x4000, 0x1000, 0x09a8, 0x09b8, 3 },
	};
	int i, j;

	for (i = 0; i < ARRAY_SIZE(desc); i++) {
		if (tisp_stat_alloc(&desc[i]))
			return -ENOMEM;
		if (desc[i].buf == &tispinfo.ae) {
			tispinfo.ae_hist.count = 4;
			tispinfo.ae_hist.vaddr = tispinfo.ae.vaddr + AE_HIST_OFFSET;
			tispinfo.ae_hist.paddr = tispinfo.ae.paddr + AE_HIST_OFFSET;
			for (j = 0; j < 4; j++)
				system_reg_write(AE_HIST_REG + j * 4,
						 tispinfo.ae_hist.paddr + j * AE_HIST_STEP);
		}
		system_reg_write(desc[i].ctl_reg, desc[i].ctl);
	}
	return 0;
}

int tisp_init(struct tisp_sensor_info *sensor)
{
	u32 width, height;
	int ret;

	memset(&tispinfo, 0, sizeof(tispinfo));
	memcpy(&sensor_info, sensor, sizeof(sensor_info));

	if (tiziano_load_parameters())
		ISP_ERROR("no bin file on the system!!!\n");
	memcpy(&tparams, &tparams_day, sizeof(tparams));
	tisp_custom_init();

	width = sensor->width;
	height = sensor->height;
	system_reg_write(ISP_FRAME_SIZE, width << 16 | height);
	tispinfo.width = width;
	tispinfo.height = height;

	tisp_bayer_init(sensor->bayer);
	if (deir_en == 1)
		topreg_val |= TOP_CTL_RGBIR;
	if (ae_switch == 1)
		topreg_val |= TOP_CTL_AE;
	system_reg_write(ISP_TOP_CTL, topreg_val);

	sensor_init(&sensor_ctrl);
	tisp_csc_init();
	system_reg_write(0x2010, 1);
	system_reg_write(0x2080, 1);
	system_reg_write(ISP_TOP_BYPASS, tisp_top_bypass(0xe110));
	system_reg_write(ISP_IR_CTL, 0x200000);

	if (tisp_stats_init())
		return -1;

	tiziano_ae_init(tispinfo.height, tispinfo.width, sensor->min_integration_time);
	tiziano_awb_init(tispinfo.height, tispinfo.width);
	tiziano_gamma_init();
	tiziano_gib_init();
	tiziano_lsc_init();
	tiziano_ccm_init();
	tiziano_dmsc_init();
	tiziano_sharpen_init();
	tiziano_sdns_init();
	tiziano_mdns_init(width, height);
	tiziano_clm_init();
	tiziano_dpc_init();
	tiziano_hldc_init();
	tiziano_defog_init(width, height);
	tiziano_adr_init(width, height);
	tiziano_af_init(height, width);

	system_reg_write(ISP_RUN_MODE, 0x10);
	system_reg_write(ISP_START, 1);

	tisp_event_init();
	tisp_event_set_cb(TISP_EVENT_TGAIN, tisp_tgain_update);
	tisp_event_set_cb(TISP_EVENT_AGAIN, tisp_again_update);
	tisp_event_set_cb(TISP_EVENT_EV, tisp_ev_update);
	tisp_event_set_cb(TISP_EVENT_CT, tisp_ct_update);
	tisp_event_set_cb(TISP_EVENT_AE_IR, tisp_ae_ir_update);

	ret = tisp_param_operate_init();
	if (ret)
		ISP_ERROR("%s,%d: tisp_param_operate_init error %d\n", __func__, __LINE__, ret);
	return 0;
}

static void tisp_stat_free(struct tisp_stat_buf *buf)
{
	if (buf->vaddr) {
		private_kfree(buf->vaddr);
		buf->vaddr = NULL;
	}
}

/* May be called without a tisp_init() before: when the module is removed. */
int tisp_deinit(void)
{
	int ret;

	ret = tisp_param_operate_deinit();
	if (ret)
		ISP_ERROR("%s,%d: tisp_param_operate_deinit error %d\n", __func__, __LINE__, ret);
	ret = tisp_event_exit();
	if (ret)
		ISP_ERROR("%s,%d: tisp_event_exit error %d\n", __func__, __LINE__, ret);

	tisp_stat_free(&tispinfo.ae);
	tisp_stat_free(&tispinfo.awb);
	tisp_stat_free(&tispinfo.adr);
	tisp_stat_free(&tispinfo.defog);
	tisp_stat_free(&tispinfo.af);
	return 0;
}

int tisp_fw_process(void)
{
	tisp_event_process();
	return 0;
}

/* ---------------------------- output channels --------------------------- */

static u32 ch_en_value;	/* the channels that tisp_channel_stop_save() stopped */

int tisp_channel_start(int channel)
{
	u32 value;

	value = system_reg_read(ISP_MSCA_CH_EN);
	system_reg_write(ISP_MSCA_CH_EN, value | MSCA_CH_ON(channel));

	value = system_reg_read(ISP_MSCA_DMAOUT_ARB);
	if (MSCA_CH_ON(channel) & MSCA_CH_ALL)
		value |= MSCA_ARB_CH(channel);
	system_reg_write(ISP_MSCA_DMAOUT_ARB, value);
	return 0;
}

int tisp_channel_start_restore(void)
{
	system_reg_write(ISP_MSCA_CH_EN, system_reg_read(ISP_MSCA_CH_EN) | ch_en_value);
	return 0;
}

/* Wait until the channels are idle; 0 if that takes too long. */
static int tisp_channel_wait(u32 channels)
{
	int timeout = 3001;	/* ms */
	u32 busy;

	do {
		busy = system_reg_read(ISP_MSCA_CH_STAT) & channels;
		msleep(1);
		if (!--timeout)
			return 0;
	} while (busy);
	return 1;
}

int tisp_channel_stop(int channel)
{
	u32 bit = MSCA_CH_ON(channel);

	system_reg_write(ISP_MSCA_CH_EN, system_reg_read(ISP_MSCA_CH_EN) & ~bit);
	if (!tisp_channel_wait(bit))
		ISP_ERROR("error(%s,%d): wait ch%d stop too long\n", __func__, __LINE__, channel);
	return 0;
}

int tisp_channel_stop_save(void)
{
	u32 value = system_reg_read(ISP_MSCA_CH_EN);

	ch_en_value = value & MSCA_CH_ALL;
	system_reg_write(ISP_MSCA_CH_EN, value & ~MSCA_CH_ALL);
	if (!tisp_channel_wait(MSCA_CH_ALL))
		ISP_ERROR("error(%s,%d): wait all channel stop too long\n", __func__, __LINE__);
	return 0;
}

static void tisp_channel_size_set(int channel, const struct tisp_channel_attr *attr)
{
	system_reg_write(ISP_CH(channel, ISP_CH_RSZ_OSIZE), attr->scaler_width << 16 | attr->scaler_height);
	system_reg_write(ISP_CH(channel, ISP_CH_RSZ_STEP),
			 (tispinfo.width << 9) / attr->scaler_width << 16 |
			 ((tispinfo.height << 9) / attr->scaler_height & 0xffff));
	system_reg_write(ISP_CH(channel, ISP_CH_CROP_SIZE), attr->crop_width << 16 | attr->crop_height);
	system_reg_write(ISP_CH(channel, ISP_CH_CROP_POS), attr->crop_x << 16 | attr->crop_y);
}

/* The new size of a channel whose buffers stay as they are. */
int tisp_channel_attr_set_crop_scaler(int channel, const struct tisp_channel_attr *attr)
{
	tisp_channel_size_set(channel, attr);
	system_reg_write(ISP_MSCA_DMAOUT_ARB, system_reg_read(ISP_MSCA_DMAOUT_ARB) |
			 MSCA_ARB_CH(0) | MSCA_ARB_CH(1) | MSCA_ARB_CH(2));
	return 0;
}

int tisp_channel_attr_set(int channel, const struct tisp_channel_attr *attr)
{
	tisp_channel_size_set(channel, attr);
	system_reg_write(ISP_CH(channel, ISP_CH_DMAOUT_Y_STRIDE), attr->crop_width);
	system_reg_write(ISP_CH(channel, ISP_CH_DMAOUT_UV_STRIDE), attr->crop_width);
	return 0;
}

/* -------------------------------- events -------------------------------- */

#define TISP_EVENT_QUEUE	20

static struct {
	struct completion ready;		/* completed once per queued event */
	struct tisp_event event[TISP_EVENT_QUEUE];
	struct list_head queued;
	struct list_head free;
} tevent_info;

static void *cb[TISP_EVENT_NUM];

int tisp_event_init(void)
{
	int i;

	INIT_LIST_HEAD(&tevent_info.queued);
	INIT_LIST_HEAD(&tevent_info.free);
	for (i = 0; i < TISP_EVENT_QUEUE; i++)
		list_add_tail(&tevent_info.event[i].list, &tevent_info.free);
	init_completion(&tevent_info.ready);
	return 0;
}

int tisp_event_set_cb(int id, void *func)
{
	cb[id] = func;
	return 0;
}

int tisp_event_push(struct tisp_event *event)
{
	struct tisp_event *e;
	unsigned long flags;

	local_irq_save(flags);
	if (list_empty(&tevent_info.free)) {
		ISP_WARNING("%s,%d: event free empty error\n", __func__, __LINE__);
		local_irq_restore(flags);
		return -1;
	}
	e = list_first_entry(&tevent_info.free, struct tisp_event, list);
	list_del(&e->list);
	e->id = event->id;
	memcpy(e->arg, event->arg, sizeof(e->arg));
	list_add_tail(&e->list, &tevent_info.queued);
	private_complete(&tevent_info.ready);
	local_irq_restore(flags);
	return 0;
}

int tisp_event_exit(void)
{
	struct tisp_event event = { .id = TISP_EVENT_EXIT };	/* was not initialised */

	/* nobody to wake up, and no lists, before the first tisp_event_init() */
	if (tevent_info.free.next)
		tisp_event_push(&event);
	return 0;
}

int tisp_event_process(void)
{
	struct tisp_event *e;
	unsigned long flags;
	tisp_event_cb func;
	int ret;

	ret = private_wait_for_completion_timeout(&tevent_info.ready, 20);
	if (ret == -ERESTARTSYS) {
		ISP_ERROR("%s,%d: wake up by signal\n", __func__, __LINE__);
		return 0;
	}
	if (!ret)
		return 0;

	local_irq_save(flags);
	if (list_empty(&tevent_info.queued)) {
		ISP_ERROR("%s,%d: error\n", __func__, __LINE__);
		local_irq_restore(flags);
		return -1;
	}
	e = list_first_entry(&tevent_info.queued, struct tisp_event, list);
	list_del(&e->list);
	func = cb[e->id];
	if (func)
		func(e->arg[0], e->arg[1], e->arg[2], e->arg[3]);
	list_add_tail(&e->list, &tevent_info.free);
	local_irq_restore(flags);
	return 0;
}
