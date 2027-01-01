/*
 * The T31 ISP firmware's core: start and stop, the tuning files, the output
 * channels and the event queue.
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

struct tisp_sensor_info sensor_info;
struct tisp_sensor_ctrl sensor_ctrl;
struct tisp_info tispinfo;
struct tisp_channel_attr ds0_attr, ds1_attr, ds2_attr;
unsigned int msca_ch_en = 0xffffffff;
unsigned int msca_dmaout_arb = 0xffffffff;
int deir_en;

struct tisp_tuning *tparams_day;
struct tisp_tuning *tparams_night;
struct tisp_tuning *tparams_cust;

/* implemented by the modules */
void sensor_init(struct tisp_sensor_ctrl *ctrl);

/* ------------------------------- updates -------------------------------- */

int tisp_again_update(void)
{
	return 0;
}

int tisp_tgain_update(u64 gain)
{
	tisp_gib_gain_interpolation(gain);
	tisp_gb_blc_again_interp(gain, 0);
	tisp_dmsc_refresh(gain);
	tisp_sharpen_refresh(gain);
	tisp_sdns_refresh(gain);
	tisp_dpc_refresh(gain);
	tisp_lsc_gain_update(gain);
	tisp_ydns_gain_update(gain);
	tisp_rdns_gain_update(gain);
	tisp_mdns_refresh(gain);
	return 0;
}

static u64 ev_last;

int tisp_ev_update(u64 ev)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (ev != ev_last) {
		tisp_awb_ev_update(ev);
		tisp_ccm_ev_update(ev);
		if (!(bypass & TOP_BYPASS_ADR))
			tisp_adr_ev_update(ev);
		if (!(bypass & TOP_BYPASS_DEFOG))
			tisp_defog_ev_update(ev);
		tisp_bcsh_ev_update(ev);
		if (!(bypass & TOP_BYPASS_WDR))
			tisp_wdr_ev_update(ev);
	}
	ev_last = ev;
	return 0;
}

int tisp_ct_update(u64 ct)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (!(bypass & TOP_BYPASS_CCM))
		tisp_ccm_ct_update(ct);
	if (!(bypass & TOP_BYPASS_LSC))
		tisp_lsc_ct_update(ct);
	if (!(bypass & TOP_BYPASS_BCSH))
		tisp_bcsh_ct_update(ct);
	return 0;
}

int tisp_ae_ir_update(u64 ir)
{
	tisp_gib_deir_ir_update(ir);
	return 0;
}

int ip_done_interrupt_static(void)
{
	if (!(system_reg_read(ISP_TOP_BYPASS) & TOP_BYPASS_LSC))
		tisp_lsc_write_lut_datas();
	return 2;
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

/* Read a whole file of up to max bytes (0: any size) into a new buffer, and close it. */
static void *tisp_file_read(struct file *filp, loff_t *size, loff_t max)
{
	mm_segment_t fs;
	void *buf;

	*size = i_size_read(filp->f_dentry->d_inode);
	if (max && *size > max) {
		ISP_ERROR("The size of cust file has been modify!\n");
		private_filp_close(filp, NULL);
		return NULL;
	}
	buf = *size > INT_MAX ? NULL : private_vmalloc(*size);
	if (!buf) {
		ISP_ERROR("%s[%d]: Failed to alloc %lld KB buffer!\n", "tiziano_load_parameters",
			  __LINE__, *size >> 10);
		private_filp_close(filp, NULL);
		return NULL;
	}
	fs = private_get_fs();
	private_set_fs(KERNEL_DS);
	private_vfs_read(filp, buf, *size, &filp->f_pos);
	private_filp_close(filp, NULL);
	private_set_fs(fs);
	return buf;
}

/* The file's parameters, if it is a good one with at least "sets" sets. */
static void *tisp_file_check(void *buf, loff_t size, int sets, const char *cust)
{
	const struct tisp_file_header *h = buf;
	const u32 *data = buf + sizeof(*h);

	if (size < sizeof(*h) + sets * sizeof(struct tisp_tuning)) {	/* was not checked */
		ISP_ERROR("The size of file has been modify!\n");
		return NULL;
	}
	if (strncmp(TISP_FILE_VERSION, h->version, sizeof(h->version))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The version of %sbin doesn't match with driver! ####\n", cust);
		ISP_ERROR("#### The version of %sbin is %.8s, the driver is %s ####\n", cust,
			  h->version, TISP_FILE_VERSION);
		ISP_ERROR("####################################################################\n");
		return NULL;
	}
	if (strncmp(TISP_FILE_FLAG, h->flag, sizeof(h->flag))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The first flag of %sbin doesn't match with driver! ####\n", cust);
		ISP_ERROR("####################################################################\n");
		return NULL;
	}
	/* the length was not checked */
	if (h->len > size - sizeof(*h) || tisp_file_crc(data, h->len) != h->crc) {
		ISP_ERROR("%s[%d]: Failed to CRC sensor %ssetting!\n", "tiziano_load_parameters",
			  __LINE__, cust);
		return NULL;
	}
	return (void *)data;
}

/*
 * Read the sensor's tuning file, and the one for the custom mode if there is
 * one. Both must be good, or tisp_init() uses the built-in parameters.
 */
int tiziano_load_parameters(char *name)
{
	struct tisp_tuning *sets;
	char path[64];
	struct file *filp;
	loff_t size;
	void *buf;

	snprintf(path, sizeof(path), "%s", name);	/* was sprintf(path, name) */
	filp = private_filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_ERROR("ISP: open %s file for isp calibrate read failed\n", path);
		return -1;
	}
	buf = tisp_file_read(filp, &size, 0);
	if (!buf)
		return -1;
	sets = tisp_file_check(buf, size, 2, "");
	if (!sets)
		goto err;
	memcpy(tparams_day, &sets[0], sizeof(*sets));
	memcpy(tparams_night, &sets[1], sizeof(*sets));
	private_vfree(buf);

	snprintf(path, sizeof(path), "/etc/sensor/%s-cust-t31.bin", sensor_info.name);
	filp = private_filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_INFO("ISP: no %s for cust mode isp calibrate\n", path);
		return 0;
	}
	/* the original read it into the first file's buffer */
	buf = tisp_file_read(filp, &size, size);
	if (!buf)
		return -1;
	sets = tisp_file_check(buf, size, 1, "cust ");
	if (!sets)
		goto err;
	tparams_cust = private_vmalloc(sizeof(*tparams_cust));
	if (!tparams_cust)
		goto err;
	memcpy(tparams_cust, sets, sizeof(*tparams_cust));
	private_vfree(buf);
	return 0;

err:
	private_vfree(buf);	/* the errors' buffers were lost, or given to kfree() */
	return -1;
}

/* Turn off what the temporal noise reduction needs buffers for. */
static void tisp_save_memory(struct tisp_tuning *t)
{
	t->mdns_ass_enable_array[0] = 0;
	t->mdns_sta_group_num_array[0] = 1;
	t->mdns_psn_enable_array[0] = 0;
	t->mdns_bgm_enable_array[0] = 0;
	memset(t->mdns_y_con_thres_array, 0, sizeof(t->mdns_y_con_thres_array));
}

/* ----------------------------- start and stop --------------------------- */

/* The parameters say which blocks to bypass. */
u32 tisp_top_bypass(u32 value)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(tparams.cur.top_bypass); i++)
		value = (value & ~(1 << i)) + (tparams.cur.top_bypass[i] << i);
	return value;
}

/* ISP_BAYER for the values of the sensor's bayer; none for the last */
#define TISP_BAYER_RGBIR	4	/* from here on it has infrared pixels */
#define TISP_BAYER_KEEP		20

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

/* The AE blocks have a second set of four parts for the histograms. */
#define AE_HIST_OFFSET	0x4000
#define AE_HIST_STEP	0x800

static int tisp_ae_stat_alloc(struct tisp_stat_buf *zone, struct tisp_stat_buf *hist, u32 reg)
{
	struct tisp_stat_desc d = { zone, 0x6000, 0x1000, reg };
	int i;

	if (tisp_stat_alloc(&d))
		return -ENOMEM;
	hist->count = 4;
	hist->vaddr = zone->vaddr + AE_HIST_OFFSET;
	hist->paddr = zone->paddr + AE_HIST_OFFSET;
	for (i = 0; i < 4; i++)
		system_reg_write(reg + 0x10 + i * 4, hist->paddr + i * AE_HIST_STEP);
	system_reg_write(reg + 0x20, 0x33);
	return 0;
}

static int tisp_stats_init(void)
{
	static const struct tisp_stat_desc desc[] = {
		{ &tispinfo.awb, 0x4000, 0x1000, 0xb03c, 0xb04c, 3 },
		{ &tispinfo.adr, 0x4000, 0x1000, 0x4494, 0x4490, 3 },
		{ &tispinfo.defog, 0x4000, 0x1000, 0x5b84, 0x5b80, 3 },
		{ &tispinfo.af, 0x4000, 0x1000, 0xb8a8, 0xb8b8, 3 },
	};
	static const struct tisp_stat_desc wdr = { &tispinfo.wdr, 0x8000, 0x2000, 0x2010, 0x2024, 3 };
	int i;

	if (tisp_ae_stat_alloc(&tispinfo.ae0, &tispinfo.ae0_hist, 0xa02c) ||
	    tisp_ae_stat_alloc(&tispinfo.ae1, &tispinfo.ae1_hist, 0xa82c))
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(desc); i++) {
		if (tisp_stat_alloc(&desc[i]))
			return -ENOMEM;
		system_reg_write(desc[i].ctl_reg, desc[i].ctl);
	}
	if (tisp_stat_alloc(&wdr))
		return -ENOMEM;
	system_reg_write(0x2020, 0x400);
	system_reg_write(wdr.ctl_reg, wdr.ctl);
	return 0;
}

/* the lines per second that the sensor sends, blanking included */
static struct {
	char name[16];
	u32 fps;
	u32 total_height;
	u32 lines;
} line_rate;

/*
 * A new rate changes the height of the sensor driver's frame, in data that stays
 * after the stream.  The next start sets the rate back to the first one, but not
 * the height.  Such a pair is wrong: a new rate with the old height.  The lines
 * per second are then what they were.
 */
static void tisp_note_line_rate(const struct tisp_sensor_info *sensor)
{
	u32 num = sensor->fps >> 16, den = sensor->fps & 0xffff;

	if (!num || !den || !sensor->total_height)
		return;
	if (!strncmp(line_rate.name, sensor->name, sizeof(line_rate.name)) &&
	    line_rate.total_height == sensor->total_height && line_rate.fps != sensor->fps)
		return;
	strlcpy(line_rate.name, sensor->name, sizeof(line_rate.name));
	line_rate.fps = sensor->fps;
	line_rate.total_height = sensor->total_height;
	line_rate.lines = sensor->total_height * num / den;
}

int tisp_init(struct tisp_sensor_info *sensor, char *path)
{
	u32 width, height, value;
	int wdr, ret;

	memset(&tispinfo, 0, sizeof(tispinfo));
	memset(&ds0_attr, 0, sizeof(ds0_attr));
	memset(&ds1_attr, 0, sizeof(ds1_attr));
	memset(&ds2_attr, 0, sizeof(ds2_attr));
	memcpy(&sensor_info, sensor, sizeof(sensor_info));
	tisp_note_line_rate(sensor);

	tparams_day = private_vmalloc(sizeof(*tparams_day));
	tparams_night = private_vmalloc(sizeof(*tparams_night));
	if (!tparams_day || !tparams_night)	/* was not checked */
		return -1;
	memset(tparams_day, 0, sizeof(*tparams_day));
	memset(tparams_night, 0, sizeof(*tparams_night));

	if (!strlen(path))
		snprintf(path, 64, "/etc/sensor/%s-t31.bin", sensor_info.name);
	ret = tiziano_load_parameters(path);
	if (isp_memopt == 1) {
		tisp_save_memory(tparams_day);
		tisp_save_memory(tparams_night);
		if (tparams_cust)
			tisp_save_memory(tparams_cust);
	}
	if (ret)
		ISP_ERROR("no bin file on the system!!!\n");
	else
		memcpy(&tparams.cur, tparams_day, sizeof(tparams.cur));

	width = sensor->width;
	height = sensor->height;
	system_reg_write(ISP_FRAME_SIZE, width << 16 | height);
	tispinfo.width = width;
	tispinfo.height = height;

	if (sensor->bayer < TISP_BAYER_RGBIR) {
		system_reg_write(ISP_BAYER, sensor->bayer);
		deir_en = 0;
	} else if (sensor->bayer < TISP_BAYER_KEEP) {
		system_reg_write(ISP_BAYER, sensor->bayer - TISP_BAYER_RGBIR + 8);
		deir_en = 1;
	} else if (sensor->bayer == TISP_BAYER_KEEP) {
		deir_en = 1;
	} else {
		ISP_ERROR("%s:%d:Not support this bayer!!!\n", __func__, __LINE__);
	}
	system_reg_write(ISP_IR_CTL, deir_en == 1 ? 0x10003f00 : 0x3f00);

	sensor_init(&sensor_ctrl);
	tisp_set_csc_version(0);

	value = 0x8077efff;
	ISP_INFO("IP INIT ByPass : %08x\n", value);
	value = tisp_top_bypass(value);
	ISP_INFO("%s:%d::top bypass is 0x%x\n", __func__, __LINE__, value);
	wdr = sensor_info.wdr_en;
	if (wdr == 1)
		value = (value & 0xa1ffdf76) | 0x00880002;
	else
		value = (value & 0xb577fffd) | 0x34000009;
	system_reg_write(ISP_TOP_BYPASS, value);
	ISP_INFO("%s:%d::sensor info wdr en is %d,top bypass is 0x%x\n", __func__, __LINE__, wdr, value);
	system_reg_write(ISP_IRQ_MASK, 0xffffffff);
	system_reg_write(ISP_TOP_CTL, wdr == 1 ? 0x33f : 0x133);

	if (tisp_stats_init())
		return -1;
	ISP_INFO("[%s,%d] sensor info: it min %d, it max %d,total width %d,total height %d, it max short %d,it min short %d\n",
		 __func__, __LINE__, sensor_info.min_integration_time, sensor_info.max_integration_time,
		 sensor_info.total_width, sensor_info.total_height,
		 sensor_info.max_integration_time_short, sensor_info.min_integration_time_short);

	tiziano_ae_init(tispinfo.height, tispinfo.width, sensor->min_integration_time, 0,
			sensor->min_integration_time_short, 0);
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
	tiziano_bcsh_init();
	tiziano_ydns_init();
	tiziano_rdns_init();
	if (sensor_info.wdr_en == 1) {
		tiziano_wdr_init(width, height);
		tisp_gb_init();
		tisp_dpc_wdr_en(1);
		tisp_lsc_wdr_en(1);
		tisp_gamma_wdr_en(1);
		tisp_sharpen_wdr_en(1);
		tisp_ccm_wdr_en(1);
		tisp_bcsh_wdr_en(1);
		tisp_rdns_wdr_en(1);
		tisp_adr_wdr_en(1);
		tisp_defog_wdr_en(1);
		tisp_mdns_wdr_en(1);
		tisp_dmsc_wdr_en(1);
		tisp_ae_wdr_en(1);
		tisp_sdns_wdr_en(1);
	}

	value = sensor_info.wdr_en ? 0x10 : 0x1c;
	if (sensor->bayer == TISP_BAYER_KEEP)
		value |= 2;
	system_reg_write(ISP_RUN_MODE, value);
	system_reg_write(ISP_IR_CTL, 8);
	system_reg_write(ISP_START, 1);

	tisp_event_init();
	tisp_event_set_cb(TISP_EVENT_TGAIN, tisp_tgain_update);
	tisp_event_set_cb(TISP_EVENT_AGAIN, tisp_again_update);
	tisp_event_set_cb(TISP_EVENT_EV, tisp_ev_update);
	tisp_event_set_cb(TISP_EVENT_CT, tisp_ct_update);
	tisp_event_set_cb(TISP_EVENT_AE_IR, tisp_ae_ir_update);
	system_irq_func_set(13, ip_done_interrupt_static);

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

/*
 * The parameter sets, the masks and the netlink reply are there from
 * tisp_init() to tisp_deinit().  A program may have its files open before and
 * after that, and may be in the middle of a setting when another one stops the
 * ISP: who uses them from a program holds this, and looks if they are there.
 * The interrupt does not: it is off before tisp_deinit().
 */
DEFINE_MUTEX(tisp_mem_lock);

static void tisp_tuning_free(struct tisp_tuning **t)
{
	if (*t) {
		private_vfree(*t);
		*t = NULL;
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

	tisp_stat_free(&tispinfo.ae0);
	tisp_stat_free(&tispinfo.ae1);
	tisp_stat_free(&tispinfo.awb);
	tisp_stat_free(&tispinfo.adr);
	tisp_stat_free(&tispinfo.defog);
	tisp_stat_free(&tispinfo.af);
	tisp_stat_free(&tispinfo.wdr);
	private_mutex_lock(&tisp_mem_lock);
	tisp_tuning_free(&tparams_day);
	tisp_tuning_free(&tparams_night);
	tisp_tuning_free(&tparams_cust);
	tisp_deinit_free();
	private_mutex_unlock(&tisp_mem_lock);
	return 0;
}

int tisp_fw_process(void)
{
	tisp_event_process();
	return 0;
}

/* The sensor driver changed the sensor's limits, for example with the frame rate. */
int tiziano_sync_sensor_attr(struct tisp_sensor_info *sensor)
{
	struct tisp_sensor_info *info = &sensor_info;

	tisp_note_line_rate(sensor);
	info->width = sensor->width;
	info->height = sensor->height;
	info->max_again = tisp_math_exp2(sensor->max_again, 16, 10);
	info->max_dgain = tisp_math_exp2(sensor->max_dgain, 16, 10);
	info->fps = sensor->fps;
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

	/* keep a lower limit that the user set */
	if (!tisp_ae_ctrls.max_again || tisp_ae_ctrls.max_again == info->max_again)
		tisp_ae_ctrls.max_again = info->max_again;
	tisp_ae_ctrls.max_dgain = info->max_dgain;
	tisp_ae_ctrls.max_again_short = info->max_again_short;
	tisp_ae_ctrls.max_integration_time_short = info->max_integration_time_short;
	tisp_ae_ctrls.min_integration_time = info->min_integration_time;
	tisp_ae_ctrls.min_integration_time_short = info->min_integration_time_short;
	tisp_ae_ctrls.max_integration_time = info->max_integration_time;

	sensor_ctrl.max_again = sensor->max_again;
	sensor_ctrl.max_dgain = sensor->max_dgain;
	sensor_ctrl.min_integration_time = info->min_integration_time;
	sensor_ctrl.max_integration_time = info->max_integration_time;
	sensor_ctrl.integration_time_apply_delay = info->integration_time_apply_delay;
	sensor_ctrl.again_apply_delay = info->again_apply_delay;
	sensor_ctrl.dgain_apply_delay = info->dgain_apply_delay;
	sensor_ctrl.min_integration_time_short = info->min_integration_time_short;
	sensor_ctrl.max_integration_time_short = info->max_integration_time_short;
	sensor_ctrl.max_again_short = sensor->max_again_short;
	return 0;
}

/* ---------------------------- output channels --------------------------- */

static struct tisp_channel_attr *tisp_channel_attr(int channel)
{
	switch (channel) {
	case 0:
		return &ds0_attr;
	case 1:
		return &ds1_attr;
	case 2:
		return &ds2_attr;
	}
	return NULL;
}

int tisp_channel_start(int channel)
{
	const struct tisp_channel_attr *attr = tisp_channel_attr(channel);
	u32 width, height, coef;
	int i;

	if (!attr) {
		ISP_ERROR("can not support this chanel!!!!\n");
		return -1;	/* it went on with a pointer that was not set */
	}
	if (msca_ch_en == 0xffffffff)
		msca_ch_en = 0;
	msca_ch_en |= MSCA_CH_ON(channel);
	if (msca_dmaout_arb == 0xffffffff)
		msca_dmaout_arb = 0;
	msca_dmaout_arb |= 0xe;
	system_reg_write(ISP_MSCA_DMAOUT_ARB, msca_dmaout_arb);

	/* a scaler that divides by more than two needs its low pass filter */
	if (attr->fcrop_enable == 1) {
		width = ds0_attr.fcrop_width;
		height = ds0_attr.fcrop_height;
	} else {
		width = tispinfo.width;
		height = tispinfo.height;
	}
	if (attr->scaler_width * 2 < width || attr->scaler_height * 2 < height) {
		for (i = 0; i < 4; i++)
			system_reg_write(ISP_CH(channel, ISP_CH_RSZ_COEF) + i * 4, 0x40080);
		msca_ch_en |= MSCA_CH_COEF(channel);
	} else {
		for (i = 0; i < 4; i++) {
			coef = i & 1 ? 0 : 0x200;
			system_reg_write(ISP_CH(channel, ISP_CH_RSZ_COEF) + i * 4, coef);
		}
		msca_ch_en &= ~MSCA_CH_COEF(channel);
	}
	msca_ch_en |= MSCA_UPDATE;
	system_reg_write(ISP_MSCA_CH_EN, msca_ch_en);

	ISP_INFO("chax is %d,reg value: src size is 0x%x,src pog is 0x%x,dmaout y stri is 0x%x,uv stri is 0x%x,crop opos is 0x%x,crop size is 0x%x,rse step is 0x%x,rsz osize is 0x%x,input width is %d,height is %d,scaler width is %d,height is %d\n",
		 channel, system_reg_read(ISP_MSCA_FCROP_SIZE), system_reg_read(ISP_MSCA_FCROP_POS),
		 system_reg_read(ISP_CH(channel, ISP_CH_DMAOUT_Y_STRIDE)),
		 system_reg_read(ISP_CH(channel, ISP_CH_DMAOUT_UV_STRIDE)),
		 system_reg_read(ISP_CH(channel, ISP_CH_CROP_POS)),
		 system_reg_read(ISP_CH(channel, ISP_CH_CROP_SIZE)),
		 system_reg_read(ISP_CH(channel, ISP_CH_RSZ_STEP)),
		 system_reg_read(ISP_CH(channel, ISP_CH_RSZ_OSIZE)),
		 width, height, attr->scaler_width, attr->scaler_height);
	return 0;
}

int tisp_channel_stop(int channel)
{
	u32 bit = MSCA_CH_ON(channel);
	int timeout = 3001;	/* ms */
	u32 busy;

	if (msca_ch_en == 0xffffffff)
		msca_ch_en = 0;
	msca_ch_en &= ~bit;
	system_reg_write(ISP_MSCA_CH_EN, msca_ch_en);
	do {
		busy = system_reg_read(ISP_MSCA_CH_STAT) & bit;
		private_msleep(1);
		if (!--timeout) {
			ISP_ERROR("error(%s,%d): wait ch%d stop too long\n", __func__, __LINE__, channel);
			break;
		}
	} while (busy);
	return 0;
}

int tisp_channel_fifo_clear(int channel)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(ISP_CH(channel, ISP_CH_FIFO_CLEAR) + i * 4, 1);
	return 0;
}

/* from a check of the front crop until what was checked is set: the channels share it */
DEFINE_MUTEX(tisp_fcrop_mlock);

/*
 * Can the scalers make their pictures of a front crop?  @channel is to have the
 * size width x height, the others keep theirs; -1: all keep theirs.
 *
 * To enlarge, they have to give more lines than come in.  With more pixels per
 * line of the sensor than the ISP has clocks they do not follow: overflow in
 * each picture, and no channel gets one any more until the next boot.  The
 * channels share the clocks.  Measured with 1920x1080 and 640x360 together at
 * nominally 2963 clocks: 2909 pixels work, 3047 do not; at twice that 4266 do.
 * How much is enlarged does not matter: 640x360 and 320x184 together work from
 * a crop of 78x44, more than eight times, with 6574 pixels at 5927 clocks.  So
 * for small channels the limit is a little too low.
 */
bool tisp_fcrop_fits(u32 fcrop_width, u32 fcrop_height, int channel, u32 width, u32 height)
{
	u32 on = msca_ch_en == 0xffffffff ? 0 : msca_ch_en;
	u32 pixels = 0, clk, clocks, w, h;
	bool enlarge = false;
	int ch;

	if (!fcrop_width || !fcrop_height)
		return false;
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		if (ch == channel) {
			w = width;
			h = height;
		} else if (on & MSCA_CH_ON(ch)) {
			w = tisp_channel_attr(ch)->scaler_width;
			h = tisp_channel_attr(ch)->scaler_height;
		} else {
			continue;
		}
		/* more than the registers hold, or a step of 0; the sum below fits, too */
		if (w > 0x7fff || h > 0x7fff || w > fcrop_width << 9 || h > fcrop_height << 9)
			return false;
		if (w > fcrop_width || h > fcrop_height)
			enlarge = true;
		pixels += w * h;
	}
	if (!enlarge)
		return true;
	if (!line_rate.lines)
		return true;
	clk = ispcore_clk_rate();
	clocks = clk / line_rate.lines;
	pixels /= fcrop_height;
	if (clocks && pixels >= clocks) {
		ISP_WARNING("fcrop %ux%u: %u pixels per line, %u clocks: %u Hz, %u lines/s (%u/%u fps x %u)\n",
			    fcrop_width, fcrop_height, pixels, clocks, clk, line_rate.lines,
			    line_rate.fps >> 16, line_rate.fps & 0xffff, line_rate.total_height);
		return false;
	}
	return true;
}

/* channel 0 brings the front crop, the others get the one that is set */
bool tisp_channel_fits_fcrop(int channel, const struct tisp_channel_attr *attr)
{
	const struct tisp_channel_attr *crop = channel ? &ds0_attr : attr;

	if (!crop->fcrop_enable)
		return true;
	return tisp_fcrop_fits(crop->fcrop_width, crop->fcrop_height, channel,
			       attr->scaler_enable ? attr->scaler_width : crop->fcrop_width,
			       attr->scaler_enable ? attr->scaler_height : crop->fcrop_height);
}

/* since its size was set, other channels may have started, or the crop may be another */
bool tisp_channel_may_start(int channel)
{
	const struct tisp_channel_attr *attr = tisp_channel_attr(channel);

	if (!attr || !ds0_attr.fcrop_enable)
		return true;
	return tisp_fcrop_fits(ds0_attr.fcrop_width, ds0_attr.fcrop_height, channel,
			       attr->scaler_width, attr->scaler_height);
}

int tisp_channel_attr_set(int channel, struct tisp_channel_attr *attr)
{
	struct tisp_channel_attr *own = tisp_channel_attr(channel);
	u32 x, y, width, height;

	ISP_INFO("chan %d:input size is %d x %d,cattr fcrop en x y width height is %d, %d, %d, %d, %d,crop  %d, %d, %d, %d, %d,scaler is  %d, %d, %d\n",
		 channel, tispinfo.width, tispinfo.height, attr->fcrop_enable, attr->fcrop_x,
		 attr->fcrop_y, attr->fcrop_width, attr->fcrop_height, attr->crop_enable, attr->crop_x,
		 attr->crop_y, attr->crop_width, attr->crop_height, attr->scaler_enable,
		 attr->scaler_width, attr->scaler_height);
	if (own)
		memcpy(own, attr, sizeof(*own));

	if (!ds0_attr.fcrop_enable) {
		ds0_attr.fcrop_x = x = 0;
		ds0_attr.fcrop_y = y = 0;
		ds0_attr.fcrop_width = width = tispinfo.width;
		ds0_attr.fcrop_height = height = tispinfo.height;
	} else {
		/* another program may change the crop: what was checked is what is written */
		x = ACCESS_ONCE(ds0_attr.fcrop_x);
		y = ACCESS_ONCE(ds0_attr.fcrop_y);
		width = ACCESS_ONCE(ds0_attr.fcrop_width);
		height = ACCESS_ONCE(ds0_attr.fcrop_height);
		if (width + x > tispinfo.width || height + y > tispinfo.height) {
			ISP_ERROR("%s:%d::fcrop attr is wrong!\n", __func__, __LINE__);
			return -1;
		}
	}
	system_reg_write(ISP_MSCA_FCROP_POS, x << 16 | y);
	system_reg_write(ISP_MSCA_FCROP_SIZE, width << 16 | height);

	if (!attr->scaler_enable) {
		attr->scaler_width = width;
		attr->scaler_height = height;
		/* tisp_s_fcrop_control() divides by them: they stayed zero */
		if (own) {
			own->scaler_width = width;
			own->scaler_height = height;
		}
	}
	system_reg_write(ISP_CH(channel, ISP_CH_RSZ_OSIZE), attr->scaler_width << 16 | attr->scaler_height);
	system_reg_write(ISP_CH(channel, ISP_CH_RSZ_STEP),
			 (width << 9) / attr->scaler_width << 16 |
			 ((height << 9) / attr->scaler_height & 0xffff));

	if (!attr->crop_enable) {
		attr->crop_x = 0;
		attr->crop_y = 0;
		attr->crop_width = attr->scaler_width;
		attr->crop_height = attr->scaler_height;
	} else if (attr->crop_width + attr->crop_x > attr->scaler_width ||
		   attr->crop_height + attr->crop_y > attr->scaler_height) {
		ISP_ERROR("%s:%d::crop attr is wrong!crop width is %d,cropx is %d,scaout_w is %d,crop height is %d,crop y is %d,scaout y is %d\n",
			  __func__, __LINE__, attr->crop_width, attr->crop_x, attr->scaler_width,
			  attr->crop_height, attr->crop_y, attr->scaler_height);
		return -1;
	}
	system_reg_write(ISP_CH(channel, ISP_CH_CROP_SIZE), attr->crop_width << 16 | attr->crop_height);
	system_reg_write(ISP_CH(channel, ISP_CH_CROP_POS), attr->crop_x << 16 | attr->crop_y);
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
	/* no lists before the first tisp_event_init() */
	if (!tevent_info.free.next || list_empty(&tevent_info.free)) {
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
