/*
 * The T23 ISP firmware's core: start and stop, the tuning files and the event
 * queues.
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
struct tisp_par_info tisp_par_info;
struct tisp_sensor_ctrl sensor_ctrl;
struct tisp_info tispinfo;
int deir_en[2];
int global_wdr_en[2];
int isp_memopt;			/* a module parameter */

struct tisp_tuning *tparamsP[2];
struct tisp_tuning *tparams_day;
struct tisp_tuning *tparams_night;
struct tisp_tuning *tparams_cust;

/* ------------------------------- updates -------------------------------- */

int tisp_long_tgain_update(int dev, u64 gain, u64 arg1, u64 arg2, u64 arg3)
{
	tisp_gib_gain_interpolation(gain);
	tisp_dmsc_refresh(gain);
	tisp_sharpen_refresh(gain);
	tisp_sdns_refresh(gain);
	tisp_dpc_refresh(gain);
	tisp_lsc_gain_update(gain);
	tisp_ydns_gain_update(gain);
	tisp_mdns_refresh(gain);

	return 0;
}

int tisp_long_again_update(int dev, u64 gain, u64 arg1, u64 arg2, u64 arg3)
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

static u64 ev_last;

int tisp_long_ev_update(int dev, u64 ev, u64 arg1, u64 arg2, u64 arg3)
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
		ev_last = ev;
	}

	return 0;
}

int tisp_ct_update(int dev, u64 ct, u64 arg1, u64 arg2, u64 arg3)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (!(bypass & TOP_BYPASS_CCM))
		tisp_ccm_ct_update(ct);
	if (!(bypass & TOP_BYPASS_LSC))
		tisp_lsc_ct_update(ct);
	if (!(bypass & TOP_BYPASS_BCSH))
		tisp_bcsh_ct_update(ct);
	if (!(bypass & TOP_BYPASS_CLM))
		tisp_clm_ct_update(dev, ct);

	return 0;
}

int tisp_ae_ir_update(int dev, u64 ir, u64 arg1, u64 arg2, u64 arg3)
{
	tisp_gib_deir_ir_update(ir);

	return 0;
}

/* ----------------------------- tuning files ----------------------------- */

#define TISP_FILE_VERSION	"2.20"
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

static u32 crc32(const u32 *data, u32 num)
{
	u32 crc = 0;

	for (; num; num--, data++)
		crc ^= *data ^ crc_table[(crc ^ *data) & 7];

	return crc;
}

/* Read a whole file into a new buffer, and close it. max: the largest size to take, 0 for any. */
static void *tisp_file_read(struct file *filp, loff_t *size, loff_t max, const char *func)
{
	mm_segment_t fs;
	void *buf;

	*size = i_size_read(filp->f_path.dentry->d_inode);
	if (max && *size > max) {
		ISP_ERROR("The size of cust file has been modify!\n");
		private_filp_close(filp, NULL);
		return NULL;
	}
	buf = *size > INT_MAX ? NULL : private_vmalloc(*size);
	if (!buf) {
		ISP_ERROR("%s[%d]: Failed to alloc %lld KB buffer!\n", func, __LINE__, *size >> 10);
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
static void *tisp_file_check(void *buf, loff_t size, int sets, const char *cust,
			     const char *func)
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
	if (h->len > size - sizeof(*h) || crc32(data, h->len / 4) != h->crc) {
		ISP_ERROR("%s[%d]: Failed to CRC sensor %ssetting!\n", func, __LINE__, cust);
		return NULL;
	}
	return (void *)data;
}

/* The parameters for day and night. Both sets must be good, or nothing changes. */
static int tisp_file_load(const char *path, loff_t *len, const char *func)
{
	struct tisp_tuning *sets;
	struct file *filp;
	void *buf;

	filp = private_filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_ERROR("ISP: open %s file for isp calibrate read failed\n", path);
		return -1;
	}
	buf = tisp_file_read(filp, len, 0, func);
	if (!buf)
		return -1;
	sets = tisp_file_check(buf, *len, 2, "", func);
	if (sets) {
		memcpy(tparams_day, &sets[0], sizeof(*sets));
		memcpy(tparams_night, &sets[1], sizeof(*sets));
	}
	private_vfree(buf);

	return sets ? 0 : -1;
}

/* Read the sensor's tuning file, and the one for the custom mode if there is one. */
int tiziano_load_parameters(int dev)
{
	struct tisp_tuning *sets;
	char path[64] = "";	/* all of it goes to the tuning tool: was not initialised */
	struct file *filp;
	loff_t size;
	void *buf;

	snprintf(path, sizeof(path), "/etc/sensor/%.16s-t23.bin",
		 tisp_par_info.sensor[0].name);	/* whatever the device */
	memcpy(st_tisp_com_par.path, path, sizeof(st_tisp_com_par.path));
	if (tisp_file_load(path, &size, __func__))
		return -1;

	snprintf(path, sizeof(path), "/etc/sensor/%.16s-cust-t23.bin",
		 tisp_par_info.sensor[dev].name);
	filp = private_filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_INFO("ISP: no %s for cust mode isp calibrate\n", path);
		return 0;
	}
	/* the original read it into the first file's buffer */
	buf = tisp_file_read(filp, &size, size, __func__);
	if (!buf)
		return -1;
	sets = tisp_file_check(buf, size, 1, "cust ", __func__);
	if (sets)
		memcpy(tparams_cust, sets, sizeof(*tparams_cust));
	private_vfree(buf);

	return sets ? 0 : -1;
}

/* Another tuning file; tisp_switch_bin() takes it into use. */
int tisp_core_switch_bin(struct tisp_bin_switch *bin)
{
	loff_t size;

	if (!tparams_day || !tparams_night)	/* no tisp_init() yet: was not checked */
		return -1;
	bin->path[sizeof(bin->path) - 1] = '\0';	/* comes from the user */
	memcpy(st_tisp_com_par.path, bin->path, sizeof(st_tisp_com_par.path));

	return tisp_file_load(bin->path, &size, __func__);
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
	int i;

	if (tisp_ae_stat_alloc(&tispinfo.ae0, &tispinfo.ae0_hist, 0xa02c) ||
	    tisp_ae_stat_alloc(&tispinfo.ae1, &tispinfo.ae1_hist, 0xa82c))
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(desc); i++) {
		if (tisp_stat_alloc(&desc[i]))
			return -ENOMEM;
		system_reg_write(desc[i].ctl_reg, desc[i].ctl);
	}

	return 0;
}

static struct tisp_tuning *tisp_tuning_alloc(void)
{
	struct tisp_tuning *t = private_vmalloc(sizeof(*t));

	if (t)			/* was not checked */
		memset(t, 0, sizeof(*t));

	return t;
}

int tisp_ipc_frame_done_interrupt_static(int dev)
{
	if (!(system_reg_read(ISP_TOP_BYPASS) & TOP_BYPASS_LSC))
		tisp_lsc_write_lut_datas();

	return 2;
}

void tisp_top_init(int dev)
{
	system_irq_func_set(dev, 13, tisp_ipc_frame_done_interrupt_static);
}

/* The parameters and buffers are there from tisp_init() to tisp_deinit(). */
bool tisp_is_started(void)
{
	return tparams_day && tparams_night;
}

/* start */
void tisp_ipc_triger(const struct tisp_sensor_info *sensor)
{
	system_reg_write(ISP_RUN_MODE, sensor->bayer == TISP_BAYER_KEEP ? 0x1e : 0x1c);
	system_reg_write(ISP_START, 1);
}

/* the lines per second that the sensor sends, blanking included */
struct tisp_line_rate line_rate;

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

int tisp_init(int dev, struct tisp_sensor_info *sensor)
{
	struct tisp_sensor_info *info = &tisp_par_info.sensor[dev];
	u32 bypass = 0;
	u32 bayer;
	int i, ret;

	memcpy(info, sensor, sizeof(*info));
	memset(&tispinfo, 0, sizeof(tispinfo));
	memcpy(&sensor_info, sensor, sizeof(sensor_info));
	tisp_note_line_rate(sensor);

	tparams_day = tisp_tuning_alloc();
	tparams_night = tisp_tuning_alloc();
	tparams_cust = tisp_tuning_alloc();
	if (!tparams_day || !tparams_night || !tparams_cust)
		return -1;

	ret = tiziano_load_parameters(dev);
	if (isp_memopt == 1) {
		tisp_save_memory(tparams_day);
		tisp_save_memory(tparams_night);
		tisp_save_memory(tparams_cust);
	}
	if (ret) {
		ISP_ERROR("[[ %s:%d ]] no bin file on the system!!!\n", __func__, __LINE__);
		return -1;
	}
	tparamsP[dev] = tparams_day;
	memcpy(&tparams.cur, tparams_day, sizeof(tparams.cur));

	system_reg_write(ISP_FRAME_SIZE, sensor->width << 16 | sensor->height);
	tispinfo.width = info->width;
	tispinfo.height = info->height;

	bayer = sensor->bayer & 0x1f;
	if (bayer < TISP_BAYER_RGBIR) {
		system_reg_write(ISP_BAYER, bayer);
		deir_en[dev] = 0;
	} else if (bayer < TISP_BAYER_KEEP) {
		system_reg_write(ISP_BAYER, bayer - TISP_BAYER_RGBIR + 8);
		deir_en[dev] = 1;
	} else if (bayer == TISP_BAYER_KEEP) {
		deir_en[dev] = 1;
	} else {
		ISP_ERROR("\n [%s:%d] Error Not support this bayer type %d !!!\n",
			  __func__, __LINE__, bayer);
	}
	system_reg_write(ISP_IR_CTL, 0);
	system_reg_write(ISP_WDR_CTL, 0);

	sensor_init(&sensor_ctrl);
	tisp_set_csc_version(dev, 0);

	for (i = 0; i < ARRAY_SIZE(tparams.cur.top_bypass); i++)
		bypass |= (tparamsP[dev]->top_bypass[i] != 0) << i;
	system_reg_write(ISP_TOP_BYPASS, (bypass & 0xb577fffd) | 0x34000001);
	system_reg_write(ISP_TOP_CTL, deir_en[0] ? 0x1f3 : 0xf3);	/* whatever the device */
	system_reg_write(ISP_IRQ_MASK, 0xffffffff);

	tisp_top_init(dev);
	if (tiziano_ae_init(tispinfo.height, tispinfo.width, sensor->min_integration_time, 0,
			    sensor->min_integration_time_short, 0) == -ENOMEM)
		return -1;		/* was not checked, and the AE writes there */
	tiziano_gamma_init();
	tiziano_awb_init(tispinfo.height, tispinfo.width);
	tiziano_lsc_init(info->height, info->width);
	tiziano_ccm_init();
	tiziano_bcsh_init();
	tiziano_ydns_init();
	tiziano_adr_init(dev, info->width, info->height);
	tiziano_defog_init(dev, info->width, info->height);
	tiziano_sdns_init();
	tiziano_sharpen_init();
	tiziano_hldc_init();
	tiziano_af_init(info->height, info->width);
	tiziano_gib_init();
	tiziano_dpc_init();
	tiziano_clm_init();
	tiziano_csccr_init();
	tiziano_dmsc_init();
	tiziano_mdns_init(info->width, info->height);
	global_wdr_en[dev] = 0;
	if (tisp_msca_init(dev, info->width, info->height))	/* was not checked */
		return -1;

	if (tisp_stats_init())
		return -1;
	tisp_ipc_triger(sensor);
	if (tisp_event_init(0))
		ISP_ERROR("[[ %s:%d ]] event init failed!!!\n", __func__, __LINE__);
	tisp_code_create_tuning_node();
	tisp_stream_on(sensor);

	return 0;
}

/* The sensor gives pictures: from now on the updates come. */
int tisp_stream_on(const struct tisp_sensor_info *sensor)
{
	int dev = sensor->dev;
	struct tisp_sensor_info *info = &tisp_par_info.sensor[dev];

	info->width = sensor->width;
	info->height = sensor->height;
	info->bayer = sensor->bayer;
	info->reserved3 = sensor->reserved3;
	info->dev = dev;
	info->day_night = 0;
	memcpy(tisp_par_info.reserved, sensor->reserved4, sizeof(tisp_par_info.reserved));
	memcpy(info->name, sensor->name, sizeof(info->name));

	tisp_event_set_cb(dev, TISP_EVENT_TGAIN, tisp_long_tgain_update);
	tisp_event_set_cb(dev, TISP_EVENT_AGAIN, tisp_long_again_update);
	tisp_event_set_cb(dev, TISP_EVENT_EV, tisp_long_ev_update);
	tisp_event_set_cb(dev, TISP_EVENT_CT, tisp_ct_update);
	tisp_event_set_cb(dev, TISP_EVENT_AE_IR, tisp_ae_ir_update);

	return 0;
}

void tisp_process_init(void)
{
	int ret = tisp_code_create_tuning_node();

	if (ret)
		ISP_ERROR("[[ %s:%d ]] tisp_code_create_node error %d\n", __func__, __LINE__, ret);
}

void tisp_process_deinit(int dev)
{
	int ret = tisp_event_exit(dev);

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

static void tisp_stat_free(struct tisp_stat_buf *buf)
{
	if (buf->vaddr) {
		private_kfree(buf->vaddr);
		buf->vaddr = NULL;
	}
}

static void tisp_tuning_free(struct tisp_tuning **t)
{
	if (*t) {
		private_vfree(*t);
		*t = NULL;
	}
}

/* May be called without a tisp_init() before: when the module is removed. */
int tisp_deinit(int dev)
{
	tisp_ae_deinit();
	tisp_awb_deinit();
	tisp_msca_deinit();
	tisp_stat_free(&tispinfo.ae0);
	tisp_stat_free(&tispinfo.ae1);
	tisp_stat_free(&tispinfo.awb);
	tisp_stat_free(&tispinfo.adr);
	tisp_stat_free(&tispinfo.defog);
	tisp_stat_free(&tispinfo.af);
	tisp_tuning_free(&tparams_day);
	tisp_tuning_free(&tparams_night);
	tisp_tuning_free(&tparams_cust);
	if (!dev)
		tisp_code_destroy_tuning_node();

	return 0;
}

int tisp_fw_process(void)
{
	tisp_event_process(0);

	return 0;
}

/* The sensor driver changed the sensor's limits, for example with the frame rate. */
int tiziano_sync_sensor_attr(const struct tisp_sensor_info *sensor)
{
	const struct tisp_sensor_info *info = &sensor_info;

	tisp_note_line_rate(sensor);
	sensor_ctrl.max_again = sensor->max_again;
	sensor_ctrl.max_dgain = sensor->max_dgain;
	sensor_ctrl.integration_time_apply_delay = info->integration_time_apply_delay;
	sensor_ctrl.again_apply_delay = info->again_apply_delay;
	sensor_ctrl.dgain_apply_delay = info->dgain_apply_delay;
	sensor_ctrl.min_integration_time = info->min_integration_time;
	sensor_ctrl.max_integration_time = info->max_integration_time;
	sensor_ctrl.min_integration_time_short = info->min_integration_time_short;
	sensor_ctrl.max_integration_time_short = info->max_integration_time_short;
	sensor_ctrl.max_again_short = sensor->max_again_short;

	return 0;
}

/* -------------------------------- events -------------------------------- */

#define TISP_EVENT_QUEUE	80

static DEFINE_SPINLOCK(event_slock);	/* for all queues */

/* times that a queue had no event, or no room for one */
u32 event_empty[2];
u32 event_busy[2];

static tisp_event_cb cb[2][TISP_EVENT_NUM];

static struct {
	struct completion ready;		/* completed once per queued event */
	struct tisp_event event[TISP_EVENT_QUEUE];
	struct list_head queued;
	struct list_head free;
} tevent_info[2];

int tisp_event_init(int dev)
{
	int i;

	INIT_LIST_HEAD(&tevent_info[dev].queued);
	INIT_LIST_HEAD(&tevent_info[dev].free);
	for (i = 0; i < TISP_EVENT_QUEUE; i++)
		INIT_LIST_HEAD(&tevent_info[dev].event[i].list);
	for (i = 0; i < TISP_EVENT_QUEUE; i++)
		list_add_tail(&tevent_info[dev].event[i].list, &tevent_info[dev].free);
	init_completion(&tevent_info[dev].ready);
	private_spin_lock_init(&event_slock);

	return 0;
}

int tisp_event_set_cb(int dev, int id, void *func)
{
	cb[dev][id] = func;

	return 0;
}

/* the lists are there from the first tisp_event_init() on, also after a stop */
bool tisp_event_ready(int dev)
{
	return tevent_info[dev].free.next;
}

int tisp_event_push(int dev, struct tisp_event *event)
{
	struct tisp_event *e;
	unsigned long flags;

	__private_spin_lock_irqsave(&event_slock, &flags);
	if (list_empty(&tevent_info[dev].free)) {
		event_busy[dev]++;
		private_spin_unlock_irqrestore(&event_slock, flags);
		return -1;
	}
	e = list_first_entry(&tevent_info[dev].free, struct tisp_event, list);
	list_del(&e->list);
	e->id = event->id;
	memcpy(e->arg, event->arg, sizeof(e->arg));
	list_add_tail(&e->list, &tevent_info[dev].queued);
	private_complete(&tevent_info[dev].ready);
	private_spin_unlock_irqrestore(&event_slock, flags);

	return 0;
}

int tisp_event_exit(int dev)
{
	struct tisp_event event = { .id = TISP_EVENT_EXIT };	/* the rest was not initialised */

	/* nobody to wake up, and no lists, before the first tisp_event_init() */
	if (tisp_event_ready(dev))
		tisp_event_push(dev, &event);

	return 0;
}

int tisp_event_process(int dev)
{
	struct tisp_event *e;
	unsigned long flags;
	tisp_event_cb func;
	int ret;

	ret = private_wait_for_completion_timeout(&tevent_info[dev].ready, 20);
	if (ret == -ERESTARTSYS) {
		ISP_ERROR("%s,%d: wake up by signal\n", __func__, __LINE__);
		return 0;
	}
	if (!ret)
		return 0;

	__private_spin_lock_irqsave(&event_slock, &flags);
	if (list_empty(&tevent_info[dev].queued)) {
		event_empty[dev]++;
		private_spin_unlock_irqrestore(&event_slock, flags);
		return -1;
	}
	e = list_first_entry(&tevent_info[dev].queued, struct tisp_event, list);
	list_del(&e->list);
	private_spin_unlock_irqrestore(&event_slock, flags);

	func = cb[dev][e->id];
	if (func)
		func(dev, e->arg[0], e->arg[1], e->arg[2], e->arg[3]);

	__private_spin_lock_irqsave(&event_slock, &flags);
	list_add_tail(&e->list, &tevent_info[dev].free);
	private_spin_unlock_irqrestore(&event_slock, flags);

	return 0;
}
