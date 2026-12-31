/*
 * The T41 ISP firmware's core: start and stop of the pipeline, the tuning
 * file, suspend and the event queue.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/completion.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>

#include <txx-funcs.h>
#include "tiziano-modules.h"
#include "tiziano-ae.h"
#include "tiziano-af.h"
#include "tiziano-awb.h"
#include "tiziano-colour.h"
#include "tiziano-lens.h"
#include "tiziano-msca.h"
#include "tiziano-tone.h"
#include "tiziano-update.h"
#include "tiziano-wdr.h"

struct tisp_par_info tisp_par_info;
struct tisp_sensor_ctrl sensor_ctrl_main;
struct tisp_mscaler mscaler;
struct tisp_msca_par msca[MSCA_CHANNEL_NUM];
u32 top_bypass_global[TISP_PIPE_NUM];
int global_wdr_en[TISP_PIPE_NUM];
int deir_en[TISP_PIPE_NUM];
struct tisp_pm_cb tpm_cb[TISP_PM_NUM];

struct tisp_tuning *tparamsP[TISP_PIPE_NUM];
struct tisp_tuning *tparams_day[TISP_PIPE_NUM];
struct tisp_tuning *tparams_night[TISP_PIPE_NUM];
struct tisp_set_flags dnw;
struct tisp_bin_file *m_bin;
struct tisp_bin_info *tsbin[TISP_PIPE_NUM];

/*
 * The settings' interface used the modules' memory at any time, also when it
 * was already freed.
 */
static DEFINE_MUTEX(tisp_state_mutex);
static bool tisp_running[TISP_PIPE_NUM];

bool tisp_state_lock(int dev)
{
	if ((u32)dev >= TISP_PIPE_NUM)
		return false;
	private_mutex_lock(&tisp_state_mutex);
	if (tisp_running[dev])
		return true;
	private_mutex_unlock(&tisp_state_mutex);

	return false;
}

void tisp_state_unlock(void)
{
	private_mutex_unlock(&tisp_state_mutex);
}

/* ------------------------------ tuning file ------------------------------ */

/*
 * The blocks of a set, in the order of its first word's bits.  In the file
 * each is followed by a second copy, for WDR, of all but its first "common"
 * bytes.
 */
#define TISP_SET_BLOCK(name, common, file) \
	{ offsetof(struct tisp_tuning, name), sizeof(((struct tisp_tuning *)0)->name), common, file }
#define TISP_SET_BLOCK_ONE(name, file) \
	TISP_SET_BLOCK(name, sizeof(((struct tisp_tuning *)0)->name), file)

static const struct {
	u32 offset;
	u32 size;
	u32 common;
	u32 file;
} tisp_set_blocks[] = {
	TISP_SET_BLOCK_ONE(blocks, 0),
	TISP_SET_BLOCK(top, 0, TISP_SET_TOP),
	TISP_SET_BLOCK(ae, 0x5d0, 0x000c8),
	TISP_SET_BLOCK_ONE(awb, 0x00d18),
	TISP_SET_BLOCK_ONE(blc, 0x01ffc),
	TISP_SET_BLOCK_ONE(wdr, 0x020ac),
	TISP_SET_BLOCK(tmo, 0x520, 0x027d8),
	TISP_SET_BLOCK(dpc, 0x318, 0x051f0),
	TISP_SET_BLOCK_ONE(lsc, 0x05a1c),
	TISP_SET_BLOCK_ONE(gib, 0x1329c),
	TISP_SET_BLOCK(adr, 0x320, 0x135c8),
	TISP_SET_BLOCK(dmsc, 0xf0, 0x14768),
	TISP_SET_BLOCK(ccm, 0x14, 0x16764),
	TISP_SET_BLOCK(gamma, 0x104, 0x16878),
	TISP_SET_BLOCK(defog, 0x284, 0x16be4),
	TISP_SET_BLOCK(lce, 0x40, 0x16f10),
	TISP_SET_BLOCK(mdns, 0x27e, TISP_SET_MDNS),
	TISP_SET_BLOCK(ydns, 0x19, 0x17b3e),
	TISP_SET_BLOCK(cdns, 0x17, 0x17d0f),
	TISP_SET_BLOCK(bcsh, 0, 0x17fbc),
	TISP_SET_BLOCK(clm, 0, 0x1828c),
	TISP_SET_BLOCK(ysp, 0x24, 0x1cc74),
	TISP_SET_BLOCK(sdns, 0x58, 0x1e140),
	TISP_SET_BLOCK_ONE(hldc, 0x1e7f0),
	TISP_SET_BLOCK(af, 0xa0, 0x1e810),
	TISP_SET_BLOCK_ONE(msca, 0x1ed58),
	TISP_SET_BLOCK_ONE(msca_attr, 0x1ee40),
};

void tisp_params_copy(int dev, const void *set, int wdr, int wdr_only, int refresh)
{
	u32 blocks = *(const u32 *)set;
	int i;

	BUILD_BUG_ON(offsetof(struct tisp_tuning, lsc) != 0x4178);
	BUILD_BUG_ON(offsetof(struct tisp_tuning, dmsc) != 0x12788);
	BUILD_BUG_ON(offsetof(struct tisp_tuning, mdns) != 0x13f00);
	BUILD_BUG_ON(sizeof(struct tisp_tuning) != 0x18188);

	for (i = 0; i < ARRAY_SIZE(tisp_set_blocks); i++) {
		void *to = (void *)tparamsP[dev] + tisp_set_blocks[i].offset;
		const void *from = set + tisp_set_blocks[i].file;
		u32 size = tisp_set_blocks[i].size;
		u32 common = tisp_set_blocks[i].common;

		if (!(blocks & 1u << i))
			continue;
		if (!wdr_only)
			memcpy(to, from, size);
		if (wdr == 1)
			memcpy(to + common, from + size, size - common);
		else if (!wdr && refresh == 1)
			memcpy(to + common, from + common, size - common);
	}
}

/* registers of other devices that the tuning needs */
void tiziano_reserve_reg_write(int enable, const struct tisp_set_regs *regs)
{
	int i;

	if (enable != 1)
		return;
	if (regs->num > TISP_SET_REG_NUM) {
		ISP_WARNING("The number of regs in bin files exceeds the upper limit!!!\n");
		return;
	}
	for (i = 0; i < regs->num; i++) {
		u32 addr = regs->reg[i].addr;

		/* anything was written to */
		if (addr < KSEG1ADDR(0x10000000) || addr >= CKSEG2 || addr & 3) {
			ISP_WARNING("The address 0x%x in bin files is no register!!!\n", addr);
			continue;
		}
		*(volatile u32 *)addr = regs->reg[i].value;
	}
}

#define TISP_FILE_VERSION	"1.00"
#define TISP_FILE_SOC		"t41"

struct tisp_file_header {
	char version[8];
	char soc[8];
	struct tisp_set_flags flags;	/* 0x10 */
	u8 reserved0[0x1c];
	u32 len;			/* 0x30, of both sets */
	u32 night;			/* the second one's offset */
	u8 reserved1[4];
	u32 crc;
};

static u32 tisp_file_crc(const u32 *data, u32 num)
{
	static const u32 crc_table[8] = {
		0x00000000, 0x77073096, 0xee0e612c, 0x990951ba,
		0x076dc419, 0x706af48f, 0xe963a535, 0x9e6495a3,
	};
	u32 crc = 0;

	while (num--) {
		crc ^= *data++;
		crc ^= crc_table[crc & 7];
	}
	return crc;
}

static void *tisp_file_read(const char *path, u32 *len)
{
	struct file *filp;
	mm_segment_t fs;
	loff_t size;
	void *buf;
	ssize_t ret;

	filp = private_filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_ERROR("[[ %s:%d ]] ISP: open %s file for isp calibrate read failed\n",
			  __func__, __LINE__, path);
		return NULL;
	}
	size = i_size_read(file_inode(filp));
	buf = size <= 0 || size > INT_MAX ? NULL : private_vmalloc(size);
	if (!buf) {
		ISP_ERROR("[[ %s:%d ]]: Failed to alloc %lld KB buffer!\n",
			  __func__, __LINE__, size >> 10);
		private_filp_close(filp, NULL);
		return NULL;
	}
	fs = private_get_fs();
	private_set_fs(KERNEL_DS);
	ret = private_vfs_read(filp, (char __user *)buf, size, &filp->f_pos);
	private_filp_close(filp, NULL);
	private_set_fs(fs);
	if (ret != size) {			/* was not checked */
		ISP_ERROR("[[ %s:%d ]] Failed to read %s\n", __func__, __LINE__, path);
		private_vfree(buf);
		return NULL;
	}
	*len = size;

	return buf;
}

static bool tisp_file_check(const void *buf, u32 size)
{
	const struct tisp_file_header *h = buf;

	BUILD_BUG_ON(sizeof(*h) != 0x40);
	BUILD_BUG_ON(sizeof(struct tisp_set_regs) != TISP_SET_SIZE - TISP_SET_REGS);

	if (size < sizeof(*h) + TISP_SET_SIZE) {
		ISP_ERROR("[[ %s:%d ]] The size of file has been modify!\n", __func__, __LINE__);
		return false;
	}
	size -= sizeof(*h);
	if (strncmp(TISP_FILE_VERSION, h->version, sizeof(h->version))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The version of bin doesn't match with driver! ####\n");
		ISP_ERROR("#### The version of bin is %.8s, the driver is %s ####\n",
			  h->version, TISP_FILE_VERSION);
		ISP_ERROR("####################################################################\n");
		return false;
	}
	if (strncmp(TISP_FILE_SOC, h->soc, sizeof(h->soc))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The soc type of bin doesn't match with driver! ####\n");
		ISP_ERROR("#### The soc type of bin is %.8s, the driver is %s ####\n",
			  h->soc, TISP_FILE_SOC);
		ISP_ERROR("####################################################################\n");
		return false;
	}
	if (h->len > size || tisp_file_crc(buf + sizeof(*h), h->len / 4) != h->crc) {
		ISP_ERROR("[[ %s:%d ]] Failed to CRC sensor setting!\n", __func__, __LINE__);
		return false;
	}
	if (h->night > size - TISP_SET_SIZE || h->night & 3) {
		ISP_ERROR("[[ %s:%d ]] The size of file has been modify!\n", __func__, __LINE__);
		return false;
	}

	return true;
}

/* the module's parameter "isp_memopt": smaller reference pictures for the temporal filter */
static void tisp_save_memory(struct tisp_tuning *set, int opt)
{
	u8 *mdns = (u8 *)set + TISP_SET_MDNS;

	mdns[4] &= opt == 1 ? ~1 : ~3;
	mdns[7] &= ~1;
}

int tiziano_load_parameters(int dev, const struct tisp_bin_switch *bin)
{
	const struct tisp_file_header *h;
	struct tisp_bin_info *info = tsbin[dev];
	void *buf, *old;
	const char *user;
	u32 size;
	int opt;

	BUILD_BUG_ON(sizeof(*m_bin) != 0x4c);
	BUILD_BUG_ON(sizeof(*info) != 0x94);

	if (!m_bin) {
		m_bin = private_kmalloc(sizeof(*m_bin), GFP_KERNEL);
		if (!m_bin) {
			ISP_ERROR("[[ %s:%d ]] Failed to private_kmalloc TISPParamManage\n",
				  __func__, __LINE__);
			return -1;
		}
		memset(m_bin, 0, sizeof(*m_bin));
	}
	snprintf(m_bin->version, sizeof(m_bin->version), "%s", TISP_FILE_VERSION);
	snprintf(m_bin->soc, sizeof(m_bin->soc), "%s", TISP_FILE_SOC);
	tisp_common_path_set(bin->path);

	/*
	 * The sets stay in use until the new file is known to be good.  It was
	 * read over the old one, however long it was.
	 */
	buf = tisp_file_read(bin->path, &size);
	if (!buf)
		return -1;
	if (!tisp_file_check(buf, size)) {
		private_vfree(buf);
		return -1;
	}

	h = buf;
	old = m_bin->buf;
	m_bin->buf = buf;
	m_bin->size = size;
	m_bin->len = h->len;
	m_bin->crc = h->crc;
	m_bin->data = buf + sizeof(*h);
	dnw = h->flags;
	strlcpy(info->version, m_bin->version, sizeof(info->version));
	strlcpy(info->path, bin->path, sizeof(info->path));

	opt = get_isp_memopt() >> (dev * 4) & 0xf;
	if (opt == 1 || opt == 2) {
		tisp_save_memory(m_bin->data, opt);
		tisp_save_memory(m_bin->data + h->night, opt);
	}
	tparams_day[dev] = m_bin->data;
	tparams_night[dev] = m_bin->data + h->night;
	if (old) {
		/* the interrupt switches between day and night */
		synchronize_sched();
		private_vfree(old);
	}

	tiziano_reserve_reg_write(dnw.day_regs, (void *)tparams_day[dev] + TISP_SET_REGS);
	tiziano_reserve_reg_write(dnw.night_regs, (void *)tparams_night[dev] + TISP_SET_REGS);

	/* this is where the registers of the night are, too */
	user = (const char *)tparams_night[dev] + TISP_SET_VERSION;
	if (*user) {
		printk("[CVersion] %.*s\n", TISP_SET_VERSION_LEN, user);
		snprintf(info->user_version, sizeof(info->user_version), "%.*s",
			 TISP_SET_VERSION_LEN, user);
	}

	return 0;
}

int tisp_core_switch_bin(int dev, struct tisp_bin_switch *bin)
{
	int ret = tiziano_load_parameters(dev, bin);

	if (ret) {
		ISP_ERROR("[[ %s:%d ]] no bin file on the system!!!\n", __func__, __LINE__);
		return ret;
	}
	tisp_tstp_init(dev);
	tisp_tstp_deinit(dev);

	return 0;
}

/* --------------------------------- start --------------------------------- */

static void tisp_stop(int dev);

/* how the scalers' output range is converted, from the two top bits of the blocks */
void tisp_csccr_mode_update(int dev)
{
	const u8 *bypass = tparamsP[dev]->top.bypass;

	if (bypass[TISP_TOP_CSCCR_DEFAULT] && bypass[TISP_TOP_CSCCR_STRETCH]) {
		system_reg_write(0xf08ec, 0);	/* not at all */
		system_reg_write(0xf0010, 1);
	} else if (bypass[TISP_TOP_CSCCR_DEFAULT]) {
		tisp_csccr_default_mode();
	} else if (bypass[TISP_TOP_CSCCR_STRETCH]) {
		tisp_csccr_range_stretch_mode();
	} else {
		tisp_csccr_range_compress_mode();
	}
}

/* the last bits to be released are the ones that start WDR */
void tisp_wdr_release(void)
{
	static const u32 bits[] = { 0x00002000, 0x00004000, 0x10000000, 0x20000000 };
	int i;

	for (i = 0; i < ARRAY_SIZE(bits); i++)
		system_reg_write(ISP_WDR_CTL, system_reg_read(ISP_WDR_CTL) & ~bits[i]);
}

void tisp_bayer_pattern_set(int dev, u32 bayer)
{
	bayer &= 0x1f;
	if (bayer < TISP_BAYER_RGBIR) {
		system_reg_write(ISP_BAYER(TISP_MAIN), bayer);
		deir_en[dev] = 0;
	} else if (bayer < TISP_BAYER_NUM) {
		system_reg_write(ISP_BAYER(TISP_MAIN), bayer + 4);
		deir_en[dev] = 1;
	} else {
		ISP_ERROR("[[ %s:%d ]] Not support this bayer!!!\n", __func__, __LINE__);
	}
}

static void tisp_bayer_init(int dev, const struct tisp_sensor_info *sensor)
{
	u32 bits = (int)sensor->bayer >> 8 & 0x300;	/* TISP_INPUT() */

	tisp_bayer_pattern_set(dev, sensor->bayer);
	tisp_par_info.sensor[dev].pattern = deir_en[dev];

	if (sensor->wdr_en == 1)
		bits |= ISP_BAYER_WDR;
	else if (deir_en[TISP_MAIN] == 1)
		bits |= ISP_BAYER_RGBIR;
	system_reg_write(ISP_BAYER(TISP_MAIN), system_reg_read(ISP_BAYER(TISP_MAIN)) | bits);
}

static void tisp_blocks_init(int dev, bool wdr)
{
	const struct tisp_top_param *top = &tparamsP[dev]->top;
	u32 bypass, ctl2, ctl = 0;
	int i;

	bypass = tisp_top_bits(0x1ffffff, top->bypass);
	ctl2 = tisp_top_bits(0, top->ctl2);
	if (wdr)
		bypass &= ~TOP_BYPASS_WDR;
	bypass |= TOP_BYPASS_UNUSED;
	top_bypass_global[dev] = bypass;
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);
	system_reg_write(ISP_TOP_CTL2, ctl2);
	system_reg_write(ISP_IRQ_MASK, 0xffffffff);
	for (i = 0; i < 10; i++)
		ctl |= tparamsP[TISP_MAIN]->top.ctl[i] << i;
	if (deir_en[TISP_MAIN] == 1)
		ctl |= TOP_CTL_RGBIR;
	system_reg_write(ISP_TOP_CTL, ctl);
}

/*
 * Only -ENOMEM ends the start: the other values were always ignored, and some
 * of them only say that the picture's size doesn't suit the module.
 */
static int tisp_modules_init(int dev, u32 wdr_en)
{
	const struct tisp_sensor_info *par = &tisp_par_info.sensor[dev];
	const void *size = par;		/* begins with the width and the height */

	if (tisp_ae_init(dev, par) == -ENOMEM ||
	    tisp_awb_init(dev, par) == -ENOMEM ||
	    tisp_blc_init(dev, par) == -ENOMEM ||
	    tisp_gib_init(dev, par) == -ENOMEM ||
	    tisp_lsc_init(dev, par) == -ENOMEM ||
	    tisp_tmo_init(dev, size) == -ENOMEM ||
	    tisp_dpc_init(dev) == -ENOMEM ||
	    tisp_adr_init(dev, size) == -ENOMEM ||
	    tisp_dmsc_init(dev) == -ENOMEM ||
	    tisp_gamma_init(dev) == -ENOMEM ||
	    tisp_defog_init(dev, size) == -ENOMEM ||
	    tisp_lce_init(dev, size) == -ENOMEM ||
	    tisp_mdns_init(dev, par) == -ENOMEM ||
	    tisp_af_init(dev, par) == -ENOMEM ||
	    tisp_ydns_init(dev) == -ENOMEM ||
	    tisp_cdns_init(dev) == -ENOMEM ||
	    tisp_sdns_init(dev) == -ENOMEM ||
	    tisp_ysp_init(dev) == -ENOMEM ||
	    tisp_bcsh_init(dev) == -ENOMEM ||
	    tisp_clm_init(dev) == -ENOMEM ||
	    tisp_ccm_init(dev) == -ENOMEM ||
	    tisp_gsm_init(dev, size) == -ENOMEM ||
	    tisp_hldc_init(dev, size) == -ENOMEM ||
	    tisp_tstp_init(dev) == -ENOMEM ||
	    tisp_raw_init(dev, par) == -ENOMEM ||
	    (wdr_en && tisp_wdr_init(dev, par) == -ENOMEM))
		return -ENOMEM;

	return 0;
}

static void tisp_wdr_start(int dev)
{
	bool night = day_night[dev] != 0;

	tisp_params_copy(dev, night ? tparams_night[dev] : tparams_day[dev], 1, 1,
			 night ? dnw.night_refresh : dnw.day_refresh);
	tisp_tmo_wdr_en(dev);
	tisp_lsc_wdr_en(dev, 1);
	tisp_ccm_wdr_en(dev, 1);
	tisp_bcsh_wdr_en(dev, 1);
	tisp_gamma_wdr_en(dev, 1);
	tisp_mdns_wdr_en(dev, 1);
	tisp_lce_wdr_en(dev, 1);
	tisp_defog_wdr_en(dev, 1);
	system_reg_write(ISP_WDR_CTL, WDR_CTL_START);
	tisp_adr_linear_switch(TISP_MAIN, 1);
	tisp_dpc_wdr_en(dev, 1);
	tisp_wdr_release();
}

static int tisp_start(int dev, const struct tisp_sensor_info *sensor, char *path)
{
	struct tisp_sensor_info *par = &tisp_par_info.sensor[dev];
	bool wdr = sensor->wdr_en == 1;
	bool yuv = TISP_INPUT(sensor->bayer) == TISP_INPUT_YUV;
	struct tisp_bin_switch bin;
	u32 width, height;
	int ret;

	BUILD_BUG_ON(sizeof(*par) != 0xa0);
	BUILD_BUG_ON(sizeof(tisp_par_info) != 504);
	BUILD_BUG_ON(sizeof(mscaler) != 0xa60);
	BUILD_BUG_ON(sizeof(msca) != 3 * 0x18);

	memset(&mscaler, 0, sizeof(mscaler));
	memcpy(par, sensor, sizeof(*par));

	/* a start that failed left the memory, and the next one lost it */
	tsbin[dev] = private_vmalloc(sizeof(*tsbin[dev]));
	tparamsP[dev] = private_vmalloc(sizeof(*tparamsP[dev]));
	if (!tsbin[dev] || !tparamsP[dev])	/* was not checked */
		goto err;
	memset(tsbin[dev], 0, sizeof(*tsbin[dev]));
	memset(tparamsP[dev], 0, sizeof(*tparamsP[dev]));

	bin.enable = 0;
	if (path[0])
		strlcpy(bin.path, path, sizeof(bin.path));
	else
		snprintf(bin.path, sizeof(bin.path), "/etc/sensor/%.*s-t41.bin",
			 (int)sizeof(par->name), par->name);
	ret = tiziano_load_parameters(dev, &bin);
	strlcpy(path, bin.path, sizeof(bin.path));
	if (ret) {
		ISP_ERROR("[[ %s:%d ]] no bin file on the system!!!\n", __func__, __LINE__);
		goto err;
	}
	tisp_params_copy(dev, tparams_day[dev], sensor->wdr_en, 0, dnw.day_refresh);
	if (yuv)
		tparamsP[dev]->top.bypass[TISP_BLOCK_RGB2YUV] = 1;

	system_reg_write(ISP_FRAME_SIZE, sensor->width << 16 | sensor->height);
	width = par->width;
	height = par->height;
	tisp_bayer_init(dev, sensor);
	sensor_init(&sensor_ctrl_main, 0);
	tisp_csccr_mode_update(dev);
	if (yuv)
		tisp_csc_yuv_dmo();
	else
		tisp_set_csc_version(2);
	tisp_blocks_init(dev, wdr);

	if (tisp_modules_init(dev, sensor->wdr_en))
		goto err_modules;
	global_wdr_en[dev] = wdr;
	if (wdr)
		tisp_wdr_start(dev);

	if (tisp_msca_init(dev, width, height) == -ENOMEM)
		goto err_modules;
	tisp_msca_ir_init(0xa2, 0, ((width & 0xffff) + 7) & 0xfff8);
	if (tisp_event_init(TISP_MAIN))
		ISP_ERROR("[[ %s:%d ]] event init failed!!!\n", __func__, __LINE__);
	tisp_update_reset();
	par->ivdc_mode = sensor->ivdc_mode;
	if (par->day_night == 1) {
		tisp_day_or_night_s_ctrl(dev, 1);
		system_reg_write(ISP_CSC_UV_RANGE(TISP_MAIN), CSC_UV_GREY);
		system_reg_write(ISP_CSC_TRIG(TISP_MAIN), 0xffffffff);
	}

	return 0;

err_modules:
	ISP_ERROR("[[ %s:%d ]] no memory for the modules!!!\n", __func__, __LINE__);
err:
	tisp_stop(dev);
	return -1;
}

int tisp_init(int dev, const struct tisp_sensor_info *sensor, char *path)
{
	int ret;

	private_mutex_lock(&tisp_state_mutex);
	ret = tisp_start(dev, sensor, path);
	tisp_running[dev] = !ret;
	private_mutex_unlock(&tisp_state_mutex);

	return ret;
}

void tisp_ipc_triger(void)
{
	system_reg_write(ISP_START2, 1);
	system_reg_write(ISP_START, 1);
}

void tisp_stream_on(const struct tisp_sensor_info *sensor)
{
	int dev = sensor->dev;
	struct tisp_sensor_info *par = &tisp_par_info.sensor[dev];
	struct tisp_dual_info *dual = &tisp_par_info.dual;

	par->width = sensor->width;
	par->height = sensor->height;
	par->bayer = sensor->bayer;
	par->wdr_en = sensor->wdr_en;
	par->dev = dev;
	par->day_night = 0;
	memcpy(dual, &sensor->dual, sizeof(*dual));
	memcpy(par->name, sensor->name, sizeof(par->name));

	if (dev == TISP_MAIN) {
		if (dual->sensor_num == 1 || dual->mode == 0) {
			system_reg_write(ISP_DUAL_MODE, 0);
			system_reg_write(ISP_DUAL_MODE2, 0);
			system_reg_write(ISP_RUN_MODE, 0x11e);
		} else {
			system_reg_write(ISP_DUAL_MODE, 2);
			system_reg_write(ISP_DUAL_MODE2, 1);
			system_reg_write(ISP_RUN_MODE, 0x13e);
			system_reg_write(ISP_DUAL_CTL, 1);
		}
	}

	tisp_event_set_cb(dev, TISP_EVENT_TGAIN, tisp_long_tgain_update);
	tisp_event_set_cb(dev, TISP_EVENT_TGAIN_SHORT, tisp_short_tgain_update);
	tisp_event_set_cb(dev, TISP_EVENT_AGAIN, tisp_long_again_update);
	tisp_event_set_cb(dev, TISP_EVENT_EV, tisp_long_ev_update);
	tisp_event_set_cb(dev, TISP_EVENT_EV_SHORT, tisp_short_ev_update);
	tisp_event_set_cb(dev, TISP_EVENT_CT, tisp_ct_update);
	tisp_event_set_cb(dev, TISP_EVENT_AE_IR, tisp_ae_ir_update);
}

void tisp_process_init(void)
{
	int ret = tisp_code_create_tuning_node();

	if (ret)
		ISP_ERROR("[[ %s:%d ]] tisp_code_create_node error %d\n", __func__, __LINE__, ret);
}

int tisp_fw_process(int dev)
{
	tisp_event_process(dev);

	return 0;
}

/* a sensor changed its mode; its gains get linear here */
int tiziano_sync_sensor_attr(const struct tisp_sensor_info *sensor)
{
	int dev = sensor->dev;
	struct tisp_sensor_info *par = &tisp_par_info.sensor[dev];
	struct tisp_sensor_limits *limits = &sensor_ctrl_main.dev[dev];

	par->width = sensor->width;
	par->height = sensor->height;
	par->max_again = tisp_math_exp2(sensor->max_again, 16, 10);
	par->max_dgain = tisp_math_exp2(sensor->max_dgain, 16, 10);
	par->fps = sensor->fps;
	par->min_fps = sensor->min_fps;
	par->max_fps = sensor->max_fps;
	par->min_integration_time = sensor->min_integration_time;
	par->min_integration_time_native = sensor->min_integration_time_native;
	par->max_integration_time_native = sensor->max_integration_time_native;
	par->integration_time_limit = sensor->integration_time_limit;
	par->total_width = sensor->total_width;
	par->total_height = sensor->total_height;
	par->max_integration_time = sensor->max_integration_time;
	par->integration_time_apply_delay = sensor->integration_time_apply_delay;
	par->again_apply_delay = sensor->again_apply_delay;
	par->dgain_apply_delay = sensor->dgain_apply_delay;
	par->one_line_expr_in_us = sensor->one_line_expr_in_us;
	par->min_integration_time_short = sensor->min_integration_time_short;
	par->max_integration_time_short = sensor->max_integration_time_short;
	par->max_again_short = tisp_math_exp2(sensor->max_again_short, 16, 10);
	par->max_dgain_short = tisp_math_exp2(sensor->max_dgain_short, 16, 10);
	par->integration_time_short_apply_delay = sensor->integration_time_short_apply_delay;
	par->again_short_apply_delay = sensor->again_short_apply_delay;
	par->dgain_short_apply_delay = sensor->dgain_short_apply_delay;

	limits->max_again = sensor->max_again;
	limits->max_dgain = sensor->max_dgain;
	limits->integration_time_apply_delay = par->integration_time_apply_delay;
	limits->again_apply_delay = par->again_apply_delay;
	limits->dgain_apply_delay = par->dgain_apply_delay;
	limits->min_integration_time = par->min_integration_time;
	limits->max_integration_time = par->max_integration_time;
	limits->min_integration_time_short = par->min_integration_time_short;
	limits->max_integration_time_short = par->max_integration_time_short;
	limits->max_again_short = sensor->max_again_short;
	limits->max_dgain_short = sensor->max_dgain_short;
	limits->integration_time_short_apply_delay = par->integration_time_short_apply_delay;
	limits->again_short_apply_delay = par->again_short_apply_delay;
	limits->dgain_short_apply_delay = par->dgain_short_apply_delay;
	tisp_ae_par_sensor_trig(dev);

	return 0;
}

int tisp_sync_ivdc_state(int dev, int mode)
{
	tisp_par_info.sensor[dev].ivdc_mode = mode;

	return 0;
}

/* ---------------------------------- stop ---------------------------------- */

void tisp_process_deinit(int dev)
{
	int ret = tisp_event_exit(dev);

	if (ret)
		ISP_ERROR("[[ %s:%d ]] tisp_event_exit error %d\n", __func__, __LINE__, ret);
}

void tisp_activate_all(void)
{
}

void tisp_slake_all(void)
{
	tisp_wdr_process_deinit();
}

int tisp_function_clear(int dev)
{
	return 0;
}

static void tisp_stop(int dev)
{
	tisp_ae_deinit(dev);
	tisp_awb_deinit(dev);
	tisp_gib_deinit(dev);
	tisp_blc_deinit(dev);
	tisp_wdr_deinit(dev);
	tisp_lsc_deinit(dev);
	tisp_dpc_deinit(dev);
	tisp_adr_deinit(dev);
	tisp_defog_deinit(dev);
	tisp_dmsc_deinit(dev);
	tisp_gamma_deinit(dev);
	tisp_mdns_deinit(dev);
	tisp_af_deinit(dev);
	tisp_ydns_deinit(dev);
	tisp_cdns_deinit(dev);
	tisp_bcsh_deinit(dev);
	tisp_ysp_deinit(dev);
	tisp_sdns_deinit(dev);
	tisp_hldc_deinit(dev);
	tisp_tstp_deinit(dev);
	tisp_clm_deinit(dev);
	tisp_ccm_deinit(dev);
	tisp_tmo_deinit(dev);
	tisp_lce_deinit(dev);
	tisp_msca_deinit(dev);
	tisp_raw_deinit(dev);

	if (m_bin) {
		if (m_bin->buf) {
			private_vfree(m_bin->buf);
			m_bin->buf = NULL;
			tparams_day[dev] = NULL;
			tparams_night[dev] = NULL;
		}
		private_kfree(m_bin);
		m_bin = NULL;
	}
	if (tparamsP[dev]) {
		private_vfree(tparamsP[dev]);
		tparamsP[dev] = NULL;
	}
	if (tsbin[dev]) {
		private_vfree(tsbin[dev]);
		tsbin[dev] = NULL;
	}
	if (dev == TISP_MAIN)
		tisp_code_destroy_tuning_node();
}

/* It may be called for a device that was not started, or is already stopped. */
int tisp_deinit(int dev)
{
	private_mutex_lock(&tisp_state_mutex);
	tisp_running[dev] = false;
	tisp_stop(dev);
	private_mutex_unlock(&tisp_state_mutex);

	return 0;
}

/* -------------------------------- suspend -------------------------------- */

/* the core's own registers, after the modules' */
static const struct {
	u32 first;
	u32 end;
} tisp_pm_regs[] = {
	{ ISP_START, ISP_START + 4 },
	{ ISP_RUN_MODE, 0x1160 },
	{ 0, 0x90 },
};

static u32 *reg_list;		/* pairs of address and value */

/* how many registers there are; each module without the function adds an error to *ret */
static u32 tisp_pm_count(int dev, int *ret)
{
	u32 num = 0;
	int i;

	for (i = 0; i < TISP_PM_NUM; i++)
		*ret += tpm_cb[i].get_regsize ? tpm_cb[i].get_regsize(dev, &num) : -EFAULT;
	for (i = 0; i < ARRAY_SIZE(tisp_pm_regs); i++)
		num += (tisp_pm_regs[i].end - tisp_pm_regs[i].first) / 4;

	return num;
}

int tisp_suspend_all(int dev)
{
	u32 num, reg;
	int ret = 0;
	u32 *p;
	int i;

	ISP_INFO("[%s %d] Enter the suspend ... \n", __func__, __LINE__);
	num = tisp_pm_count(dev, &ret);
	reg_list = private_vmalloc(num * 8);
	if (!reg_list)
		return ret - 1;
	memset(reg_list, 0, num * 8);

	p = reg_list;
	for (i = 0; i < TISP_PM_NUM; i++)
		ret += tpm_cb[i].suspend ? tpm_cb[i].suspend(dev, &p) : -EFAULT;
	for (i = 0; i < ARRAY_SIZE(tisp_pm_regs); i++) {
		for (reg = tisp_pm_regs[i].first; reg != tisp_pm_regs[i].end; reg += 4) {
			*p++ = reg;
			*p++ = system_reg_read(reg);
		}
	}
	if (p - reg_list != num * 2)
		ISP_ERROR("The amount of space allocated does not match the number of registers (size: %d %d) !!!\n",
			  (int)(p - reg_list) * 4, num * 8);

	return ret;
}

int tisp_resume_all(int dev)
{
	int ret = 0;
	u32 num;
	int i;

	ISP_INFO("[%s %d] Enter the resume ... \n", __func__, __LINE__);
	num = tisp_pm_count(dev, &ret);
	if (!reg_list) {
		ISP_ERROR("[%s %d]", __func__, __LINE__);
		return ret;
	}
	for (i = 0; i < num; i++)
		system_reg_write(reg_list[i * 2], reg_list[i * 2 + 1]);
	for (i = 0; i < TISP_PM_NUM; i++)
		ret += tpm_cb[i].resume ? tpm_cb[i].resume(dev) : -EFAULT;
	tisp_ipc_triger();
	private_vfree(reg_list);
	reg_list = NULL;

	return ret;
}

/* ---------------------------- output channels ---------------------------- */

static int tisp_channel_enable(int channel, int enable)
{
	/* the scalers' memory was used without a start, and after the stop */
	if (!tisp_state_lock(TISP_MAIN))
		return -EINVAL;
	mscaler.ch[channel].enable = enable;
	msca[channel].enable = enable;
	tisp_msca_chx_cfg_load(TISP_MAIN, channel, &msca[channel]);
	tisp_state_unlock();

	return 0;
}

int tisp_channel_main_start(int channel)
{
	return tisp_channel_enable(channel, 1);
}

int tisp_channel_main_stop(int channel)
{
	return tisp_channel_enable(channel, 0);
}

int tisp_channel_main_fifo_clear(int channel)
{
	u32 base = 0xf0000 + channel * 0x100;

	system_reg_write(base + 0x19c, 1);
	system_reg_write(base + 0x1a0, 1);
	system_reg_write(base + 0x1a4, 1);
	system_reg_write(base + 0x1a8, 1);

	return 0;
}

/* takes effect with the channel's start */
int tisp_channel_main_attr_set(int channel, const struct tisp_channel_attr *attr)
{
	struct tisp_msca_par *par = &msca[channel];

	par->fcrop_x = attr->fcrop_enable ? attr->fcrop_x : 0;
	par->fcrop_y = attr->fcrop_enable ? attr->fcrop_y : 0;
	par->fcrop_width = attr->fcrop_width;
	par->fcrop_height = attr->fcrop_height;

	par->enable = attr->scaler_enable;
	par->width = attr->scaler_enable ? attr->scaler_width : par->fcrop_width;
	par->height = attr->scaler_enable ? attr->scaler_height : par->fcrop_height;

	par->crop_x = attr->crop_enable ? attr->crop_x : 0;
	par->crop_y = attr->crop_enable ? attr->crop_y : 0;
	par->crop_width = attr->crop_enable ? attr->crop_width : par->width;
	par->crop_height = attr->crop_enable ? attr->crop_height : par->height;

	mscaler.width = tisp_par_info.sensor[TISP_MAIN].width;
	mscaler.height = tisp_par_info.sensor[TISP_MAIN].height;

	return 0;
}

/* --------------------------------- events --------------------------------- */

#define TISP_EVENT_QUEUE	80

int event_busy[TISP_PIPE_NUM];
int event_empty[TISP_PIPE_NUM];
static spinlock_t event_slock[TISP_PIPE_NUM];
static tisp_event_cb cb[TISP_PIPE_NUM][TISP_EVENT_NUM];

static struct {
	struct completion ready;		/* completed once per queued event */
	struct tisp_event event[TISP_EVENT_QUEUE];
	struct list_head queued;
	struct list_head free;
} tevent_info[TISP_PIPE_NUM];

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
	private_spin_lock_init(&event_slock[dev]);

	return 0;
}

int tisp_event_set_cb(int dev, int id, void *func)
{
	cb[dev][id] = func;

	return 0;
}

int tisp_event_push(int dev, struct tisp_event *event)
{
	struct tisp_event *e;
	unsigned long flags;

	__private_spin_lock_irqsave(&event_slock[dev], &flags);
	if (list_empty(&tevent_info[dev].free)) {
		event_busy[dev]++;
		private_spin_unlock_irqrestore(&event_slock[dev], flags);
		return -1;
	}
	e = list_first_entry(&tevent_info[dev].free, struct tisp_event, list);
	list_del(&e->list);
	e->id = event->id;
	memcpy(e->arg, event->arg, sizeof(e->arg));
	list_add_tail(&e->list, &tevent_info[dev].queued);
	private_complete(&tevent_info[dev].ready);
	private_spin_unlock_irqrestore(&event_slock[dev], flags);

	return 0;
}

int tisp_event_exit(int dev)
{
	struct tisp_event event = { .id = TISP_EVENT_EXIT };	/* the rest was not initialised */

	/* nobody to wake up, and no lists, before the first tisp_event_init() */
	if (tevent_info[dev].free.next)
		tisp_event_push(dev, &event);

	return 0;
}

int tisp_event_process(int dev)
{
	struct tisp_event *e;
	unsigned long flags;
	tisp_event_cb func;
	int ret;

	/* it wakes up now and then for the thread to see that it should stop */
	ret = private_wait_for_completion_timeout(&tevent_info[dev].ready, 20);
	if (ret == -ERESTARTSYS) {
		ISP_ERROR("%s,%d: wake up by signal\n", __func__, __LINE__);
		return 0;
	}
	if (!ret)
		return 0;

	__private_spin_lock_irqsave(&event_slock[dev], &flags);
	if (list_empty(&tevent_info[dev].queued)) {
		event_empty[dev]++;
		private_spin_unlock_irqrestore(&event_slock[dev], flags);
		return -1;
	}
	e = list_first_entry(&tevent_info[dev].queued, struct tisp_event, list);
	list_del(&e->list);
	private_spin_unlock_irqrestore(&event_slock[dev], flags);

	func = cb[dev][e->id];
	if (func)
		func(dev, e->arg[0], e->arg[1], e->arg[2], e->arg[3]);

	__private_spin_lock_irqsave(&event_slock[dev], &flags);
	list_add_tail(&e->list, &tevent_info[dev].free);
	private_spin_unlock_irqrestore(&event_slock[dev], flags);

	return 0;
}
