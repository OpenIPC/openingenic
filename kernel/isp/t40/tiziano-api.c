/*
 * The settings of the T40 ISP firmware: what the driver's tuning interface
 * calls.  Most of it only passes the settings to the module that they belong
 * to, and keeps the ones that nobody else remembers in tisp_tattr.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>

#include <txx-funcs.h>
#include "tiziano-ae.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

struct tisp_tuning_attr *tisp_tattr;
/*
 * Its memory. The original frees it when the tuning device is closed, while the
 * firmware's thread or an interrupt may read it, see tisp_get_tuning().
 */
static struct tisp_tuning_attr *tattr_mem;
int cust_mode;
int day_night[2];

/* a channel has new lines to draw; the channels take turns */
static int line_chx[2][2];
static bool line_switch;

static struct tisp_mscaler *tisp_msca(int dev)
{
	return dev ? &mscaler_s1 : &mscaler_s0;
}

int tisp_enable_tuning(void)
{
	static const struct tisp_statis_config statis = {
		.ae = {
			.location = { 1, 1, 15, 15 },
			.hist_thresholds = { 13, 64, 144, 192 },
		},
		.awb.location = { 1, 1, 15, 15 },
		.af = {
			.location = { 1, 3, 15, 15 },
			.delta = 42,
			.theta = 22,
			.hilight_th = 200,
			.alpha_alt = 19,
			.belta_alt = 58,
		},
	};
	struct tisp_tuning_attr *t;
	int dev, i;

	tisp_life_lock();
	if (!tattr_mem)		/* the last one was lost */
		tattr_mem = private_vmalloc(sizeof(*t));
	t = tattr_mem;
	if (!t) {
		tisp_life_unlock();
		ISP_ERROR("[ %s:%d ] Failed to allocate TISP TUNING DATA!!!\n", __func__, __LINE__);
		return -1;
	}
	memset(t, 0, sizeof(*t));
	tisp_tattr = t;

	memset(t->saturation, 128, sizeof(t->saturation));
	memset(t->contrast, 128, sizeof(t->contrast));
	memset(t->sharpness, 128, sizeof(t->sharpness));
	memset(t->brightness, 128, sizeof(t->brightness));
	memset(t->hue, 128, sizeof(t->hue));
	for (dev = 0; dev < TISP_DEV_NUM; dev++)
		for (i = 0; i < TISP_RATIO_NUM; i++)
			t->ratio[dev].ratio[i].ratio = 128;
	for (dev = 0; dev < 2; dev++)
		t->statis[dev] = statis;
	memset(line_chx, 0, sizeof(line_chx));

	for (dev = 0; dev < TISP_DEV_NUM; dev++)
		if (tiziano_enable[dev] == 1)
			tisp_g_antiflick(dev, &t->antiflick[dev]);
	for (dev = 0; dev < 2; dev++)
		if (tsbin[dev])
			t->bin[dev] = *tsbin[dev];
	tisp_life_unlock();

	return 0;
}

void tisp_disable_tuning(void)
{
	tisp_life_lock();
	tisp_tattr = NULL;
	tisp_life_unlock();
}

/* when the driver goes, and nobody is left that could read it */
void tisp_free_tuning(void)
{
	private_vfree(tattr_mem);
	tattr_mem = NULL;
}

struct tisp_tuning_attr *tisp_get_tuning(void)
{
	/*
	 * It was NULL while the tuning device is closed, but a switch between
	 * day and night asks for the ratios at any time.
	 */
	static struct tisp_tuning_attr closed = {
		.ratio[0 ... TISP_DEV_NUM - 1].ratio[0 ... TISP_RATIO_NUM - 1].ratio = 128,
	};
	struct tisp_tuning_attr *t = tisp_tattr;

	return t ? t : &closed;
}

/* ----------------------------- the whole device ------------------------- */

/* only blocks that the tuning file has parameters for may run */
static bool tisp_blocks_ready(int dev, u32 bypass)
{
	const struct tisp_tparams_status *status = tparams_status[dev];

	return (bypass | ~TOP_BYPASS_MASK | (day_night[dev] ? status->night : status->day)) == ~0;
}

/* "mode": 0 day, 1 night */
int tisp_day_or_night_s_ctrl(int dev, int mode)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	struct tisp_top_param *top;
	u32 bypass;

	if (mode == 0 || mode == 1) {
		day_night[dev] = mode;
		sensor->day_night = mode;
		memcpy(tparamsN[dev], mode ? tparams_night[dev] : tparams_day[dev],
		       sizeof(*tparamsN[dev]));
	} else {
		ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
	}

	top = &tparamsN[dev]->top;
	bypass = tisp_top_bits(system_reg_read(ISP_TOP_BYPASS(dev)),
			       sensor->wdr_en == 1 ? top->bypass_wdr : top->bypass);
	bypass |= ~TOP_BYPASS_MASK;
	if (!tisp_blocks_ready(dev, bypass)) {
		ISP_ERROR("[%s:%d] The open module is partially uninitialized!!!\n",
			  __func__, __LINE__);
		return -1;
	}
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);

	if (sensor->wdr_en == 1) {
		tisp_wdr_dn_params_refresh(dev);
		tisp_blc_dn_params_refresh(dev);
	} else {
		tisp_gib_dn_params_refresh(dev);
	}
	tisp_ae_dn_params_refresh(dev);
	if ((bypass & TOP_BYPASS_AWB) != TOP_BYPASS_AWB)
		tisp_awb_dn_params_refresh(dev);
	tisp_af_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_LSC))
		tisp_lsc_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_DPC))
		tisp_dpc_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_ADR))
		tisp_adr_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_DMSC))
		tisp_dmsc_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_GAMMA))
		tisp_gamma_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_CCM))
		tisp_ccm_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_CLM))
		tisp_clm_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_BCSH))
		tisp_bcsh_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_YSP))
		tisp_ysp_dn_params_refresh(dev);
	if (tiziano_enable[dev]) {
		if (!(bypass & TOP_BYPASS_SDNS))
			tisp_sdns_dn_params_refresh(dev);
		if (!(bypass & TOP_BYPASS_MDNS))
			tisp_mdns_dn_params_refresh(dev);
	}
	if (!(bypass & TOP_BYPASS_YDNS))
		tisp_ydns_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_CDNS))
		tisp_cdns_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_HLDC))
		tisp_hldc_dn_params_refresh(dev);
	if (!(bypass & TOP_BYPASS_DEFOG))
		tisp_defog_dn_params_refresh(dev, sensor->width, sensor->height);
	if (!(bypass & TOP_BYPASS_LCE))
		tisp_lce_dn_params_refresh(dev);

	cust_mode = 0;
	tispPollValue.changed = 1;
	tispPollValue.day_night = day_night[dev];
	if (tiziano_enable[dev])
		wake_up_interruptible(&dumpQueue);

	return 0;
}

int tisp_day_or_night_g_ctrl(int dev)
{
	return tisp_par_info.sensor[dev].day_night;
}

int tisp_s_module_control(int dev, u32 bypass)
{
	u32 old = system_reg_read(ISP_TOP_BYPASS(dev));
	u32 changed = bypass ^ old;

	/* was not checked, see below */
	if (!tisp_has(dev, changed & (TOP_BYPASS_LCE | TOP_BYPASS_ADR) ? TOP_BYPASS_LCE : TISP_NEED_FW))
		return -EPERM;

	bypass = (bypass & TOP_BYPASS_MASK) | (old & ~TOP_BYPASS_MASK);
	if (changed & TOP_BYPASS_MDNS)
		tisp_mdns_start(dev);
	if (changed & (TOP_BYPASS_LCE | TOP_BYPASS_ADR))
		tisp_lce_top_change_state(dev);
	if (!tisp_blocks_ready(dev, bypass)) {
		ISP_ERROR("[%s:%d] The open module is partially uninitialized!!!\n",
			  __func__, __LINE__);
		return 0;
	}
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);
	if (changed & TOP_BYPASS_MDNS)
		tisp_mdns_reg_trig(dev);
	return 0;
}

void tisp_g_module_control(int dev, u32 *bypass)
{
	*bypass = system_reg_read(ISP_TOP_BYPASS(dev)) & TOP_BYPASS_MASK;
}

/* "mode": bit 0 mirrors, bit 1 flips the pictures of all channels */
int tisp_hv_flip_enable(int dev, int mode)
{
	struct tisp_mscaler *m = tisp_msca(dev);
	int ch;

	if (mode >= 0 && mode <= 3) {
		for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
			m->ch[ch].mirror = mode & 1;
			m->ch[ch].flip = mode >> 1;
		}
	} else {
		ISP_ERROR("[[ %s:%d ]] Can not support this hvflip mode!!!\n", __func__, __LINE__);
	}
	Tzn_Msca_cfg_load(dev, m);

	return 0;
}

void tisp_hv_flip_get(void)
{
}

/* "fps": numerator << 16 | denominator */
int tisp_set_fps(int dev, int fps)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	struct tisp_sensor_limits limits = { .dev = dev };	/* the rest was not initialised */
	int ret;

	if (!(fps & 0xffff))	/* was not checked */
		return -1;
	ret = sensor_ctrl_main.set_fps((fps >> 16) / (fps & 0xffff), &limits);
	if (ret < 0) {
		ISP_ERROR("fps get wrong!\n");
		return -1;
	}

	sensor->fps = ret;
	sensor->min_integration_time = limits.min_integration_time;
	sensor->min_integration_time_native = limits.min_integration_time;
	sensor->integration_time_limit = limits.integration_time_limit;
	sensor->max_integration_time_native = limits.max_integration_time;
	sensor->max_integration_time = limits.max_integration_time;
	sensor->total_width = limits.hts;
	sensor->total_height = limits.vts;
	sensor->min_integration_time_short = limits.min_integration_time_short;
	sensor->max_integration_time_short = limits.max_integration_time_short;
	if (tisp_tattr->antiflick[dev].hz && tisp_has(dev, TISP_NEED_AE))
		tisp_ae_long_deflicker_tune(dev, tisp_tattr->antiflick[dev].hz, ret,
					    limits.vts, limits.hts);

	return 0;
}

int tisp_s_wdr_en(int dev, int enable)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	const struct tisp_top_param *top = &tparamsN[dev]->top;
	bool wdr = enable == 1;
	u32 bypass, ctl2, reg;

	/* stop and reset the WDR block */
	system_reg_write(ISP_STOP, system_reg_read(ISP_STOP) | 1);
	while (!(system_reg_read(ISP_STOP_STATE) & 1))
		;
	reg = system_reg_read(ISP_RESET);
	system_reg_write(ISP_RESET, reg | ISP_RESET_WDR);
	system_reg_write(ISP_RESET, reg & ~ISP_RESET_WDR);

	bypass = tisp_top_bits(0x7fffffff, wdr ? top->bypass_wdr : top->bypass);
	if (wdr)
		bypass &= ~TOP_BYPASS_WDR;
	bypass |= ~TOP_BYPASS_MASK;
	ctl2 = tisp_top_bits(0x7fffffff, wdr ? top->ctl_wdr : top->ctl);
	/* the AE has no bit in "bypass": was not checked */
	if (!tisp_blocks_ready(dev, bypass) || !tisp_has(dev, TISP_NEED_AE)) {
		ISP_ERROR("[%s:%d] The open module is partially uninitialized!!!\n",
			  __func__, __LINE__);
		return -1;
	}
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);
	system_reg_write(dev ? ISP_TOP_CTL2_SEC : ISP_TOP_CTL2_MAIN, ctl2 & 0xffffff);
	ISP_INFO("[[ %s:%d ]] vinum is %d wdr en is %d top is 0x%x\n",
		 __func__, __LINE__, dev, enable, bypass);

	/* these two are device 0's */
	sensor->wdr_en = wdr;
	reg = system_reg_read(ISP_BAYER(TISP_MAIN));
	system_reg_write(ISP_BAYER(TISP_MAIN), wdr ? reg | ISP_BAYER_WDR : reg & ~ISP_BAYER_WDR);
	system_reg_write(ISP_TOP_CTL_MAIN, wdr ? 0x2db : 0x39b);

	if (!(bypass & TOP_BYPASS_LSC))
		tisp_lsc_wdr_en(dev, enable);
	tisp_ae_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_CCM))
		tisp_ccm_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_BCSH))
		tisp_bcsh_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_GAMMA))
		tisp_gamma_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_DMSC))
		tisp_dmsc_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_MDNS))
		tisp_mdns_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_YSP))
		tisp_ysp_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_SDNS))
		tisp_sdns_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_CDNS))
		tisp_cdns_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_YDNS))
		tisp_ydns_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_SDNS))
		tisp_s_sdns_ratio(dev);
	if (!(bypass & TOP_BYPASS_LCE))
		tisp_lce_wdr_en(dev, enable);
	if (!(bypass & TOP_BYPASS_DEFOG))
		tisp_defog_wdr_en(dev, enable);
	system_reg_write(ISP_WDR_CTL, WDR_CTL_START);
	if (!(bypass & TOP_BYPASS_ADR))
		tisp_adr_linear_switch(dev, enable);
	if (!(bypass & TOP_BYPASS_DPC))
		tisp_dpc_wdr_en(dev, enable);
	tisp_wdr_release();
	tisp_ipc_triger();

	tispPollValue.changed = 1;
	tispPollValue.wdr_en = enable;
	wake_up_interruptible(&dumpQueue);

	return 0;
}

int tisp_g_wdr_en(int *enable)
{
	*enable = tisp_par_info.sensor[TISP_MAIN].wdr_en;

	return 0;
}

/* The mode is in the WDR parameters, a byte per device; mode 0 is 3 there. */
#define WDR_OUTPUT_MODE		0x520
#define WDR_OUTPUT_MODE_0	3

int tisp_set_wdr_output_mode(int dev, const u32 *mode)
{
	/* was on the stack, four times as large: more than the stack has */
	u8 *par = private_kmalloc(TISP_WDR_PARAM_SIZE, GFP_KERNEL);
	u32 size = TISP_WDR_PARAM_SIZE;

	if (!par)
		return -1;
	tisp_wdr_param_array_get(dev, par, &size);
	if (*mode <= 2)
		par[WDR_OUTPUT_MODE + dev] = *mode ? *mode : WDR_OUTPUT_MODE_0;
	else
		ISP_WARNING("The change mode is not supported.\n");
	tisp_wdr_param_array_set(dev, par);
	private_kfree(par);

	return 0;
}

int tisp_get_wdr_output_mode(int dev, u32 *mode)
{
	u8 *par = private_kmalloc(TISP_WDR_PARAM_SIZE, GFP_KERNEL);
	u32 size = TISP_WDR_PARAM_SIZE;
	u8 value;

	if (!par)
		return -1;
	tisp_wdr_param_array_get(dev, par, &size);
	value = par[WDR_OUTPUT_MODE + dev];
	if (value >= 1 && value <= 3)
		*mode = value == WDR_OUTPUT_MODE_0 ? 0 : value;
	else
		ISP_WARNING("The change mode is not supported.\n");
	private_kfree(par);

	return 0;
}

int tisp_switch_bin(int dev, struct tisp_bin_switch *bin)
{
	int ret = tisp_core_switch_bin(dev, bin);

	if (!ret && tsbin[dev])
		tisp_tattr->bin[dev] = *tsbin[dev];

	return ret;
}

/* -------------------------------- colours ------------------------------- */

void tisp_set_brightness(int dev, u8 value)
{
	tisp_bcsh_brightness(dev, value);
	tisp_tattr->brightness[dev] = value;
}

void tisp_set_sharpness(int dev, u8 value)
{
	tisp_dmsc_sharpness_set(dev, value);
	tisp_tattr->sharpness[dev] = value;
}

void tisp_set_saturation(int dev, u8 value)
{
	tisp_bcsh_saturation(dev, value);
	tisp_tattr->saturation[dev] = value;
}

void tisp_set_contrast(int dev, u8 value)
{
	tisp_bcsh_contrast(dev, value);
	tisp_tattr->contrast[dev] = value;
}

void tisp_set_bcsh_hue(int dev, u8 value)
{
	tisp_bcsh_s_hue(dev, value);
	tisp_tattr->hue[dev] = value;
}

int tisp_set_csc_attr(int dev, const struct tisp_csc_attr *attr)
{
	int ret = tisp_csc_set_attr(dev, attr);

	tisp_bcsh_csc_attr(dev, attr);

	return ret;
}

void tisp_get_csc_attr(int dev, struct tisp_csc_attr *attr)
{
	tisp_csc_get_attr(dev, attr);
}

/*
 * The user's colour matrix belongs to the CCM block, the saturation to BCSH; if
 * one of the two is bypassed, both are the other's.
 */
int tisp_g_ccm_attr(int dev, struct tisp_matrix_attr *attr)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS(dev));
	struct tisp_matrix_attr bcsh;

	if (bypass & TOP_BYPASS_BCSH) {
		tisp_ccm_get_attr(dev, attr);
	} else if (bypass & TOP_BYPASS_CCM) {
		tisp_bcsh_get_attr(dev, attr);
	} else {
		tisp_ccm_get_attr(dev, attr);
		tisp_bcsh_get_attr(dev, &bcsh);
		if (bcsh.sat_en == 1)
			attr->sat_en = 1;
	}

	return 0;
}

int tisp_s_ccm_attr(int dev, struct tisp_matrix_attr *attr)
{
	static const s32 unity[9] = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
	u32 bypass = system_reg_read(ISP_TOP_BYPASS(dev));
	struct tisp_matrix_attr bcsh;

	if (bypass & TOP_BYPASS_BCSH) {
		tisp_ccm_set_attr(dev, attr);
	} else if (bypass & TOP_BYPASS_CCM) {
		tisp_bcsh_set_attr(dev, attr);
	} else {
		bcsh = *attr;
		memcpy(bcsh.matrix, unity, sizeof(bcsh.matrix));
		if (attr->sat_en) {
			bcsh.sat_en = 1;
			attr->sat_en = 0;
		}
		tisp_ccm_set_attr(dev, attr);
		tisp_bcsh_set_attr(dev, &bcsh);
	}

	return 0;
}

int tisp_s_Gamma(int dev, const struct tisp_gamma_attr *attr)
{
	tisp_gamma_set_attr(dev, attr);

	return 0;
}

int tisp_g_Gamma(int dev, struct tisp_gamma_attr *attr)
{
	tisp_gamma_get_attr(dev, attr);

	return 0;
}

static bool tisp_ratio_changes(const struct tisp_ratio *old, const struct tisp_ratio *new)
{
	return old->enable != new->enable ||
	       (new->enable && (new->enable != 1 || old->ratio != new->ratio));
}

int tisp_s_module_ratio_attr(int dev, const struct tisp_module_ratio *attr)
{
	static void (*const set[TISP_RATIO_USED])(int dev) = {
		[TISP_RATIO_SDNS] = tisp_s_sdns_ratio,
		[TISP_RATIO_MDNS] = tisp_s_mdns_ratio,
		[TISP_RATIO_DRC] = tisp_s_drc_ratio,
		[TISP_RATIO_DPC] = tisp_s_dpc_ratio,
		[TISP_RATIO_DEFOG] = tisp_s_defog_ratio,
	};
	static const u32 need[TISP_RATIO_USED] = {
		[TISP_RATIO_SDNS] = TOP_BYPASS_SDNS,
		[TISP_RATIO_MDNS] = TOP_BYPASS_MDNS,
		[TISP_RATIO_DRC] = TOP_BYPASS_ADR,
		[TISP_RATIO_DPC] = TOP_BYPASS_DPC,
		[TISP_RATIO_DEFOG] = TOP_BYPASS_DEFOG,
	};
	struct tisp_ratio *old = tisp_tattr->ratio[dev].ratio;
	const struct tisp_ratio *new = attr->ratio;
	int i;

	/* the tuning file may lack a block; was not checked */
	for (i = 0; i < TISP_RATIO_USED; i++)
		if (tisp_ratio_changes(&old[i], &new[i]) && !tisp_has(dev, need[i]))
			return -EPERM;
	for (i = 0; i < TISP_RATIO_USED; i++, old++, new++) {
		if (!tisp_ratio_changes(old, new))
			continue;
		old->enable = new->enable;
		old->ratio = new->enable ? new->ratio : 128;
		set[i](dev);
	}

	return 0;
}

int tisp_g_module_ratio_attr(int dev, struct tisp_module_ratio *attr)
{
	*attr = tisp_tattr->ratio[dev];

	return 0;
}

int tisp_s_hldc_attr(int dev, const struct tisp_hldc_attr *attr)
{
	return tisp_hldc_set_attr(dev, attr);
}

int tisp_g_hldc_attr(int dev, struct tisp_hldc_attr *attr)
{
	return tisp_hldc_get_attr(dev, attr);
}

/* ------------------------------- exposure ------------------------------- */

static struct tisp_ae_param_now *tisp_ae_now(int dev)
{
	return (struct tisp_ae_param_now *)tisp_ae_param_now_get(dev);
}

int tisp_g_antiflick(int dev, struct tisp_antiflick_attr *attr)
{
	const struct tisp_ae_param_now *now = tisp_ae_now(dev);

	if (!now->deflicker)
		return 0;
	if (now->deflicker->enable) {
		attr->mode = now->deflicker->below ? 1 : 2;
		attr->hz = now->flicker_t->freq;
	} else {
		attr->mode = 0;
		attr->hz = 0;
	}

	return 0;
}

/* The setting stays in the parameters for the day or for the night. */
int tisp_s_antiflick(int dev, const struct tisp_antiflick_attr *attr, int day_night)
{
	const struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	const struct tisp_ae_param_now *now = tisp_ae_now(dev);
	struct tisp_ae_deflicker *par[2];
	struct tisp_tuning *set = NULL;
	int i;

	if ((unsigned int)dev >= TISP_PIPE_NUM)	/* was not checked */
		set = NULL;
	else if (day_night == 0)
		set = tparams_day[dev];
	else if (day_night == 1)
		set = tparams_night[dev];
	if (!set) {
		ISP_ERROR(" [%s:%d] This running mode is not supported !\n", __func__, __LINE__);
		return 0;
	}
	/* there are buffers, but after a failed start nothing else; was not checked */
	if (!tisp_has(dev, TISP_NEED_AE | (attr->mode ? TISP_NEED_TUNING : 0)) || !now->deflicker)
		return -EPERM;
	par[0] = (struct tisp_ae_deflicker *)(tparamsN[dev]->ae + TISP_AE_DEFLICKER);
	par[1] = (struct tisp_ae_deflicker *)(set->ae + TISP_AE_DEFLICKER);

	now->deflicker->enable = !!attr->mode;
	par[0]->enable = !!attr->mode;
	par[1]->enable = !!attr->mode;
	if (!attr->mode)
		return 0;

	/* oddity: the file's parameters don't learn whether it is automatic */
	now->deflicker->below = attr->mode != 2;
	par[0]->fixed = attr->mode != 2;
	now->flicker_t->freq = attr->hz;
	tisp_tattr->antiflick[dev].hz = attr->hz;
	now->flicker_t->fps = sensor->fps;
	now->flicker_t->total_height = sensor->total_height;
	now->flicker_t->total_width = sensor->total_width;
	for (i = 0; i < 2; i++) {
		par[i]->hz = attr->hz;
		par[i]->fps = sensor->fps;
		par[i]->total_height = sensor->total_height;
		par[i]->total_width = sensor->total_width;
	}
	tisp_ae_long_deflicker_tune(dev, attr->hz, sensor->fps, sensor->total_height,
				    sensor->total_width);
	par[0]->hz = attr->hz;
	par[1]->hz = attr->hz;

	return 0;
}

int tisp_get_antiflicker_step(int dev, void *steps, u16 *num)
{
	if (dev == TISP_MAIN)
		tisp_ae_main_get_antiflicker_step(steps, num);
	else if (dev == TISP_SEC)
		tisp_ae_sec_get_antiflicker_step(steps, num);
	else
		ISP_ERROR("[[ %s:%d ]] Can not support this vinum!!!", __func__, __LINE__);

	return 0;
}

void tisp_get_ae_tgain(int dev, u32 *tgain)
{
	tisp_ae_get_tgain(dev, tgain);
}

/* Strengths are one less than AE's parameters, which must not be 0. */
int tisp_s_ae_scence_attr(int dev, const struct tisp_ae_scence_attr *attr)
{
	const struct tisp_ae_param_now *now = tisp_ae_now(dev);

	switch (attr->hlc_mode) {
	case TISP_AE_SCENCE_DISABLE:
		now->scene_th->bright = 1;
		now->scene->weights[0].dark = 1;
		now->scene->weights[0].bright = 1;
		break;
	case TISP_AE_SCENCE_ROI:
		now->scene->mode = 1;
		now->scene->weights[0].dark = 1;
		now->scene->weights[0].bright = attr->hlc_strength + 1;
		break;
	case TISP_AE_SCENCE_GLOBAL:
		now->scene->mode = 1;
		now->scene_th->bright = attr->hlc_strength + 1;
		break;
	}
	switch (attr->blc_mode) {
	case TISP_AE_SCENCE_DISABLE:
		now->scene_th->dark = 1;
		now->scene->weights[1].dark = 1;
		now->scene->weights[1].bright = 1;
		break;
	case TISP_AE_SCENCE_ROI:
		now->scene->mode = 1;
		now->scene->weights[1].dark = attr->blc_strength + 1;
		now->scene->weights[1].bright = 1;
		break;
	case TISP_AE_SCENCE_GLOBAL:
		now->scene->mode = 1;
		now->scene_th->dark = attr->blc_strength + 1;
		break;
	}
	if (attr->comp_mode == TISP_AE_SCENCE_DISABLE)
		tisp_ae_s_comp(dev, 0x80);
	else if (attr->comp_mode == TISP_AE_SCENCE_ROI || attr->comp_mode == TISP_AE_SCENCE_GLOBAL)
		tisp_ae_s_comp(dev, (u16)attr->comp);
	tisp_ae_ev_start_set(dev, attr->start_mode != TISP_AE_SCENCE_DISABLE, attr->start_ev);

	return 0;
}

int tisp_g_ae_scence_attr(int dev, struct tisp_ae_scence_attr *attr)
{
	const struct tisp_ae_param_now *now = tisp_ae_now(dev);
	u8 comp, luma;

	switch (now->scene->mode) {
	case 0:
		attr->hlc_mode = TISP_AE_SCENCE_DISABLE;
		attr->hlc_strength = 0;
		attr->blc_mode = TISP_AE_SCENCE_DISABLE;
		attr->blc_strength = 0;
		break;
	case 1:
		attr->hlc_mode = TISP_AE_SCENCE_GLOBAL;
		attr->hlc_strength = now->scene_th->bright - 1;
		attr->blc_mode = TISP_AE_SCENCE_GLOBAL;
		attr->blc_strength = now->scene_th->dark - 1;
		break;
	case 2:
		attr->hlc_mode = TISP_AE_SCENCE_ROI;
		attr->hlc_strength = now->scene->weights[0].bright - 1;
		attr->blc_mode = TISP_AE_SCENCE_ROI;
		attr->blc_strength = now->scene->weights[1].dark - 1;
		break;
	}
	tisp_ae_g_comp(dev, &comp);
	attr->comp = comp;
	attr->comp_mode = comp == 0x80 ? TISP_AE_SCENCE_DISABLE : TISP_AE_SCENCE_GLOBAL;
	if (*(const u8 *)now->ev_init_en == 1) {
		attr->start_mode = TISP_AE_SCENCE_GLOBAL;
		attr->start_ev = *now->ev_init;
	} else {
		attr->start_mode = TISP_AE_SCENCE_DISABLE;
		attr->start_ev = 0;
	}
	tisp_ae_g_luma(dev, &luma);
	attr->luma = luma;
	tisp_ae_g_scene_luma(dev, &attr->scene_luma);
	tisp_ae_get_state(dev, &attr->stable, &attr->target, &attr->mean);

	return 0;
}

int tisp_s_ae_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info)
{
	struct tisp_ae_exprinfo *keep = &tisp_tattr->expr[dev];

	keep->unit = info->unit;
	keep->expr.min_mode = info->expr.min_mode;
	keep->expr.max_mode = info->expr.max_mode;
	keep->expr_short.min_mode = info->expr_short.min_mode;
	keep->expr_short.max_mode = info->expr_short.max_mode;
	tisp_ae_set_exprinfo_attr(dev, info);

	return 0;
}

int tisp_g_ae_exprinfo_attr(int dev, struct tisp_ae_exprinfo *info)
{
	const struct tisp_ae_ctrls *c = dev ? &tisp_ae_sec_ctrls : &tisp_ae_main_ctrls;
	const struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	const struct tisp_ae_exprinfo *keep = &tisp_tattr->expr[dev];
	u32 lines = (sensor->total_height * sensor->fps) >> 16;		/* per second */
	u32 unit = 1;

	info->unit = keep->unit;
	if (keep->unit)		/* no sensor, no lines: was divided by 0 */
		unit = lines ? (sensor->fps & 0xffff) * 1000000 / lines : 0;

	info->expr.manual = c->manual;
	info->expr.mode.integration_time = c->integration_time_manual;
	info->expr.mode.again = c->again_manual;
	info->expr.mode.dgain = c->dgain_manual;
	info->expr.mode.isp_dgain = c->isp_dgain_manual;
	info->expr.now.integration_time = c->integration_time * unit;
	info->expr.now.again = c->again;
	info->expr.now.dgain = c->dgain;
	info->expr.now.isp_dgain = c->isp_dgain;
	info->expr.min_mode = keep->expr.min_mode;
	info->expr.max_mode = keep->expr.max_mode;
	info->expr.min.integration_time = c->min_integration_time * unit;
	info->expr.min.again = c->min_again;
	info->expr.min.dgain = c->min_dgain;
	info->expr.min.isp_dgain = c->min_isp_dgain;
	info->expr.max.integration_time = c->max_integration_time * unit;
	info->expr.max.again = c->max_again;
	info->expr.max.dgain = c->max_dgain;
	info->expr.max.isp_dgain = c->max_isp_dgain;

	info->expr_short.manual = c->freeze;
	info->expr_short.mode.integration_time = c->integration_time_short_manual;
	info->expr_short.mode.again = c->again_short_manual;
	info->expr_short.mode.dgain = c->dgain_short_manual;
	info->expr_short.mode.isp_dgain = c->isp_dgain_short_manual;
	info->expr_short.now.integration_time = c->integration_time_short * unit;
	info->expr_short.now.again = c->again_short;
	info->expr_short.now.dgain = c->dgain_short;
	info->expr_short.now.isp_dgain = c->isp_dgain_short;
	info->expr_short.min_mode = keep->expr_short.min_mode;
	info->expr_short.max_mode = keep->expr_short.max_mode;
	info->expr_short.min.integration_time = c->min_integration_time_short * unit;
	info->expr_short.min.again = c->min_again_short;
	info->expr_short.min.dgain = c->min_dgain_short;
	info->expr_short.min.isp_dgain = c->min_isp_dgain_short;
	info->expr_short.max.integration_time = c->max_integration_time_short * unit;
	info->expr_short.max.again = c->max_again_short;
	info->expr_short.max.dgain = c->max_dgain_short;
	info->expr_short.max.isp_dgain = c->max_isp_dgain_short;

	info->tgain_db = c->tgain_db;
	info->tgain_db_short = c->tgain_db_short;
	info->ev = c->ev >> 10;
	info->ev_log2 = tisp_log2_fixed_to_fixed(c->ev, 10, 16);

	return 0;
}

int tisp_s_ae_weight_attr(int dev, const struct tisp_ae_weight_attr *attr)
{
	tisp_ae_set_weight(dev, attr);
	tisp_tattr->ae_weight[dev].roi_enable = attr->roi_enable;
	tisp_tattr->ae_weight[dev].weight_enable = attr->weight_enable;

	return 0;
}

int tisp_g_ae_weight_attr(int dev, struct tisp_ae_weight_attr *attr)
{
	tisp_ae_get_weight(dev, attr);
	attr->roi_enable = tisp_tattr->ae_weight[dev].roi_enable;
	attr->weight_enable = tisp_tattr->ae_weight[dev].weight_enable;

	return 0;
}

/* "statis": u16 bins between the thresholds[5], u32 bins[256], the zones' luma */
int tisp_g_ae_statis_attr(int dev, u8 *statis)
{
	struct tisp_hist_bins *hist = private_vmalloc(sizeof(*hist));
	int i;

	if (!hist)
		return -1;
	if (tisp_tattr->statis[dev].ae.hist_domain)
		tisp_gsm_get_hist_bin(dev, hist);
	else
		tisp_ae_get_hist_bin(dev, hist);
	for (i = 0; i < ARRAY_SIZE(hist->total); i++)
		memcpy(statis + i * 2, &hist->total[i][0], 2);
	statis += sizeof(hist->total) / 2;
	memcpy(statis, hist->bin, sizeof(hist->bin));
	tisp_ae_get_y_zone(dev, statis + sizeof(hist->bin));
	private_vfree(hist);

	return 0;
}

int tisp_ae_face_get(int dev, struct tisp_face_attr *face)
{
	return 0;
}

int tisp_ae_face_set(int dev, const struct tisp_face_attr *face)
{
	tisp_ae_sepc_area(dev, face);

	return 0;
}

void tisp_ae_algo_deinit(int dev)
{
	tisp_ae_algo_deinit_internal(dev);
}

/* ----------------------------- white balance ---------------------------- */

int tisp_s_awb_attr(int dev, const struct tisp_wb_attr *attr)
{
	/* only set has a use for these fields; the rest was not initialised */
	struct tisp_wb_mode mode = { .mode = attr->mode, .gain = attr->gain };
	struct tisp_tuning_attr *t = tisp_tattr;

	tisp_awb_set_mode(dev, &mode);
	if (attr->start_enable == 1)
		tisp_awb_set_start(dev, &attr->start);
	tisp_awb_set_frz(dev, attr->freeze);
	if (attr->freeze == 1)
		tisp_awb_set_ct(dev, &attr->ct);
	t->wb_custom[dev] = attr->custom;
	t->wb[dev].start_enable = attr->start_enable;
	t->wb[dev].freeze = attr->freeze;

	return 0;
}

int tisp_g_awb_attr(int dev, struct tisp_wb_attr *attr)
{
	tisp_awb_get_attr(dev, attr);
	attr->custom = tisp_tattr->wb_custom[dev];
	attr->start_enable = tisp_tattr->wb[dev].start_enable;
	attr->freeze = tisp_tattr->wb[dev].freeze;

	return 0;
}

int tisp_s_awb_weight_attr(int dev, const u8 *weight)
{
	tisp_awb_set_weight(dev, weight);

	return 0;
}

int tisp_g_awb_weight_attr(int dev, u8 *weight)
{
	tisp_awb_get_weight(dev, weight);

	return 0;
}

int tisp_g_awb_statis_attr(int dev, void *zone)
{
	tisp_awb_get_zone(dev, zone);

	return 0;
}

int tisp_g_awb_global_statis_attr(int dev, struct tisp_wb_global_statis *statis)
{
	tisp_awb_get_global_statis(dev, statis);

	return 0;
}

int tisp_awb_face_get(int dev, struct tisp_face_attr *face)
{
	return 0;
}

int tisp_awb_face_set(int dev, const struct tisp_face_attr *face)
{
	return 0;
}

void tisp_awb_algo_deinit(int dev)
{
	tisp_awb_algo_deinit_internal(dev);
}

/* ------------------------------ statistics ------------------------------ */

int tisp_s_af_weight_attr(int dev, const u8 *weight)
{
	tisp_af_set_weight(dev, weight);

	return 0;
}

int tisp_g_af_weight_attr(int dev, u8 *weight)
{
	tisp_af_get_weight(dev, weight);

	return 0;
}

int tisp_g_af_statis_attr(int dev, void *zones)
{
	tisp_af_get_statis_info(dev, zones);

	return 0;
}

int tisp_g_af_metric_attr(int dev, struct tisp_af_metric *metric)
{
	tisp_af_get_metric(dev, &metric->fv, &metric->fv_alt, &metric->frame_num,
			   &metric->wl, &metric->wh);

	return 0;
}

static void tisp_s_af_statis(int dev, const struct tisp_af_statis_config *c)
{
	struct tisp_af_config af = {
		.enable = c->enable,
		.metrics_shift = c->metrics_shift,
		.delta = c->delta,
		.theta = c->theta,
		.hilight_th = c->hilight_th,
		.alpha_alt = c->alpha_alt,
		.start_h = c->location.start_h,
		.start_v = c->location.start_v,
		.node_h = c->location.node_h,
		.node_v = c->location.node_v,
		.belta_alt = c->belta_alt,
	};

	memcpy(af.ldg_enable, c->ldg_enable, sizeof(af.ldg_enable));
	memcpy(af.ldg, c->ldg, sizeof(af.ldg));
	tisp_af_set_attr(dev, &af);
}

/* a block that isn't enabled only loses its flag: it keeps running as it is */
int tisp_s_statis_config_attr(int dev, const struct tisp_statis_config *config)
{
	struct tisp_statis_config *keep = &tisp_tattr->statis[dev];

	if (config->ae.enable == 1) {
		keep->ae = config->ae;
		tisp_ae_set_hist_bin(dev, config->ae.hist_thresholds);
		tisp_gsm_set_hist_bin(dev, config->ae.hist_thresholds);
	} else {
		keep->ae.enable = 0;
	}
	if (config->awb.enable == 1) {
		keep->awb = config->awb;
		tisp_awb_set_statis_localtion(dev, &config->awb.location);
	} else {
		keep->awb.enable = 0;
	}
	if (config->af.enable == 1) {
		keep->af = config->af;
		tisp_s_af_statis(dev, &config->af);
	} else {
		keep->af.enable = 0;
	}

	return 0;
}

int tisp_g_statis_config_attr(int dev, struct tisp_statis_config *config)
{
	*config = tisp_tattr->statis[dev];

	return 0;
}

/* ---------------------------- output pictures --------------------------- */

int tisp_s_autozoom_control(int dev, const struct tisp_autozoom *zoom)
{
	struct tisp_mscaler *m = tisp_msca(dev);
	struct tisp_msca_channel *c = m->ch;
	int i;

	for (i = 0; i < TISP_CHANNEL_NUM; i++, c++) {
		c->fcrop_enable = zoom->enable[i] == 1;
		c->fcrop_x = c->fcrop_enable ? zoom->x[i] : 0;
		c->fcrop_y = c->fcrop_enable ? zoom->y[i] : 0;
		c->fcrop_width = c->fcrop_enable ? zoom->width[i] : m->width;
		c->fcrop_height = c->fcrop_enable ? zoom->height[i] : m->height;
	}
	Tzn_Msca_cfg_load(dev, m);

	return 0;
}

int tisp_g_autozoom_control(int dev, struct tisp_autozoom *zoom)
{
	const struct tisp_mscaler *m = tisp_msca(dev);
	const struct tisp_msca_channel *c = m->ch;
	int i;

	for (i = 0; i < TISP_CHANNEL_NUM; i++, c++) {
		bool on = c->fcrop_enable == 1;

		zoom->enable[i] = c->fcrop_enable;
		zoom->x[i] = on ? c->fcrop_x : 0;
		zoom->y[i] = on ? c->fcrop_y : 0;
		zoom->width[i] = on ? c->fcrop_width : m->width;
		zoom->height[i] = on ? c->fcrop_height : m->height;
	}

	return 0;
}

/* the scaler's coefficients: two pairs for the width, two for the height */
#define MSCA_CTL(dev)		(0x16010 + (dev) * 0x1000)
#define MSCA_ENABLE(dev)	(0x16008 + (dev) * 0x1000)
#define MSCA_COEF_CTL(dev)	(0x16028 + (dev) * 0x1000)	/* bits 0-2, 4-6: ours */
#define MSCA_RATIO(dev)		(0x16104 + (dev) * 0x1000)	/* channel 0's */
#define MSCA_COEF(dev, ch, i)	(0x161c0 + (dev) * 0x1000 + (ch) * 0x100 + (i) * 4)
#define MSCA_COEF_PAIR(high, low)	((high) << 11 | (low))
#define MSCA_RATIO_1		0x02000200
#define MSCA_DROP_NUM(dev, ch)	(0x16130 + (dev) * 0x1000 + (ch) * 0x100)
#define MSCA_DROP_MASK(dev, ch)	(0x16134 + (dev) * 0x1000 + (ch) * 0x100)

int tisp_set_scaler_level_control(int dev, const struct tisp_scaler_level *level)
{
	u32 ch = level->channel, sharp = level->level * 3;
	u32 ctl, enabled, pair[2];
	int i;

	/* was looked for in the registers after the channels', up to 0xff00 away */
	if (ch >= TISP_CHANNEL_NUM) {
		ISP_ERROR("Chan%d is not Enable!!!\n", ch);
		return 0;
	}
	dev = !!dev;
	ctl = system_reg_read(MSCA_COEF_CTL(dev));
	enabled = system_reg_read(MSCA_ENABLE(dev));
	if (enabled == ~0)
		enabled = 0;
	for (i = 0; i < 2; i++)
		pair[i] = system_reg_read(MSCA_COEF(dev, ch, i)) & 0x3fffff;

	/* the coefficients have no effect at a ratio of exactly 1 */
	if (system_reg_read(MSCA_RATIO(dev)) == MSCA_RATIO_1)
		system_reg_write(MSCA_RATIO(dev), 0x01ff01ff);
	if (!(1u << ch & enabled)) {
		ISP_ERROR("Chan%d is not Enable!!!\n", ch);
		return 0;
	}

	if (level->mode == 0) {
		ctl &= ~(0x11 << ch);
		pair[0] = MSCA_COEF_PAIR(0, 0x200);
		pair[1] = 0;
	} else if (level->mode == 1) {
		if (sharp <= 0x80) {
			pair[0] = MSCA_COEF_PAIR(0x80 - sharp, 0x80 + sharp);
			pair[1] = MSCA_COEF_PAIR(0x80 + sharp, 0x80 - sharp);
		} else if (sharp <= 0x180) {
			pair[0] = MSCA_COEF_PAIR(0, 0x80 + sharp);
			pair[1] = MSCA_COEF_PAIR(0x180 - sharp, 0);
		} else {
			ISP_WARNING("scaler level should not above 128\n");
		}
		ctl |= 0x11 << ch;
	} else {
		ISP_ERROR("mode %d not support yet\n", level->mode);
	}
	for (i = 0; i < 4; i++)
		system_reg_write(MSCA_COEF(dev, ch, i), pair[i & 1]);
	system_reg_write(MSCA_COEF_CTL(dev), ctl);
	system_reg_write(MSCA_CTL(dev), 0xffffffff);

	return 0;
}

int tisp_set_frame_drop(int dev, int channel, const struct tisp_frame_drop *drop)
{
	dev = !!dev;
	if (drop->num >= 32) {
		ISP_WARNING("FPS over 32 in the numerator or denominator!!! Setup failed!!!\n");
		return -1;
	}
	system_reg_write(MSCA_DROP_NUM(dev, channel), drop->enable == 1 ? drop->num : 0);
	system_reg_write(MSCA_DROP_MASK(dev, channel), drop->enable == 1 ? drop->mask : ~0);

	return 0;
}

int tisp_get_frame_drop(int dev, int channel, struct tisp_frame_drop *drop)
{
	dev = !!dev;
	drop->num = system_reg_read(MSCA_DROP_NUM(dev, channel));
	drop->mask = system_reg_read(MSCA_DROP_MASK(dev, channel));
	drop->enable = 1;

	return 0;
}

/* ----------------------- masks, pictures and lines ---------------------- */

#define TISP_RGB(c)	((c).r << 16 | (c).g << 8 | (c).b)

int tisp_s_mscaler_mask_attr(int dev, const struct tisp_mask_attr *attr)
{
	struct tisp_mscaler *m = tisp_msca(dev);
	int ch, i;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		for (i = 0; i < MSCA_MASK_NUM; i++) {
			const struct tisp_mask *a = &attr->mask[ch][i];
			struct tisp_msca_mask *mask = &m->ch[ch].mask[i];

			mask->enable = a->enable == 1;
			if (!mask->enable)
				continue;
			mask->top = a->top;
			mask->left = a->left;
			mask->width = a->width;
			mask->height = a->height;
			mask->colour = TISP_RGB(a->colour);
		}
	}
	while (Tzn_Msca_Shd_Sta())
		msleep(1);
	Tzn_Msca_Shd_mask(dev, m);

	return 0;
}

int tisp_g_mscaler_mask_attr(int dev, struct tisp_mask_attr *attr)
{
	const struct tisp_mscaler *m = tisp_msca(dev);
	int ch, i;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		for (i = 0; i < MSCA_MASK_NUM; i++) {
			const struct tisp_msca_mask *mask = &m->ch[ch].mask[i];
			struct tisp_mask *a = &attr->mask[ch][i];
			bool on = mask->enable == 1;

			a->enable = on;
			a->top = on ? mask->top : 0;
			a->left = on ? mask->left : 0;
			a->width = on ? mask->width : 0;
			a->height = on ? mask->height : 0;
			a->colour.r = on ? mask->colour >> 16 : 0;
			a->colour.g = on ? mask->colour >> 8 : 0;
			a->colour.b = on ? mask->colour : 0;
		}
	}

	return 0;
}

/* Forget a picture; its memory is only ours if tisp_s_osd_attr() made it. */
static void tisp_osd_free(struct tisp_msca_osd *osd)
{
	if (osd->addr && !osd->foreign)		/* "foreign" was not looked at */
		private_kfree((void *)osd->addr);
	osd->addr = 0;
	osd->foreign = 0;
}

static void tisp_osd_clear(struct tisp_msca_osd *osd)
{
	tisp_osd_free(osd);
	memset(osd, 0, sizeof(*osd));
}

static void *tisp_osd_read_file(const char __user *user_path)
{
	struct file *filp;
	char path[128];
	mm_segment_t fs;
	loff_t size;
	void *buf;
	ssize_t ret;

	/* the path had no limit */
	ret = strncpy_from_user(path, user_path, sizeof(path));
	if (ret < 0 || ret == sizeof(path))
		return NULL;
	filp = private_filp_open(path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		ISP_ERROR("[[ %s:%d ]] ISP: open %s pic failed\n", __func__, __LINE__, path);
		return NULL;
	}
	size = i_size_read(file_inode(filp));
	buf = size > INT_MAX ? NULL : private_kmalloc(size, GFP_KERNEL);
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
		private_kfree(buf);
		return NULL;
	}

	return buf;
}

static void *tisp_osd_copy(const void __user *image, u32 size)
{
	void *buf = private_kmalloc(size, GFP_KERNEL);

	if (!buf) {
		ISP_ERROR("[[ %s:%d ]]: Failed to alloc %u KB buffer!\n",
			  __func__, __LINE__, size >> 10);
		return NULL;
	}
	if (copy_from_user(buf, image, size)) {		/* was a memcpy() */
		private_kfree(buf);
		return NULL;
	}

	return buf;
}

/* 1 if there is a new picture, 0 if it stays as it was */
static int tisp_s_osd_pic(struct tisp_msca_channel *c, struct tisp_msca_osd *osd,
			  const struct tisp_osd_pic *pic)
{
	void *image;

	/* oddity: the picture that is there is compared, not the new one */
	if (c->crop_width < osd->width || c->crop_height < osd->height) {
		ISP_WARNING("[[ %s:%d ]] ISP: The width or height of the image exceeds the original image!\n",
			    __func__, __LINE__);
		return 0;
	}
	if (!pic->image)
		return 0;
	/* the size to the edge was negative, and the scaler read far past the picture */
	if (pic->left > c->crop_width || pic->top > c->crop_height) {
		ISP_WARNING("[[ %s:%d ]] ISP: The image begins outside of the original image!\n",
			    __func__, __LINE__);
		return 0;
	}

	if (pic->image_type == TISP_OSD_FILE)
		image = tisp_osd_read_file((const char __user *)pic->image);
	else
		image = tisp_osd_copy((const void __user *)pic->image, pic->height * pic->stride);
	if (!image)		/* the old picture was gone, but still shown */
		return -1;
	tisp_osd_free(osd);

	osd->enable = 1;
	osd->left = pic->left;
	osd->top = pic->top;
	osd->width = pic->width;
	osd->height = pic->height;
	if (pic->left + pic->width > c->crop_width)
		osd->width = c->crop_width - pic->left;
	if (pic->top + pic->height > c->crop_height)
		osd->height = c->crop_height - pic->top;
	osd->addr = (u32)image;
	osd->stride = pic->stride;

	return 1;
}

int tisp_s_osd_attr(int dev, const struct tisp_osd_attr *attr)
{
	struct tisp_mscaler *m = tisp_msca(dev);
	int ch, i, ret, num;

	for (ch = 0; ch < ARRAY_SIZE(attr->ch); ch++) {
		const struct tisp_osd_channel *a = &attr->ch[ch];
		struct tisp_msca_channel *c = &m->ch[ch];

		num = 0;
		for (i = 0; i < MSCA_OSD_NUM; i++) {
			if (a->pic[i].image_type > TISP_OSD_ARRAY)
				ISP_WARNING(" %s:%d chx:%d, pic_num:%d This mode is not supported!\n",
					    __func__, __LINE__, ch, i);
			if (a->pic[i].enable != 1 || a->pic[i].image_type > TISP_OSD_ARRAY) {
				tisp_osd_clear(&c->osd[i]);
				continue;
			}
			ret = tisp_s_osd_pic(c, &c->osd[i], &a->pic[i]);
			if (ret < 0)
				return -1;
			num += ret;
		}
		if (num) {
			c->osd_type = a->type;
			c->osd_order = a->order;
			c->osd_pixel_alpha_disable = a->pixel_alpha_disable;
		}
	}

	return 0;
}

static int tisp_osd_get(const struct tisp_msca_osd *osd, struct tisp_osd_pic *pic)
{
	if (osd->enable != 1)
		return 0;
	pic->left = osd->left;
	pic->top = osd->top;
	pic->width = osd->width;
	pic->height = osd->height;
	pic->image = (char *)(osd->addr + 0x80000000);
	pic->stride = osd->stride;

	return 1;
}

int tisp_g_osd_attr(int dev, struct tisp_osd_attr *attr)
{
	const struct tisp_mscaler *m = tisp_msca(dev);
	int ch, i, num;

	memset(attr, 0, sizeof(*attr));
	for (ch = 0; ch < ARRAY_SIZE(attr->ch); ch++) {
		struct tisp_osd_channel *a = &attr->ch[ch];
		const struct tisp_msca_channel *c = &m->ch[ch];

		num = 0;
		for (i = 0; i < MSCA_OSD_NUM; i++)
			num += tisp_osd_get(&c->osd[i], &a->pic[i]);
		/* oddity: one flag for a channel's pictures, the last one's */
		a->pic[ch].enable = c->osd[MSCA_OSD_NUM - 1].enable == 1;
		if (num) {
			a->type = c->osd_type;
			a->order = c->osd_order;
			a->pixel_alpha_disable = c->osd_pixel_alpha_disable;
		}
	}

	return 0;
}

/* they come from the user, and were not checked */
static bool tisp_osd_valid(int channel, int num)
{
	return channel >= 0 && channel < TISP_CHANNEL_NUM && num >= 0 && num < MSCA_OSD_NUM;
}

/* a picture in memory that the user takes care of */
int tisp_s_osd_single_pic(int dev, int channel, int num, void *attr, const struct tisp_osd_pic *pic)
{
	struct tisp_msca_channel *c = &tisp_msca(dev)->ch[channel];
	struct tisp_msca_osd *osd = &c->osd[num];

	if (!tisp_osd_valid(channel, num))
		return -1;
	ISP_INFO(" [%s:%d] ch:%d, pic:%d, enable:%d, left:%d, top:%d, width:%d, height:%d, image:%p, stride:%d\n",
		 __func__, __LINE__, channel, num, pic->enable, pic->left, pic->top, pic->width,
		 pic->height, pic->image, pic->stride);

	if (pic->enable != 1) {
		tisp_osd_clear(osd);
		return 0;
	}
	/* oddity: the picture that is there is compared, not the new one */
	if (osd->width > c->crop_width || osd->height > c->crop_height) {
		ISP_WARNING("[[ %s:%d ]] ISP: The width or height of the image(ch:%d, osd:%d) exceeds the original image!\n",
			    __func__, __LINE__, channel, num);
		return 0;
	}
	tisp_osd_free(osd);		/* it was lost */
	osd->enable = 1;
	osd->left = pic->left;
	osd->top = pic->top;
	osd->width = pic->width;
	osd->height = pic->height;
	osd->addr = (u32)pic->image;
	osd->foreign = 1;		/* was not set if the picture is too large */
	osd->stride = pic->stride;
	if (pic->left + pic->width > c->crop_width || pic->top + pic->height > c->crop_height) {
		ISP_WARNING("The image overflows the OSD boundary !!!");
		return -1;
	}

	return 0;
}

int tisp_g_osd_single_pic(int dev, int channel, int num, void *attr, struct tisp_osd_pic *pic)
{
	const struct tisp_msca_osd *osd = &tisp_msca(dev)->ch[channel].osd[num];

	memset(pic, 0, sizeof(*pic));
	if (!tisp_osd_valid(channel, num))
		return -1;
	/* it also made the picture "foreign" or not: it doesn't become so by asking */
	pic->enable = osd->enable == 1;
	tisp_osd_get(osd, pic);

	return 0;
}

int tisp_s_osd_single_attr(int dev, const struct tisp_osd_single_attr *attr)
{
	struct tisp_msca_channel *c = &tisp_msca(dev)->ch[attr->channel];
	u32 unused[3] = { 0 };
	int ret;

	if (!tisp_osd_valid(attr->channel, attr->num))
		return -1;
	ret = tisp_s_osd_single_pic(dev, attr->channel, attr->num, unused, &attr->pic);
	c->osd_type = attr->type;
	c->osd_order = attr->order;
	c->osd_pixel_alpha_disable = attr->pixel_alpha_disable;

	return ret;
}

int tisp_g_osd_single_attr(int dev, struct tisp_osd_single_attr *attr)
{
	const struct tisp_msca_channel *c = &tisp_msca(dev)->ch[attr->channel];
	u32 unused[3] = { 0 };
	int ret;

	ret = tisp_g_osd_single_pic(dev, attr->channel, attr->num, unused, &attr->pic);
	if (ret)
		return ret;
	attr->type = c->osd_type;
	attr->order = c->osd_order;
	attr->pixel_alpha_disable = c->osd_pixel_alpha_disable;

	return 0;
}

int tisp_s_draw_attr(int dev, const struct tisp_draw_attr *attr)
{
	struct tisp_mscaler *m = tisp_msca(dev);
	int ch, i, num;

	for (ch = 0; ch < ARRAY_SIZE(attr->draw); ch++) {
		num = 0;
		for (i = 0; i < MSCA_DRAW_NUM; i++) {
			const struct tisp_draw *a = &attr->draw[ch][i];
			struct tisp_msca_draw *d = &m->ch[ch].draw[i];

			d->type = a->type;
			if (a->type > TISP_DRAW_FRAME)
				continue;
			d->enable = a->enable;
			if (!a->enable)
				continue;
			d->x0 = a->x0;
			d->y0 = a->y0;
			d->x1 = a->x1;
			d->y1 = a->y1;
			d->colour = TISP_RGB(*a);
			d->width = a->width;
			d->alpha = a->alpha;
			if (a->type == TISP_DRAW_CORNERS)
				d->corner = a->corner;
			num++;
		}
		if (num && !line_chx[dev][ch])
			line_chx[dev][ch] = 1;
	}

	return 0;
}

int tisp_g_draw_attr(int dev, struct tisp_draw_attr *attr)
{
	const struct tisp_mscaler *m = tisp_msca(dev);
	int ch, i;

	for (ch = 0; ch < ARRAY_SIZE(attr->draw); ch++) {
		for (i = 0; i < MSCA_DRAW_NUM; i++) {
			const struct tisp_msca_draw *d = &m->ch[ch].draw[i];
			struct tisp_draw *a = &attr->draw[ch][i];

			a->type = d->type;
			if (d->type > TISP_DRAW_FRAME)
				continue;
			a->enable = d->enable;
			a->x0 = d->x0;
			a->y0 = d->y0;
			a->x1 = d->x1;
			a->y1 = d->y1;
			a->r = d->colour >> 16;
			a->g = d->colour >> 8;
			a->b = d->colour;
			a->width = d->width;
			a->alpha = d->alpha;
			if (d->type == TISP_DRAW_CORNERS)
				a->corner = d->corner;
		}
	}

	return 0;
}

int tisp_msca_state(void)
{
	return Tzn_Msca_Shd_Sta();
}

/* Called for each frame, from the interrupt. */
void tisp_msca_Shd_ctrl(int dev, int kind)
{
	struct tisp_mscaler *m = tisp_msca(dev);
	int ch;

	switch (kind) {
	case TISP_SHD_OSD:
		Tzn_Msca_Shd_osd(dev, m);
		break;
	case TISP_SHD_MASK:
		Tzn_Msca_Shd_mask(dev, m);
		break;
	case TISP_SHD_LINES:
		ch = line_switch;
		if (line_chx[dev][ch] > 0) {
			Tzn_Msca_Shd_line_chx(dev, m, ch);
			line_chx[dev][ch] = 0;
		}
		line_switch = !ch;
		break;
	default:
		ISP_WARNING("[[ %s:%d ]] Cant not support this omd index!!!\n", __func__, __LINE__);
		break;
	}
}

int tisp_s_fixed_contrast_attr(int dev, const struct tisp_fixed_contrast *attr)
{
	return tisp_bcsh_set_mjpeg_contrast(dev, attr->mode, attr->range_low, attr->range_high);
}
