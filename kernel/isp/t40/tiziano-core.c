/*
 * The T40 ISP firmware's core: start and stop of the two devices, the tuning
 * files and the event queues.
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

#include <txx-funcs.h>
#include "tiziano-math.h"
#include "tiziano-modules.h"

struct tisp_par_info tisp_par_info;
struct tisp_sensor_ctrl sensor_ctrl_main;
struct tisp_info tispinfo;
struct tisp_info tispSecdInfo;
struct tisp_mscaler mscaler_s0;
struct tisp_mscaler mscaler_s1;
int tiziano_enable[TISP_DEV_NUM];

/*
 * The life of all that is only there between tisp_*_init() and tisp_deinit(),
 * or between tisp_enable_tuning() and tisp_disable_tuning().  Those four hold
 * the lock, as does everything that comes from user space and uses the memory.
 * The original has neither the lock nor a check: such calls go through null
 * pointers before the first start and through freed memory after a stop.
 *
 * The lock is taken after tx_isp_device's mlock and after algo_mlock.  It must
 * not be held while a thread or a work is stopped or something is waited for
 * that an interrupt does, nor when the sensor's driver is called, since that
 * may come back to ispcore_sync_sensor_attr().  Interrupts and the firmware's
 * threads don't take it: they are stopped before tisp_deinit().
 */
static DEFINE_MUTEX(tisp_life);

void tisp_life_lock(void)
{
	private_mutex_lock(&tisp_life);
}

void tisp_life_unlock(void)
{
	private_mutex_unlock(&tisp_life);
}
int deir_en[2];

struct tisp_tuning *tparamsN[2];
struct tisp_tuning *tparams_day[2];
struct tisp_tuning *tparams_night[2];
struct tisp_tparams_status *tparams_status[2];
struct tisp_bin_info *tsbin[2];

/* The modules have a function for each device. */
#define TISP_BY_DEV(dev, module, func, ...)			\
	((dev) == TISP_MAIN ? tisp_##module##_main_##func(__VA_ARGS__) : \
			      tisp_##module##_sec_##func(__VA_ARGS__))

/* --------------------------- colour matrices ---------------------------- */

void cm_control(const s32 *in, u32 sat, s32 *out)
{
	static const u32 luma[3] = { 0x4c8b, 0x9646, 0x1d2f };
	static const u32 rest[3] = { 0xb375, 0x69ba, 0xe2d1 };
	s32 m[9];
	int row, col, k;

	for (row = 0; row < 3; row++)
		for (col = 0; col < 3; col++)
			m[row * 3 + col] = row == col ?
				luma[col] + ((sat * rest[col]) >> 8) :
				luma[col] - ((sat * luma[col]) >> 8);

	for (row = 0; row < 3; row++) {
		for (col = 0; col < 3; col++) {
			s32 sum = 0;

			/* the multiplication is for unsigned numbers */
			for (k = 0; k < 3; k++) {
				s32 a = in[row * 3 + k], b = m[k * 3 + col];
				u32 product = fix_point_mult2_32(16, abs(a) << 6, abs(b));

				sum += (a < 0) != (b < 0) ? -product : product;
			}
			out[row * 3 + col] = sum < 0 ? -(-sum >> 6) : sum >> 6;
		}
	}
}

/* ------------------------------- updates -------------------------------- */

int tisp_main_long_again_update(void)
{
	return 0;
}

int tisp_sec_long_again_update(void)
{
	return 0;
}

static void tisp_long_tgain_update(int dev, u64 gain)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS(dev));

	if (!(bypass & TOP_BYPASS_YSP))
		tisp_ysp_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_YDNS))
		tisp_ydns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_CDNS))
		tisp_cdns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_GIB))
		tisp_gib_a_gian_update(dev, gain);
	if (!(bypass & TOP_BYPASS_BLC))
		tisp_blc_ag_long_frame_update(dev, gain);
	if (!(bypass & TOP_BYPASS_LSC))
		TISP_BY_DEV(dev, lsc, gain_update, gain);
	if (!(bypass & TOP_BYPASS_ADR))
		tisp_adr_tgain_update(gain, dev);
	if (!(bypass & TOP_BYPASS_DPC))
		tisp_dpc_refresh(dev, gain);
	if (dev == TISP_MAIN && !(bypass & TOP_BYPASS_LCE))
		tisp_lce_tgain_update(dev, gain);
	if (!(bypass & TOP_BYPASS_WDR))
		TISP_BY_DEV(dev, wdr, long_tgain_update, gain);
	if (!(bypass & TOP_BYPASS_DMSC))
		tisp_dmsc_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_MDNS))
		tisp_mdns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_YDNS))	/* again */
		tisp_ydns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_SDNS))
		tisp_sdns_refresh(dev, gain);
	if ((bypass & TOP_BYPASS_AWB) != TOP_BYPASS_AWB)
		tisp_awb_tgain_update(dev, gain);
}

int tisp_sec_long_tgain_update(u64 gain)
{
	tisp_long_tgain_update(TISP_SEC, gain);

	return 0;
}

int tisp_main_long_tgain_update(u64 gain)
{
	tisp_long_tgain_update(TISP_MAIN, gain);

	return 0;
}

static void tisp_short_tgain_update(int dev, u64 gain)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS(dev));

	if (!(bypass & TOP_BYPASS_BLC))
		tisp_blc_ag_short_frame_update(dev, gain);
	if (!(bypass & TOP_BYPASS_WDR))
		TISP_BY_DEV(dev, wdr, short_tgain_update, gain);
}

int tisp_sec_short_tgain_update(u64 gain)
{
	tisp_short_tgain_update(TISP_SEC, gain);

	return 0;
}

int tisp_main_short_tgain_update(u64 gain)
{
	tisp_short_tgain_update(TISP_MAIN, gain);

	return 0;
}

static void tisp_dev_ct_update(int dev, u64 ct)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS(dev));

	if (!(bypass & TOP_BYPASS_CCM))
		TISP_BY_DEV(dev, ccm, ct_update, ct);
	if (!(bypass & TOP_BYPASS_LSC))
		TISP_BY_DEV(dev, lsc, ct_update, ct);
	if (!(bypass & TOP_BYPASS_BCSH))
		TISP_BY_DEV(dev, bcsh, ct_update, ct);
	if (!(bypass & TOP_BYPASS_CLM))
		tisp_clm_ct_update(dev, ct);
}

int tisp_ct_update(u64 ct)
{
	tisp_dev_ct_update(TISP_MAIN, ct);

	return 0;
}

int tisp_ct_sec_update(u64 ct)
{
	tisp_dev_ct_update(TISP_SEC, ct);

	return 0;
}

static void tisp_long_ev_update(int dev, u64 ev)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS(dev));

	if (!(bypass & TOP_BYPASS_GAMMA))
		tisp_gamma_ev_stren(dev, ev);
	if ((bypass & TOP_BYPASS_AWB) != TOP_BYPASS_AWB)
		TISP_BY_DEV(dev, awb, ev_update, ev);
	if (!(bypass & TOP_BYPASS_CCM))
		TISP_BY_DEV(dev, ccm, ev_update, ev);
	if (!(bypass & TOP_BYPASS_ADR))
		tisp_adr_ev_update(ev, dev);
	if (!(bypass & TOP_BYPASS_DEFOG))
		tisp_defog_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_BCSH))
		TISP_BY_DEV(dev, bcsh, ev_update, ev);
	if (!(bypass & TOP_BYPASS_WDR))
		TISP_BY_DEV(dev, wdr, long_ev_update, ev);
}

static u64 ev_last;
static u64 sec_ev_last;
static u64 ev_short_last;
static u64 sec_ev_short_last;

int tisp_main_long_ev_update(u64 ev)
{
	if (ev != ev_last)
		tisp_long_ev_update(TISP_MAIN, ev);
	ev_last = ev;

	return 0;
}

/* the original compared with the other device's exposure */
int tisp_sec_long_ev_update(u64 ev)
{
	if (ev != sec_ev_last)
		tisp_long_ev_update(TISP_SEC, ev);
	sec_ev_last = ev;

	return 0;
}

int tisp_sec_short_ev_update(u64 ev)
{
	if (ev != sec_ev_short_last && !(system_reg_read(ISP_TOP_BYPASS_SEC) & TOP_BYPASS_WDR))
		tisp_wdr_sec_short_ev_update(ev);
	sec_ev_short_last = ev;

	return 0;
}

int tisp_main_short_ev_update(u64 ev)
{
	if (ev != ev_short_last && !(system_reg_read(ISP_TOP_BYPASS_MAIN) & TOP_BYPASS_WDR))
		tisp_wdr_main_short_ev_update(ev);
	ev_short_last = ev;

	return 0;
}

int tisp_main_ae_ir_update(void)
{
	return 0;
}

int tisp_sec_ae_ir_update(void)
{
	return 0;
}

/* ----------------------------- tuning files ----------------------------- */

#define TISP_FILE_VERSION	"4.01"
#define TISP_FILE_VERSION_PARTS	"5.01"	/* only some of the blocks */
#define TISP_FILE_FLAG		"header0"

/*
 * A tuning file: this header, then the parameters for day and for night.  With
 * "parts" it is a struct tisp_tparams_status, then its blocks for the day and
 * its blocks for the night, in the order of tisp_parts[].
 */
struct tisp_file_header {
	char version[8];
	char flag[8];
	u32 len;		/* of what the checksum covers */
	u32 crc;
};

#define TISP_PART(block, field)	\
	{ TISP_BLOCK_##block, offsetof(struct tisp_tuning, field), \
	  sizeof(((struct tisp_tuning *)0)->field) }
static const struct {
	u32 block;		/* the status bit */
	u32 offset;
	u32 size;
} tisp_parts[] = {
	TISP_PART(TOP, top),
	TISP_PART(BLC, blc),
	TISP_PART(LSC, lsc),
	TISP_PART(AWB, awb),
	TISP_PART(WDR, wdr),
	TISP_PART(DPC, dpc),
	TISP_PART(GIB, gib),
	TISP_PART(ADR, adr),
	TISP_PART(DMSC, dmsc),
	TISP_PART(CCM, ccm),
	TISP_PART(GAMMA, gamma),
	TISP_PART(DEFOG, defog),
	TISP_PART(MDNS, mdns),
	TISP_PART(YDNS, ydns),
	TISP_PART(BCSH, bcsh),
	TISP_PART(CLM, clm),
	TISP_PART(YSP, ysp),
	TISP_PART(SDNS, sdns),
	TISP_PART(CDNS, cdns),
	TISP_PART(HLDC, hldc),
	TISP_PART(LCE, lce),
	TISP_PART(TSTP, other),
	TISP_PART(AE, ae),
	TISP_PART(AF, af),
};

/* how much of a file the blocks in "status" are */
static u32 tisp_parts_size(u32 status)
{
	u32 size = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(tisp_parts); i++)
		if (status & 1u << tisp_parts[i].block)
			size += tisp_parts[i].size;

	return size;
}

/* Take the blocks in "status" from the file; returns what follows them. */
const void *tiziano_load_custom(u32 status, struct tisp_tuning *t, const void *data)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(tisp_parts); i++) {
		if (status & 1u << tisp_parts[i].block) {
			memcpy((u8 *)t + tisp_parts[i].offset, data, tisp_parts[i].size);
			data += tisp_parts[i].size;
		}
	}

	return data;
}

int tiziano_save_to_local(int dev, int parts, const void *data, struct tisp_tparams_status *status)
{
	struct tisp_tparams_status s;

	if (parts == 1) {
		memcpy(&s, data, sizeof(s));
		data = tiziano_load_custom(s.day, tparams_day[dev], data + sizeof(s));
		tiziano_load_custom(s.night, tparams_night[dev], data);
		if (status)
			*status = s;
	} else {
		memcpy(tparams_day[dev], data, sizeof(struct tisp_tuning));
		memcpy(tparams_night[dev], data + sizeof(struct tisp_tuning),
		       sizeof(struct tisp_tuning));
		memset(status, 0xff, sizeof(*status));
	}

	return 0;
}

/* The chip's registers are here, below and above it is memory. */
#define SOC_REG_START	0x10000000
#define SOC_REG_END	0x20000000

int tiziano_parse_regs(int dev, const struct tisp_file_regs *regs)
{
	u32 addr;
	int i;

	if (regs->num > TISP_FILE_REG_NUM) {
		ISP_WARNING("The number of regs in bin files exceeds the upper limit!!!\n");
		return -1;
	}
	for (i = 0; i < regs->num; i++) {
		addr = regs->reg[i].addr;
		/* a file could write anywhere */
		if (addr < SOC_REG_START || addr >= SOC_REG_END || (addr & 3)) {
			ISP_WARNING("There is no register 0x%x\n", addr);
			continue;
		}
		*(volatile u32 *)CKSEG1ADDR(addr) = regs->reg[i].value;
	}

	return 0;
}

static const u32 crc_table[8] = {
	0x00000000, 0x77073096, 0xee0e612c, 0x990951ba, 0x076dc419, 0x706af48f, 0xe963a535, 0x9e6495a3,
};

static u32 tisp_file_crc(const u32 *data, u32 num)
{
	u32 crc = 0;

	for (; num; num--, data++)
		crc ^= *data ^ crc_table[(crc ^ *data) & 7];

	return crc;
}

/* Read a whole file into a new buffer. */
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
	if (ret < 0) {			/* was not checked */
		ISP_ERROR("[[ %s:%d ]] Failed to read %s\n", __func__, __LINE__, path);
		private_vfree(buf);
		return NULL;
	}
	*len = size;

	return buf;
}

/*
 * The parameters in a file of "size" bytes, if it is a good one; "parts" gets 1
 * if it doesn't have all the blocks.  The lengths were not checked.
 */
static const void *tisp_file_check(const void *buf, u32 size, int *parts)
{
	const struct tisp_file_header *h = buf;
	const void *data = buf + sizeof(*h);
	struct tisp_tparams_status s;
	u32 need;

	if (size < sizeof(*h) + sizeof(s)) {
		ISP_ERROR("[[ %s:%d ]] The size of file has been modify!\n", __func__, __LINE__);
		return NULL;
	}
	size -= sizeof(*h);
	*parts = !strncmp(TISP_FILE_VERSION_PARTS, h->version, sizeof(h->version));
	if (!*parts && strncmp(TISP_FILE_VERSION, h->version, sizeof(h->version))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The version of bin doesn't match with driver! \t####\n");
		ISP_ERROR("#### The version of bin is %.8s, the driver is %s or %s ####\n",
			  h->version, TISP_FILE_VERSION, TISP_FILE_VERSION_PARTS);
		ISP_ERROR("####################################################################\n");
		return NULL;
	}
	if (strncmp(TISP_FILE_FLAG, h->flag, sizeof(h->flag))) {
		ISP_ERROR("####################################################################\n");
		ISP_ERROR("#### The first flag of bin doesn't match with driver! ####\n");
		ISP_ERROR("####################################################################\n");
		return NULL;
	}
	if (h->len > size || tisp_file_crc(data, h->len / 4) != h->crc) {
		ISP_ERROR("[[ %s:%d ]] Failed to CRC sensor setting!\n", __func__, __LINE__);
		return NULL;
	}
	if (*parts) {
		memcpy(&s, data, sizeof(s));
		need = sizeof(s) + tisp_parts_size(s.day) + tisp_parts_size(s.night);
	} else {
		need = 2 * sizeof(struct tisp_tuning);
	}
	if (need > size) {
		ISP_ERROR("[[ %s:%d ]] The size of file has been modify!\n", __func__, __LINE__);
		return NULL;
	}

	return data;
}

/* Turn off what the temporal noise reduction needs memory for; "opt" is 1 or 2. */
static void tisp_save_memory(struct tisp_tuning *t, int opt)
{
	t->mdns[TISP_MDNS_ENABLE] &= opt == 1 ? ~1 : ~3;
	t->mdns[TISP_MDNS_ENABLE2] &= ~1;
}

/* May the running device "dev" use a file with these blocks? */
static int tisp_file_fits(int dev, struct tisp_tparams_status s)
{
	const struct tisp_tparams_status *old = tparams_status[dev];

	if (!(old->day & TOP_BYPASS_LCE)) {
		s.day &= ~TOP_BYPASS_LCE;
		s.night &= ~TOP_BYPASS_LCE;
	}
	if (!(s.day & s.night & 1u << TISP_BLOCK_TOP)) {
		ISP_ERROR("The Bin file must contain TOP!\n");
		return -1;
	}
	if ((s.day & ~old->day) || (s.night & ~old->night)) {
		ISP_ERROR("Some modules in the bin file are not initialized!\n");
		return -1;
	}

	return 0;
}

static int tisp_load_parameters(int dev, struct tisp_tparams_status *status,
				const struct tisp_bin_switch *bin, bool running)
{
	struct tisp_bin_info *info = tsbin[dev];
	struct tisp_tparams_status s = { ~0, ~0 };
	const struct tisp_file_header *h;
	const void *data;
	int parts, opt;
	void *buf;
	u32 size;

	buf = tisp_file_read(bin->path, &size);
	data = buf ? tisp_file_check(buf, size, &parts) : NULL;
	if (!data) {
		if (running)
			ISP_ERROR("[[ %s:%d ]] no bin file on the system!!!\n", __func__, __LINE__);
		if (buf)
			private_vfree(buf);
		return -1;
	}
	/* was looked at when the parameters in use were already overwritten */
	if (parts)
		memcpy(&s, data, sizeof(s));
	if (running && tisp_file_fits(dev, s)) {
		private_vfree(buf);
		return -1;
	}

	h = buf;
	strlcpy(info->version, h->version, sizeof(info->version));
	strlcpy(info->path, bin->path, sizeof(info->path));
	tiziano_save_to_local(dev, parts, data, status);
	if (!bin->enable)
		info->status = *status;

	opt = get_isp_memopt() >> (dev * 4) & 0xf;
	if (opt == 1 || opt == 2) {
		tisp_save_memory(tparams_day[dev], opt);
		tisp_save_memory(tparams_night[dev], opt);
	}
	tiziano_parse_regs(dev, &tparams_day[dev]->other.regs);
	tiziano_parse_regs(dev, &tparams_night[dev]->other.regs);
	private_vfree(buf);

	return 0;
}

/* Read the tuning file bin->path; "status" gets the blocks that it has. */
int tiziano_load_parameters(int dev, struct tisp_tparams_status *status,
			    const struct tisp_bin_switch *bin)
{
	return tisp_load_parameters(dev, status, bin, false);
}

/* Turn a block off in all parameters, with WDR and without. */
static void tisp_block_disable(int dev, enum tisp_block block)
{
	struct tisp_tuning *sets[] = { tparamsN[dev], tparams_day[dev], tparams_night[dev] };
	int i;

	for (i = 0; i < ARRAY_SIZE(sets); i++) {
		sets[i]->top.bypass[block] = 1;
		sets[i]->top.bypass_wdr[block] = 1;
	}
}

/* Another tuning file; tisp_day_or_night_s_ctrl() takes it into use. */
int tisp_core_switch_bin(int dev, struct tisp_bin_switch *bin)
{
	struct tisp_tparams_status status = { 0 };
	int ret;

	/* the path comes from the user, and there may have been no init yet: was not checked */
	if (dev < 0 || dev >= TISP_PIPE_NUM || !tparams_status[dev])
		return -1;
	bin->path[sizeof(bin->path) - 1] = '\0';

	ret = tisp_load_parameters(dev, &status, bin, true);
	if (ret)
		return ret;
	if (!(tparams_status[dev]->day & TOP_BYPASS_LCE))
		tisp_block_disable(dev, TISP_BLOCK_LCE);
	TISP_BY_DEV(dev, tstp, deinit);
	TISP_BY_DEV(dev, tstp, init);

	return 0;
}

/* ----------------------------- start and stop --------------------------- */

static int adr_init[2], wdr_init[2];	/* the module was started */
static bool wdr_running[2];		/* wdr_init stays until tisp_slake_all() */

/* a block's statistics: memory for the hardware, in four parts */
static int tisp_stat_alloc(struct tisp_stat_buf *buf, u32 addr_reg, u32 size, u32 step)
{
	void *mem = private_kmalloc(size, GFP_KERNEL);
	int i;

	if (!mem)
		return -ENOMEM;
	for (i = 0; i < 4; i++)
		system_reg_write(addr_reg + i * 4, virt_to_phys(mem) + i * step);
	buf->count = 4;
	buf->vaddr = mem;
	buf->paddr = virt_to_phys(mem);

	return 0;
}

/* AE has a second set of four parts for the histograms. */
#define AE_HIST_OFFSET	0x4000
#define AE_HIST_STEP	0x800

static int tisp_stats_init(int dev, struct tisp_info *info)
{
	u32 reg = 0x1902c + dev * 0x200;
	int i;

	if (tisp_stat_alloc(&info->ae, reg, 0x6000, 0x1000))
		return -ENOMEM;
	info->ae_hist.count = 4;
	info->ae_hist.vaddr = info->ae.vaddr + AE_HIST_OFFSET;
	info->ae_hist.paddr = info->ae.paddr + AE_HIST_OFFSET;
	for (i = 0; i < 4; i++)
		system_reg_write(reg + 0x10 + i * 4, info->ae_hist.paddr + i * AE_HIST_STEP);
	system_reg_write(reg + 0x20, 0x33);

	reg = 0x1803c + dev * 0x200;
	if (tisp_stat_alloc(&info->awb, reg, 0x20000, 0x8000))
		return -ENOMEM;
	system_reg_write(reg + 0x10, 3);
	TISP_BY_DEV(dev, awb, sel_en, 0);

	reg = 0x9510 + dev * 0x800;
	if (tisp_stat_alloc(&info->adr, reg + 4, 0x4000, 0x1000))
		return -ENOMEM;
	system_reg_write(reg, 3);

	reg = 0xc28c + dev * 0x400;
	if (tisp_stat_alloc(&info->defog, reg + 4, 0x2000, 0x800))
		return -ENOMEM;
	system_reg_write(reg, 3);

	reg = 0x1a0cc + dev * 0x200;
	if (tisp_stat_alloc(&info->af, reg, 0x4000, 0x1000))
		return -ENOMEM;
	system_reg_write(reg + 0x10, 3);

	return 0;
}

/*
 * Only -ENOMEM ends the start: the other values were always ignored, and some
 * of them only say that the picture's size doesn't suit the module.
 */
static int tisp_modules_init(int dev, const struct tisp_sensor_info *sensor, u32 bypass)
{
	u32 width = tisp_par_info.sensor[dev].width;
	u32 height = tisp_par_info.sensor[dev].height;
	struct tisp_tparams_status *status = tparams_status[dev];

	if ((status->day & 1u << TISP_BLOCK_AE) &&
	    TISP_BY_DEV(dev, ae, init, width, height) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_AWB) &&
	    TISP_BY_DEV(dev, awb, init, width, height) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_BLC) &&
	    tisp_blc_init(dev) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_GIB) &&
	    tisp_gib_init(dev) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_LSC) &&
	    TISP_BY_DEV(dev, lsc, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_DPC) &&
	    TISP_BY_DEV(dev, dpc, init) == -ENOMEM)
		return -ENOMEM;
	if (status->day & TOP_BYPASS_ADR) {
		if (TISP_BY_DEV(dev, adr, init, width, height) == -ENOMEM)
			return -ENOMEM;
		adr_init[dev] = 1;
	}
	if ((status->day & TOP_BYPASS_DMSC) &&
	    TISP_BY_DEV(dev, dmsc, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_GAMMA) &&
	    TISP_BY_DEV(dev, gamma, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_DEFOG) &&
	    tisp_defog_init(dev, width, height) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_LCE) &&
	    tisp_lce_init(dev, width, height, sensor->dual.sensor_num)) {
		/* the picture is too large for it */
		tisp_block_disable(dev, TISP_BLOCK_LCE);
		status->day &= ~TOP_BYPASS_LCE;
		system_reg_write(ISP_TOP_BYPASS(dev), bypass | TOP_BYPASS_LCE);
	}
	if ((status->day & TOP_BYPASS_MDNS) &&
	    TISP_BY_DEV(dev, mdns, init, width, height) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & 1u << TISP_BLOCK_AF) &&
	    TISP_BY_DEV(dev, af, init, width, height) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_YDNS) &&
	    TISP_BY_DEV(dev, ydns, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_CDNS) &&
	    TISP_BY_DEV(dev, cdns, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_SDNS) &&
	    TISP_BY_DEV(dev, sdns, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_YSP) &&
	    TISP_BY_DEV(dev, ysp, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_BCSH) &&
	    TISP_BY_DEV(dev, bcsh, init, 2) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_CCM) &&
	    TISP_BY_DEV(dev, ccm, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_CLM) &&
	    TISP_BY_DEV(dev, clm, init) == -ENOMEM)
		return -ENOMEM;
	if ((status->day & TOP_BYPASS_HLDC) &&
	    TISP_BY_DEV(dev, hldc, init) == -ENOMEM)
		return -ENOMEM;
	TISP_BY_DEV(dev, gsm, init);
	TISP_BY_DEV(dev, tstp, init);

	return 0;
}

/* the last bits to be released are the ones that start WDR */
void tisp_wdr_release(void)
{
	static const u32 bits[] = { 0x00002000, 0x00004000, 0x10000000, 0x20000000 };
	int i;

	for (i = 0; i < ARRAY_SIZE(bits); i++)
		system_reg_write(ISP_WDR_CTL, system_reg_read(ISP_WDR_CTL) & ~bits[i]);
}

/* only device 0 can start with WDR */
static int tisp_wdr_start(void)
{
	if (tisp_stat_alloc(&tispinfo.wdr, ISP_WDR_STAT_ADDR, 0x6000, 0x1800))
		return -ENOMEM;
	system_reg_write(ISP_WDR_STAT_CTL, 3);
	if (tisp_wdr_main_init(tisp_par_info.sensor[0].width,
			       tisp_par_info.sensor[0].height) == -ENOMEM)
		return -ENOMEM;
	wdr_init[TISP_MAIN] = 1;
	wdr_running[TISP_MAIN] = true;

	tisp_lsc_wdr_en(TISP_MAIN, 1);
	tisp_ae_wdr_en(TISP_MAIN, 1);
	tisp_ccm_wdr_en(TISP_MAIN, 1);
	tisp_bcsh_wdr_en(TISP_MAIN, 1);
	tisp_gamma_wdr_en(TISP_MAIN, 1);
	tisp_dmsc_wdr_en(TISP_MAIN, 1);
	tisp_mdns_wdr_en(TISP_MAIN, 1);
	tisp_ysp_wdr_en(TISP_MAIN, 1);
	tisp_sdns_wdr_en(TISP_MAIN, 1);
	tisp_cdns_wdr_en(TISP_MAIN, 1);
	tisp_ydns_wdr_en(TISP_MAIN, 1);
	tisp_lce_wdr_en(TISP_MAIN, 1);
	tisp_defog_wdr_en(TISP_MAIN, 1);
	system_reg_write(ISP_WDR_CTL, WDR_CTL_START);
	tisp_adr_linear_switch(TISP_MAIN, 1);
	tisp_dpc_wdr_en(TISP_MAIN, 1);
	tisp_wdr_release();

	return 0;
}

/* Memory that a failed start left is used again; it was lost. */
static int tisp_buffer_alloc(void *buf, u32 size)
{
	void **p = buf;

	if (!*p)
		*p = private_vmalloc(size);
	if (!*p)		/* was not checked */
		return -ENOMEM;
	memset(*p, 0, size);

	return 0;
}

static void tisp_buffer_free(void *buf)
{
	void **p = buf;

	if (*p) {
		private_vfree(*p);
		*p = NULL;
	}
}

static void tisp_bayer_init(int dev, const struct tisp_sensor_info *sensor)
{
	u32 bayer = sensor->bayer & TISP_BAYER_MASK;
	u32 bits = (int)sensor->bayer >> 8 & 0x300;	/* TISP_INPUT() */

	if (bayer < TISP_BAYER_RGBIR) {
		system_reg_write(ISP_BAYER(dev), bayer);
		deir_en[dev] = 0;
	} else if (bayer < TISP_BAYER_NUM) {
		/* the input's kind, too, for device 1 */
		system_reg_write(ISP_BAYER(dev), (dev == TISP_MAIN ? bayer : sensor->bayer) + 4);
		deir_en[dev] = 1;
	} else {
		ISP_ERROR("[[ %s:%d ]] Not support this bayer!!!\n", __func__, __LINE__);
	}
	if (sensor->wdr_en == 1)
		bits |= ISP_BAYER_WDR;
	system_reg_write(ISP_BAYER(dev), system_reg_read(ISP_BAYER(dev)) | bits);
}

static void tisp_modules_deinit(int dev);
static void tisp_memory_free(int dev);

/* Is there everything that "need" says?  With the lock held. */
bool tisp_has(int dev, u32 need)
{
	u32 blocks;

	if ((need & TISP_NEED_TUNING) && !tisp_tattr)
		return false;
	need &= ~TISP_NEED_TUNING;
	if (!need)
		return true;
	/* the interface knows a third device, for which there is no firmware */
	if ((unsigned int)dev >= TISP_PIPE_NUM || !tiziano_enable[dev])
		return false;
	/* the modules in tisp_modules_init(): only those that the tuning file has */
	blocks = tparams_status[dev]->day & ~TOP_BYPASS_WDR;
	if (blocks & TOP_BYPASS_AWB)
		blocks |= TOP_BYPASS_AWB;
	if (wdr_running[dev])
		blocks |= TOP_BYPASS_WDR;
	return !(need & ~TISP_NEED_FW & ~blocks);
}

/* Take the lock if there is everything that "need" says, until tisp_life_unlock(). */
int tisp_hold(int dev, u32 need)
{
	tisp_life_lock();
	if (tisp_has(dev, need))
		return 0;
	tisp_life_unlock();
	return -EPERM;
}

static int tisp_dev_init(int dev, struct tisp_sensor_info *sensor, char *path)
{
	static const struct {
		u16 ctl, ctl2;		/* registers */
		u16 linear, wdr;	/* values for the first */
	} top[2] = {
		{ ISP_TOP_CTL_MAIN, ISP_TOP_CTL2_MAIN, 0x3bb, 0x2fb },
		{ ISP_TOP_CTL_SEC, ISP_TOP_CTL2_SEC, 0x39b, 0x0db },
	};
	struct tisp_info *info = dev == TISP_MAIN ? &tispinfo : &tispSecdInfo;
	struct tisp_mscaler *msca = dev == TISP_MAIN ? &mscaler_s0 : &mscaler_s1;
	struct tisp_sensor_info *par = &tisp_par_info.sensor[dev];
	bool wdr = sensor->wdr_en == 1;
	struct tisp_bin_switch bin;
	struct tisp_tuning *t;
	u32 bypass, ctl2;
	int i;

	memset(info, 0, sizeof(*info));
	memcpy(par, sensor, sizeof(*par));

	if (tisp_buffer_alloc(&tsbin[dev], sizeof(*tsbin[dev])) ||
	    tisp_buffer_alloc(&tparamsN[dev], sizeof(*tparamsN[dev])) ||
	    tisp_buffer_alloc(&tparams_day[dev], sizeof(*tparams_day[dev])) ||
	    tisp_buffer_alloc(&tparams_night[dev], sizeof(*tparams_night[dev])) ||
	    tisp_buffer_alloc(&tparams_status[dev], sizeof(*tparams_status[dev])))
		return -1;

	bin.enable = 0;
	if (path[0])
		strlcpy(bin.path, path, sizeof(bin.path));
	else
		snprintf(bin.path, sizeof(bin.path), "/etc/sensor/%.*s-t40.bin",
			 (int)sizeof(par->name), par->name);
	i = tiziano_load_parameters(dev, tparams_status[dev], &bin);
	strlcpy(path, bin.path, sizeof(bin.path));
	if (!i) {
		memcpy(tparamsN[dev], tparams_day[dev], sizeof(*tparamsN[dev]));
	} else {
		ISP_ERROR("[[ %s:%d ]] no bin file on the system!!!\n", __func__, __LINE__);
		/* device 1 goes on without, with zeros for parameters */
		if (dev == TISP_MAIN)
			return -1;
	}
	if (TISP_INPUT(sensor->bayer) == TISP_INPUT_YUV)
		tisp_block_disable(dev, TISP_BLOCK_RGB2YUV);

	system_reg_write(ISP_FRAME_SIZE(dev), sensor->width << 16 | sensor->height);
	info->width = sensor->width;
	info->height = sensor->height;
	tisp_bayer_init(dev, sensor);

	sensor_init(&sensor_ctrl_main, dev);
	system_reg_write(ISP_CSC_TRIG(dev), 0x1f);
	system_reg_write(ISP_CSC_CTL(dev), 0);
	tisp_set_csc_version(dev, 2);
	if (TISP_INPUT(sensor->bayer) == TISP_INPUT_YUV)
		tisp_yuv_input_set_csc_version(dev);

	t = tparamsN[dev];
	bypass = tisp_top_bits(0x7fffffff, wdr ? t->top.bypass_wdr : t->top.bypass);
	if (wdr)
		bypass &= ~TOP_BYPASS_WDR;
	ctl2 = tisp_top_bits(0x7fffffff, wdr ? t->top.ctl_wdr : t->top.ctl);
	bypass |= ~TOP_BYPASS_MASK;
	if (tparams_status[dev]->day)
		bypass |= ~tparams_status[dev]->day & TOP_BYPASS_MASK;
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);
	system_reg_write(top[dev].ctl2, ctl2 & 0xffffff);
	if (dev == TISP_MAIN)
		system_reg_write(ISP_IRQ_MASK, 0xffffffff);
	system_reg_write(top[dev].ctl, wdr ? top[dev].wdr : top[dev].linear);

	if (tisp_stats_init(dev, info)) {
		tisp_memory_free(dev);
		return -1;
	}
	if (tisp_modules_init(dev, sensor, bypass) ||
	    (dev == TISP_MAIN && wdr && tisp_wdr_start())) {
		ISP_ERROR("[[ %s:%d ]] no memory for the modules!!!\n", __func__, __LINE__);
		tisp_modules_deinit(dev);
		tisp_memory_free(dev);
		return -1;
	}

	for (i = 0; i < 3; i++)
		system_reg_write(0x16090 + dev * 0x1000 + i * 4, 1);
	Tzn_Msca_init_cfg(dev, par->width, par->height, msca);
	msca->joint_mode = sensor->dual.joint_mode;
	Tzn_Msca_cfg_load(dev, msca);

	if (tisp_event_init(dev))
		ISP_ERROR("[[ %s:%d ]] event init failed!!!\n", __func__, __LINE__);
	/* the white balance starts anew: the first exposure is a change for it, even if it is the last one */
	if (dev == TISP_MAIN)
		ev_last = 0;
	else
		sec_ev_last = 0;
	if (sensor->day_night == 1) {
		system_reg_write(ISP_CSC_UV_RANGE(dev), CSC_UV_GREY);
		system_reg_write(ISP_CSC_TRIG(dev), 0xffffffff);
		tisp_day_or_night_s_ctrl(dev, 1);
	}
	tiziano_enable[dev] = 1;

	return 0;
}

int tisp_main_init(struct tisp_sensor_info *sensor, char *path)
{
	int ret;

	tisp_life_lock();
	ret = tisp_dev_init(TISP_MAIN, sensor, path);
	tisp_life_unlock();
	return ret;
}

int tisp_sec_init(struct tisp_sensor_info *sensor, char *path)
{
	int ret;

	tisp_life_lock();
	ret = tisp_dev_init(TISP_SEC, sensor, path);
	tisp_life_unlock();
	return ret;
}

/* start */
void tisp_ipc_triger(void)
{
	system_reg_write(ISP_START2, 1);
	system_reg_write(ISP_START, 1);
}

/* The sensor gives pictures: from now on the updates come. */
int tisp_stream_on(const struct tisp_sensor_info *sensor)
{
	static const u16 run_mode[] = { 0, 0x13e, 0x17e, 0x1be, 0x1fe };	/* by dual.mode */
	const struct tisp_dual_info *dual = &tisp_par_info.dual;
	int dev = sensor->dev;
	struct tisp_sensor_info *info = &tisp_par_info.sensor[dev];

	info->width = sensor->width;
	info->height = sensor->height;
	info->bayer = sensor->bayer;
	info->wdr_en = sensor->wdr_en;
	info->dev = dev;
	info->day_night = 0;
	memcpy(&tisp_par_info.dual, &sensor->dual, sizeof(tisp_par_info.dual));
	memcpy(info->name, sensor->name, sizeof(info->name));

	if (dev == TISP_SEC) {
		tisp_event_set_cb(dev, TISP_EVENT_SEC_TGAIN, tisp_sec_long_tgain_update);
		tisp_event_set_cb(dev, TISP_EVENT_SEC_TGAIN_SHORT, tisp_sec_short_tgain_update);
		tisp_event_set_cb(dev, TISP_EVENT_SEC_AGAIN, tisp_sec_long_again_update);
		tisp_event_set_cb(dev, TISP_EVENT_SEC_EV, tisp_sec_long_ev_update);
		tisp_event_set_cb(dev, TISP_EVENT_SEC_EV_SHORT, tisp_sec_short_ev_update);
		tisp_event_set_cb(dev, TISP_EVENT_SEC_CT, tisp_ct_sec_update);
		tisp_event_set_cb(dev, TISP_EVENT_SEC_AE_IR, tisp_sec_ae_ir_update);
		return 0;
	}
	if (dev != TISP_MAIN)
		return 1;

	if (dual->sensor_num == 1 || dual->mode == 0) {
		system_reg_write(ISP_DUAL_MODE, 0);
		system_reg_write(ISP_DUAL_MODE2, 0);
		system_reg_write(ISP_RUN_MODE, 0x11e);
		system_reg_write(ISP_DUAL_CTL, 1);
	} else {
		system_reg_write(ISP_DUAL_MODE, 2);
		system_reg_write(ISP_DUAL_MODE2, 1);
		system_reg_write(ISP_DUAL_CTL, 1);
		if (dual->mode < ARRAY_SIZE(run_mode))
			system_reg_write(ISP_RUN_MODE, run_mode[dual->mode]);
		else
			ISP_ERROR("Can not support this Dual mode!!!\n");
	}
	tisp_event_set_cb(dev, TISP_EVENT_MAIN_TGAIN, tisp_main_long_tgain_update);
	tisp_event_set_cb(dev, TISP_EVENT_MAIN_TGAIN_SHORT, tisp_main_short_tgain_update);
	tisp_event_set_cb(dev, TISP_EVENT_MAIN_AGAIN, tisp_main_long_again_update);
	tisp_event_set_cb(dev, TISP_EVENT_MAIN_EV, tisp_main_long_ev_update);
	tisp_event_set_cb(dev, TISP_EVENT_MAIN_EV_SHORT, tisp_main_short_ev_update);
	tisp_event_set_cb(dev, TISP_EVENT_MAIN_CT, tisp_ct_update);
	tisp_event_set_cb(dev, TISP_EVENT_MAIN_AE_IR, tisp_main_ae_ir_update);

	return 0;
}

void tisp_process_init(void)
{
	int ret = tisp_code_create_tuning_node();

	if (ret)
		ISP_ERROR("[[ %s:%d ]] tisp_code_create_node error %d\n", __func__, __LINE__, ret);
}

int tisp_process_deinit(int dev)
{
	int ret = tisp_event_exit(dev);

	if (ret)
		ISP_ERROR("[[ %s:%d ]] tisp_event_exit error %d\n", __func__, __LINE__, ret);

	return 0;
}

/* nothing to do */
void tisp_activate_all(void)
{
}

/* Free what the modules allocated for both devices, if one of them used it. */
void tisp_slake_all(void)
{
	u32 used = ~system_reg_read(ISP_TOP_BYPASS_MAIN);

	used |= ~system_reg_read(ISP_TOP_BYPASS_SEC);
	memset(wdr_init, 0, sizeof(wdr_init));
	memset(adr_init, 0, sizeof(adr_init));
	if (used & TOP_BYPASS_DPC)
		dpc_remove();
	if (used & TOP_BYPASS_LCE)
		tisp_lce_remove();
	if (used & TOP_BYPASS_CDNS)
		cdns_remove();
	if (used & TOP_BYPASS_ADR)
		adr_remove();
	if (used & TOP_BYPASS_GIB)
		gib_remove();
	if (used & TOP_BYPASS_LSC)
		lsc_remove();
	if (used & TOP_BYPASS_GAMMA)
		gamma_remove();
	tisp_wdr_process_deinit();
}

/* Free the OSD pictures that are ours. */
int tisp_function_clear(int dev)
{
	struct tisp_mscaler *m = dev == TISP_MAIN ? &mscaler_s0 : &mscaler_s1;
	int ch, i;

	for (ch = 0; ch < 2; ch++) {
		for (i = 0; i < MSCA_OSD_NUM; i++) {
			struct tisp_msca_osd *osd = &m->ch[ch].osd[i];

			if (osd->addr && !osd->foreign) {
				private_kfree((void *)osd->addr);
				osd->addr = 0;
			}
		}
	}

	return 0;
}

static void tisp_stat_free(struct tisp_stat_buf *buf)
{
	if (buf->vaddr) {
		private_kfree(buf->vaddr);
		buf->vaddr = NULL;
		buf->paddr = 0;
	}
}

static void tisp_modules_deinit(int dev)
{
	TISP_BY_DEV(dev, ae, deinit);
	TISP_BY_DEV(dev, awb, deinit);
	tisp_blc_deinit(dev);
	tisp_gib_deinit(dev);
	TISP_BY_DEV(dev, lsc, deinit);
	TISP_BY_DEV(dev, dpc, deinit);
	if (adr_init[dev] == 1)
		TISP_BY_DEV(dev, adr, deinit);
	TISP_BY_DEV(dev, dmsc, deinit);
	TISP_BY_DEV(dev, gamma, deinit);
	tisp_defog_deinit(dev);
	tisp_lce_deinit(dev);
	TISP_BY_DEV(dev, mdns, deinit);
	TISP_BY_DEV(dev, af, deinit);
	TISP_BY_DEV(dev, ydns, deinit);
	TISP_BY_DEV(dev, cdns, deinit);
	TISP_BY_DEV(dev, sdns, deinit);
	TISP_BY_DEV(dev, ysp, deinit);
	TISP_BY_DEV(dev, bcsh, deinit);
	TISP_BY_DEV(dev, ccm, deinit);
	TISP_BY_DEV(dev, clm, deinit);
	TISP_BY_DEV(dev, hldc, deinit);
	TISP_BY_DEV(dev, tstp, deinit);
	wdr_running[dev] = false;
	if (wdr_init[dev] == 1) {
		if (dev == TISP_MAIN)
			tisp_wdr_main_deinit();
		else
			tisp_wdr_seco_deinit();
	}
}

static void tisp_memory_free(int dev)
{
	struct tisp_info *info = dev == TISP_MAIN ? &tispinfo : &tispSecdInfo;

	tisp_buffer_free(&tparamsN[dev]);
	tisp_buffer_free(&tparams_day[dev]);
	tisp_buffer_free(&tparams_night[dev]);
	tisp_buffer_free(&tparams_status[dev]);
	tisp_buffer_free(&tsbin[dev]);

	tisp_function_clear(dev);
	tisp_stat_free(&info->ae);
	tisp_stat_free(&info->awb);
	tisp_stat_free(&info->adr);
	tisp_stat_free(&info->defog);
	tisp_stat_free(&info->af);
	tisp_stat_free(&info->wdr);
}

/*
 * Called once more when the driver goes: the modules are only stopped if they
 * run (the second time they, and the device's class, were freed again).
 */
int tisp_deinit(int dev)
{
	if (dev != TISP_MAIN && dev != TISP_SEC) {	/* went on with a null pointer */
		ISP_WARNING("[[ %s:%d ]] can not support this vinum!!!\n", __func__, __LINE__);
		return 0;
	}

	tisp_life_lock();
	if (tiziano_enable[dev])
		tisp_modules_deinit(dev);
	tiziano_enable[dev] = 0;
	/* the modules used it until here: was the first thing to go */
	tisp_memory_free(dev);
	if (dev == TISP_MAIN)
		tisp_code_destroy_tuning_node();
	tisp_life_unlock();

	return 0;
}

int tisp_fw_process(int dev)
{
	tisp_event_process(dev);

	return 0;
}

/* Called at the frame's start: tables that may only change between two frames. */
void tisp_hardware_reg_refresh(int dev)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS(dev));

	if (!(bypass & TOP_BYPASS_GAMMA))
		tisp_gamma_set_hardware_param_reg(dev);
	if (!(bypass & TOP_BYPASS_LSC))
		tisp_lsc_set_hardware_param_reg(dev);
	if (!(bypass & TOP_BYPASS_CLM))
		tisp_clm_set_hardware_param_reg(dev);
}

/* The sensor driver changed the sensor's limits, for example with the frame rate. */
int tiziano_sync_sensor_attr(const struct tisp_sensor_info *sensor)
{
	int dev = sensor->dev;
	struct tisp_sensor_info *info = &tisp_par_info.sensor[dev];
	struct tisp_sensor_limits *limits = &sensor_ctrl_main.dev[dev];
	struct tisp_ae_ctrls *ctrls = dev == TISP_MAIN ? &tisp_ae_main_ctrls : &tisp_ae_sec_ctrls;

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
	info->max_dgain_short = tisp_math_exp2(sensor->max_dgain_short, 16, 10);
	info->integration_time_short_apply_delay = sensor->integration_time_short_apply_delay;
	info->again_short_apply_delay = sensor->again_short_apply_delay;
	info->dgain_short_apply_delay = sensor->dgain_short_apply_delay;

	ctrls->max_dgain = info->max_dgain;
	ctrls->max_dgain_short = info->max_dgain_short;
	ctrls->max_integration_time = info->max_integration_time;
	ctrls->max_integration_time_short = info->max_integration_time_short;
	ctrls->min_integration_time = info->min_integration_time;
	ctrls->min_integration_time_short = info->min_integration_time_short;

	limits->max_again = sensor->max_again;
	limits->max_dgain = sensor->max_dgain;
	limits->min_integration_time = info->min_integration_time;
	limits->max_integration_time = info->max_integration_time;
	limits->min_integration_time_short = info->min_integration_time_short;
	limits->max_integration_time_short = info->max_integration_time_short;
	limits->integration_time_apply_delay = info->integration_time_apply_delay;
	limits->again_apply_delay = info->again_apply_delay;
	limits->dgain_apply_delay = info->dgain_apply_delay;
	limits->max_again_short = sensor->max_again_short;
	limits->max_dgain_short = sensor->max_dgain_short;
	limits->integration_time_short_apply_delay = info->integration_time_short_apply_delay;
	limits->again_short_apply_delay = info->again_short_apply_delay;
	limits->dgain_short_apply_delay = info->dgain_short_apply_delay;

	return 0;
}

/* --------------------------- output channels ---------------------------- */

int tisp_channel_main_start(int channel)
{
	mscaler_s0.ch[channel].enable = 1;
	Tzn_Msca_cfg_load(TISP_MAIN, &mscaler_s0);

	return 0;
}

int tisp_channel_sec_start(int channel)
{
	mscaler_s1.ch[channel].enable = 1;
	Tzn_Msca_cfg_load(TISP_SEC, &mscaler_s1);

	return 0;
}

int tisp_channel_main_stop(int channel)
{
	mscaler_s0.ch[channel].enable = 0;
	Tzn_Msca_cfg_load(TISP_MAIN, &mscaler_s0);

	return 0;
}

int tisp_channel_sec_stop(int channel)
{
	mscaler_s1.ch[channel].enable = 0;
	Tzn_Msca_cfg_load(TISP_SEC, &mscaler_s1);

	return 0;
}

/* the queues of the buffers to fill and of the full ones, for each of the planes */
static void tisp_channel_fifo_clear(u32 base)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(base + i * 4, 1);
}

int tisp_channel_main_fifo_clear(int channel)
{
	tisp_channel_fifo_clear(0x1619c + channel * 0x100);

	return 0;
}

int tisp_channel_sec_fifo_clear(int channel)
{
	tisp_channel_fifo_clear(0x1719c + channel * 0x100);

	return 0;
}

static void tisp_channel_attr_set(struct tisp_mscaler *m, int channel,
				  const struct tisp_channel_attr *attr)
{
	struct tisp_msca_channel *c = &m->ch[channel];
	bool fcrop = attr->fcrop_enable == 1, crop = attr->crop_enable == 1;

	c->fcrop_x = fcrop ? attr->fcrop_x : 0;
	c->fcrop_y = fcrop ? attr->fcrop_y : 0;
	c->fcrop_width = fcrop ? attr->fcrop_width : m->width;
	c->fcrop_height = fcrop ? attr->fcrop_height : m->height;
	c->enable = attr->scaler_enable;
	c->width = attr->scaler_width;
	c->height = attr->scaler_height;
	c->crop_x = crop ? attr->crop_x : 0;
	c->crop_y = crop ? attr->crop_y : 0;
	c->crop_width = crop ? attr->crop_width : attr->scaler_width;
	c->crop_height = crop ? attr->crop_height : attr->scaler_height;
}

int tisp_channel_main_attr_set(int channel, const struct tisp_channel_attr *attr)
{
	tisp_channel_attr_set(&mscaler_s0, channel, attr);
	Tzn_Msca_cfg_load(TISP_MAIN, &mscaler_s0);

	return 0;
}

int tisp_channel_sec_attr_set(int channel, const struct tisp_channel_attr *attr)
{
	tisp_channel_attr_set(&mscaler_s1, channel, attr);
	Tzn_Msca_cfg_load(TISP_SEC, &mscaler_s1);

	return 0;
}

/* -------------------------------- events -------------------------------- */

#define TISP_EVENT_QUEUE	60

int event_busy[2];
static spinlock_t event_slock[2];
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

	ret = private_wait_for_completion_timeout(&tevent_info[dev].ready, 20);
	if (ret == -ERESTARTSYS) {
		ISP_ERROR("%s,%d: wake up by signal\n", __func__, __LINE__);
		return 0;
	}
	if (!ret)
		return 0;

	__private_spin_lock_irqsave(&event_slock[dev], &flags);
	if (list_empty(&tevent_info[dev].queued)) {
		ISP_ERROR("%s,%d: error\n", __func__, __LINE__);
		private_spin_unlock_irqrestore(&event_slock[dev], flags);
		return -1;
	}
	e = list_first_entry(&tevent_info[dev].queued, struct tisp_event, list);
	list_del(&e->list);
	private_spin_unlock_irqrestore(&event_slock[dev], flags);

	func = cb[dev][e->id];
	if (func)
		func(e->arg[0], e->arg[1], e->arg[2], e->arg[3]);

	__private_spin_lock_irqsave(&event_slock[dev], &flags);
	list_add_tail(&e->list, &tevent_info[dev].free);
	private_spin_unlock_irqrestore(&event_slock[dev], flags);

	return 0;
}
