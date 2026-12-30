/*
 * The settings of the T41 ISP firmware: what the driver's tuning interface
 * calls.  Most of it only passes the settings to the module that they belong
 * to, and keeps the ones that nobody else remembers in tisp_tattr.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/err.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <txx-funcs.h>
#include "tiziano-ae.h"
#include "tiziano-af.h"
#include "tiziano-awb.h"
#include "tiziano-colour.h"
#include "tiziano-lens.h"
#include "tiziano-modules.h"
#include "tiziano-msca.h"
#include "tiziano-tone.h"
#include "tiziano-update.h"

int cust_mode;
int day_night[TISP_PIPE_NUM];

/*
 * The settings of the open tuning interface.  They were allocated by each open,
 * and freed while the interrupt or the firmware's thread could look at the
 * ratios; without them a switch between day and night used address 0.
 */
static struct tisp_tuning_attr attr_open;
static struct tisp_tuning_attr attr_closed = {
	.ratio[0 ... TISP_DEV_NUM - 1].ratio[0 ... TISP_RATIO_NUM - 1].ratio = 128,
};
struct tisp_tuning_attr *tisp_tattr = &attr_closed;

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
	struct tisp_tuning_attr *t = &attr_open;
	int dev, i;

	BUILD_BUG_ON(sizeof(*t) != 0xad4);
	BUILD_BUG_ON(offsetof(struct tisp_tuning_attr, ratio) != 0xb8);
	BUILD_BUG_ON(offsetof(struct tisp_tuning_attr, statis) != 0x238);
	BUILD_BUG_ON(offsetof(struct tisp_tuning_attr, wb) != 0x2c8);
	BUILD_BUG_ON(offsetof(struct tisp_tuning_attr, wb_custom) != 0x910);
	BUILD_BUG_ON(offsetof(struct tisp_tuning_attr, bin) != 0x9ac);

	tisp_tattr = &attr_closed;
	memset(t, 0, sizeof(*t));
	memset(t->saturation, 128, sizeof(t->saturation));
	memset(t->contrast, 128, sizeof(t->contrast));
	memset(t->sharpness, 128, sizeof(t->sharpness));
	memset(t->brightness, 128, sizeof(t->brightness));
	memset(t->hue, 128, sizeof(t->hue));
	for (dev = 0; dev < TISP_DEV_NUM; dev++)
		for (i = 0; i < TISP_RATIO_NUM; i++)
			t->ratio[dev].ratio[i].ratio = 128;
	for (dev = 0; dev < TISP_PIPE_NUM; dev++) {
		t->statis[dev] = statis;
		if (tisp_state_lock(dev)) {
			t->bin[dev] = *tsbin[dev];
			tisp_state_unlock();
		}
	}
	tisp_tattr = t;

	return 0;
}

void tisp_disable_tuning(void)
{
	tisp_tattr = &attr_closed;
}

struct tisp_tuning_attr *tisp_get_tuning(void)
{
	return tisp_tattr;
}

/* ----------------------------- the whole device ------------------------- */

/*
 * "mode": 0 day, 1 night.  The interrupt calls it, too; so the device's state
 * is not locked here.
 */
int tisp_day_or_night_s_ctrl(int dev, int mode)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	/* the scalers' channels that are in use, see struct msca_param */
	const u32 msca_enable = 0xd6;
	struct tisp_tuning *par = tparamsP[dev];
	u8 enable[MSCA_CHANNEL_NUM];
	u32 bypass;

	if (!par)	/* the device doesn't run */
		return -1;

	memcpy(enable, par->msca + msca_enable, sizeof(enable));
	if (mode == 0) {
		day_night[dev] = 0;
		sensor->day_night = 0;
		tisp_params_copy(dev, tparams_day[dev], global_wdr_en[dev], 0, dnw.day_refresh);
	} else if (mode == 1) {
		day_night[dev] = 1;
		sensor->day_night = 1;
		tisp_params_copy(dev, tparams_night[dev], global_wdr_en[dev], 0,
				 dnw.night_refresh);
	} else {
		ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
	}
	memcpy(par->msca + msca_enable, enable, sizeof(enable));

	bypass = tisp_top_bits(top_bypass_global[dev], par->top.bypass) | TOP_BYPASS_UNUSED;
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);
	top_bypass_global[dev] = bypass;

	if (sensor->wdr_en == 1)
		tisp_blc_dn_params_refresh(dev);
	else
		tisp_gib_dn_params_refresh(dev, mode);
	tisp_csccr_mode_update(dev);
	api_ae_dn_par_refresh(dev);
	tisp_awb_dn_params_refresh(dev);
	tisp_lsc_dn_params_refresh(dev);
	tisp_dpc_dn_params_refresh(dev, mode);
	tisp_adr_dn_params_refresh(dev, mode);
	tisp_dmsc_dn_params_refresh(dev, mode);
	tisp_gamma_dn_params_refresh(dev, mode);
	tisp_ccm_dn_params_refresh(dev);
	tisp_clm_dn_params_refresh(dev);
	tisp_bcsh_dn_params_refresh(dev);
	tisp_ysp_dn_params_refresh(dev);
	tisp_mdns_dn_params_refresh(dev, mode);
	tisp_ydns_dn_params_refresh(dev);
	tisp_cdns_dn_params_refresh(dev);
	tisp_hldc_dn_params_refresh(dev);
	tisp_defog_dn_params_refresh(dev, mode, tisp_par_info.sensor[TISP_MAIN].width,
				     tisp_par_info.sensor[TISP_MAIN].height);
	tisp_lce_dn_params_refresh(dev);
	cust_mode = 0;

	return 0;
}

int tisp_day_or_night_g_ctrl(int dev)
{
	return tisp_par_info.sensor[dev].day_night;
}

void tisp_s_module_control(int dev, u32 bypass)
{
	u32 old, changed;

	if (!tisp_state_lock(dev))
		return;
	old = top_bypass_global[dev];
	changed = bypass ^ old;
	bypass = (bypass & TOP_BYPASS_MASK) | (old & ~TOP_BYPASS_MASK);
	if (changed & TOP_BYPASS_MDNS)
		tisp_mdns_start(dev);
	if (changed & (TOP_BYPASS_LCE | TOP_BYPASS_ADR))
		tisp_lce_top_change_state(dev);
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);
	top_bypass_global[dev] = bypass;
	if (changed & TOP_BYPASS_MDNS)
		tisp_mdns_reg_trig(dev);
	tisp_bypass_update(dev);
	tisp_state_unlock();
}

void tisp_g_module_control(int dev, u32 *bypass)
{
	/* the interface knows more sensors than there are devices */
	*bypass = (u32)dev < TISP_PIPE_NUM ? top_bypass_global[dev] & TOP_BYPASS_MASK : 0;
}

/* a byte: the channel, then a bit for each of tisp_msca_channel.flip */
#define FLIP_CHANNEL		0x03
#define FLIP_SHIFT		2

int tisp_s_hv_flip(int dev, const u8 *flip)
{
	u32 channel = *flip & FLIP_CHANNEL;
	int i;

	if (channel >= MSCA_CHANNEL_NUM)	/* was not checked, as below */
		return -1;
	for (i = 0; i < MSCA_FLIP_NUM; i++)
		mscaler.ch[channel].flip[i] = *flip >> (FLIP_SHIFT + i) & 1;
	tisp_msca_set_mirr_flip(dev, &mscaler);

	return 0;
}

int tisp_g_hv_flip(int dev, u8 *flip)
{
	u32 channel = *flip & FLIP_CHANNEL;
	u32 value = channel;
	int i;

	if (channel >= MSCA_CHANNEL_NUM)
		return -1;
	for (i = 0; i < MSCA_FLIP_NUM; i++)
		value |= (mscaler.ch[channel].flip[i] & 1) << (FLIP_SHIFT + i);
	*flip = value;

	return 0;
}

int tisp_lsc_hvflip(int width, int height, int flip, int mirror)
{
	if (!tisp_state_lock(TISP_MAIN))
		return 0;
	tisp_lsc_mirror_flip(width, height, flip, mirror);
	tisp_state_unlock();

	return 0;
}

static int tisp_fps_update(int dev, int fps)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	struct tisp_sensor_limits limits = { .dev = dev };	/* the rest was not initialised */
	int ret;

	ret = sensor_ctrl_main.fps_control((fps >> 16) / (fps & 0xffff), &limits);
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
	tisp_ae_clac_deflicker_cfg(dev);

	return 0;
}

/* "fps": numerator << 16 | denominator */
int tisp_set_fps(int dev, int fps)
{
	int ret;

	if (!(fps & 0xffff))	/* was not checked */
		return -1;
	if (!tisp_state_lock(dev))
		return 0;
	ret = tisp_fps_update(dev, fps);
	tisp_state_unlock();

	return ret;
}

static void tisp_wdr_update(int dev, int enable, u32 bayer)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	const struct tisp_top_param *top = &tparamsP[dev]->top;
	bool night = day_night[dev] != 0;
	u32 bypass, ctl = 0, ctl2, reg, bits;
	int i;

	/* stop and reset the WDR block */
	system_reg_write(ISP_STOP, system_reg_read(ISP_STOP) | 1);
	while (!(system_reg_read(ISP_STOP_STATE) & 1))
		;
	reg = system_reg_read(ISP_RESET);
	system_reg_write(ISP_RESET, reg | ISP_RESET_WDR);
	system_reg_write(ISP_RESET, reg & ~ISP_RESET_WDR);

	bypass = top_bypass_global[dev];
	ISP_INFO("[[ %s:%d ]] vinum is %d wdr en is %d top is 0x%x\n",
		 __func__, __LINE__, dev, enable, bypass);
	tisp_params_copy(dev, night ? tparams_night[dev] : tparams_day[dev], enable, 1,
			 night ? dnw.night_refresh : dnw.day_refresh);
	bypass = tisp_top_bits(bypass, top->bypass);
	ctl2 = tisp_top_bits(0, top->ctl2);
	for (i = 0; i < 32; i++)
		ctl |= tparamsP[TISP_MAIN]->top.ctl[i] << i;
	if (deir_en[TISP_MAIN] == 1)
		ctl |= TOP_CTL_RGBIR;

	tisp_bayer_pattern_set(dev, bayer);
	if (enable == 1) {
		bypass &= ~TOP_BYPASS_WDR;
		sensor->wdr_en = 1;
		reg = system_reg_read(ISP_BAYER(TISP_MAIN));
		bits = ((int)bayer >> 8 & 0x300) | ISP_BAYER_WDR;
	} else {
		sensor->wdr_en = 0;
		bits = (int)system_reg_read(ISP_BAYER(TISP_MAIN)) >> 8 & 0x200;
		reg = system_reg_read(ISP_BAYER(TISP_MAIN));
	}
	system_reg_write(ISP_BAYER(TISP_MAIN), bits | reg);
	top_bypass_global[dev] = bypass;
	system_reg_write(ISP_TOP_BYPASS(dev), bypass);
	system_reg_write(ISP_TOP_CTL2, ctl2);
	system_reg_write(ISP_TOP_CTL, ctl);

	tisp_lsc_wdr_en(dev, enable);
	tisp_ccm_wdr_en(dev, enable);
	tisp_bcsh_wdr_en(dev, enable);
	tisp_gamma_wdr_en(dev, enable);
	tisp_mdns_wdr_en(dev, enable);
	tisp_lce_wdr_en(dev, enable);
	tisp_defog_wdr_en(dev, enable);
	system_reg_write(ISP_WDR_CTL, WDR_CTL_START);
	tisp_adr_linear_switch(dev, enable);
	tisp_dpc_wdr_en(dev, enable);
	tisp_wdr_release();
	tisp_ipc_triger();

	global_wdr_en[dev] = enable;
	ISP_INFO("%s:%d::wdr en is %d,top is 0x%x\n", __func__, __LINE__, enable, bypass);
}

/* "bayer" as in struct tisp_sensor_info */
int tisp_s_wdr_en(int dev, int enable, u32 bayer)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_wdr_update(dev, enable, bayer);
	tisp_state_unlock();

	return 0;
}

int tisp_g_wdr_en(int *enable)
{
	*enable = tisp_par_info.sensor[TISP_MAIN].wdr_en;

	return 0;
}

int tisp_set_wdr_output_mode(int dev, const u32 *mode)
{
	return 0;
}

int tisp_get_wdr_output_mode(int dev, u32 *mode)
{
	return 0;
}

int tisp_switch_bin(int dev, struct tisp_bin_switch *bin)
{
	int ret;

	if (!tisp_state_lock(dev))
		return -1;
	ret = tisp_core_switch_bin(dev, bin);
	if (!ret)
		tisp_tattr->bin[dev] = *tsbin[dev];
	tisp_state_unlock();

	return ret;
}

/* -------------------------------- colours ------------------------------- */

void tisp_set_brightness(int dev, u8 value)
{
	if (!tisp_state_lock(dev))
		return;
	tisp_bcsh_api_set_brightness(dev, &value);
	tisp_state_unlock();
}

void tisp_set_sharpness(int dev, u8 value)
{
	if (!tisp_state_lock(dev))
		return;
	tisp_ysp_sharpness_set(dev, value);
	tisp_state_unlock();
}

void tisp_set_saturation(int dev, u8 value)
{
	if (!tisp_state_lock(dev))
		return;
	tisp_bcsh_api_set_saturation(dev, &value);
	tisp_state_unlock();
}

void tisp_set_contrast(int dev, u8 value)
{
	if (!tisp_state_lock(dev))
		return;
	tisp_bcsh_api_set_contrast(dev, &value);
	tisp_state_unlock();
}

void tisp_set_hue(int dev, u8 value)
{
	if (!tisp_state_lock(dev))
		return;
	tisp_bcsh_api_set_hue(dev, &value);
	tisp_state_unlock();
}

int tisp_set_csc_attr(int dev, const struct csc_info *attr)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_csc_api_set(dev, attr);
	tisp_ccm_refresh_by_csc(dev);
	tisp_bcsh_refresh_by_csc(dev);
	tisp_clm_refresh_by_csc(dev);
	tisp_state_unlock();

	return 0;
}

void tisp_get_csc_attr(int dev, struct csc_info *attr)
{
	if (!tisp_state_lock(dev)) {
		memset(attr, 0, sizeof(*attr));
		return;
	}
	tisp_csc_api_get(dev, attr);
	tisp_state_unlock();
}

int tisp_s_csccr_mode(int dev, const struct csccr_info *info)
{
	int ret;

	if (!tisp_state_lock(dev))
		return 0;
	ret = tisp_csccr_api_set(dev, info);
	tisp_state_unlock();

	return ret;
}

int tisp_g_csccr_mode(int dev, struct csccr_info *info)
{
	int ret;

	if (!tisp_state_lock(dev)) {
		memset(info, 0, sizeof(*info));
		return 0;
	}
	ret = tisp_csccr_api_get(dev, info);
	tisp_state_unlock();

	return ret;
}

/*
 * The user's colour matrix belongs to the CCM block, the saturation to BCSH; if
 * CCM is bypassed, both are BCSH's.
 */
static bool tisp_bcsh_has_ccm(int dev)
{
	return !(top_bypass_global[dev] & TOP_BYPASS_BCSH) &&
	       (top_bypass_global[dev] & TOP_BYPASS_CCM);
}

/* oddity: the two functions work with both blocks in use, too, but report a failure */
static int tisp_ccm_result(int dev)
{
	bool bcsh = !(top_bypass_global[dev] & TOP_BYPASS_BCSH);
	bool ccm = !(top_bypass_global[dev] & TOP_BYPASS_CCM);

	return bcsh == ccm ? -1 : 0;
}

int tisp_g_ccm_attr(int dev, struct ccm_attr *attr)
{
	int ret;

	BUILD_BUG_ON(sizeof(struct ccm_attr) != sizeof(struct bcsh_ccm_attr));

	if (!tisp_state_lock(dev)) {
		memset(attr, 0, sizeof(*attr));
		return 0;
	}
	if (tisp_bcsh_has_ccm(dev))
		tisp_bcsh_api_get_ccm(dev, (struct bcsh_ccm_attr *)attr);
	else
		tisp_ccm_api_get(dev, attr);
	ret = tisp_ccm_result(dev);
	tisp_state_unlock();

	return ret;
}

int tisp_s_ccm_attr(int dev, const struct ccm_attr *attr)
{
	struct bcsh_ccm_attr bcsh = {
		.manual = attr->manual,
		.sat_en = attr->sat_en,
		.matrix = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x10000 },
	};
	int ret;

	if (!tisp_state_lock(dev))
		return 0;
	if (tisp_bcsh_has_ccm(dev)) {
		tisp_bcsh_api_set_ccm(dev, (const struct bcsh_ccm_attr *)attr);
	} else {
		tisp_ccm_api_set(dev, attr);
		if (!(top_bypass_global[dev] & TOP_BYPASS_BCSH))
			tisp_bcsh_api_set_ccm(dev, &bcsh);
	}
	ret = tisp_ccm_result(dev);
	tisp_state_unlock();

	return ret;
}

/* offsets of red, green and blue */
int tisp_s_coefft_wb(int dev, const u16 *offset)
{
	int ret;

	if (!tisp_state_lock(dev))
		return 0;
	ret = tisp_bcsh_api_set_offset_rgb(dev, offset);
	tisp_state_unlock();

	return ret;
}

int tisp_g_coefft_wb(int dev, u16 *offset)
{
	int ret;

	if (!tisp_state_lock(dev)) {
		memset(offset, 0, 3 * sizeof(*offset));
		return 0;
	}
	ret = tisp_bcsh_api_get_offset_rgb(dev, offset);
	tisp_state_unlock();

	return ret;
}

int tisp_s_Gamma(int dev, const struct gamma_attr *attr)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_gamma_set_attr(dev, attr, 0);
	tisp_state_unlock();

	return 0;
}

int tisp_g_Gamma(int dev, struct gamma_attr *attr)
{
	if (!tisp_state_lock(dev)) {
		memset(attr, 0, TISP_GAMMA_ATTR_SIZE);
		return 0;
	}
	tisp_gamma_get_attr(dev, attr, 0);
	tisp_state_unlock();

	return 0;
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
	const struct tisp_ratio *new = attr->ratio;
	struct tisp_ratio *old;
	int i;

	if (!tisp_state_lock(dev))
		return 0;
	old = tisp_tattr->ratio[dev].ratio;
	for (i = 0; i < TISP_RATIO_USED; i++, old++, new++) {
		if (old->enable == new->enable &&
		    (!new->enable || (new->enable == 1 && old->ratio == new->ratio)))
			continue;
		old->enable = new->enable;
		old->ratio = new->enable ? new->ratio : 128;
		set[i](dev);
	}
	tisp_state_unlock();

	return 0;
}

int tisp_g_module_ratio_attr(int dev, struct tisp_module_ratio *attr)
{
	int i;

	for (i = 0; i < TISP_RATIO_USED; i++)
		attr->ratio[i] = tisp_tattr->ratio[dev].ratio[i];

	return 0;
}

/* ------------------------------- exposure ------------------------------- */

int tisp_g_antiflick(int dev, struct tisp_antiflick_attr *attr)
{
	if (!tisp_state_lock(dev)) {
		memset(attr, 0, sizeof(*attr));
		return 0;
	}
	tisp_ae_api_get_antiflick(dev, attr);
	tisp_state_unlock();

	return 0;
}

int tisp_s_antiflick(int dev, const struct tisp_antiflick_attr *attr)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_ae_api_set_antiflick(dev, attr);
	tisp_state_unlock();

	return 0;
}

int tisp_get_antiflicker_step(int dev, void *steps, u16 *num)
{
	if (!tisp_state_lock(dev)) {
		*num = 0;
		return 0;
	}
	api_ae_get_antiflicker_step(dev, steps, num);
	tisp_state_unlock();

	return 0;
}

void tisp_get_ae_tgain(int dev, u32 *tgain)
{
	if (!tisp_state_lock(dev)) {
		*tgain = 0;
		return;
	}
	api_ae_get_tgain(dev, tgain);
	tisp_state_unlock();
}

int tisp_s_ae_scence_attr(int dev, const struct tisp_ae_scence_attr *attr)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_ae_api_set_scene_par(dev, attr);
	tisp_state_unlock();

	return 0;
}

int tisp_g_ae_scence_attr(int dev, struct tisp_ae_scence_attr *attr)
{
	if (!tisp_state_lock(dev)) {
		memset(attr, 0, sizeof(*attr));
		return 0;
	}
	tisp_ae_api_get_scene_par(dev, attr);
	tisp_state_unlock();

	return 0;
}

int tisp_s_ae_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_tattr->expr_unit[dev] = info->unit;
	api_ae_set_exprinfo_attr(dev, info);
	tisp_state_unlock();

	return 0;
}

int tisp_g_ae_exprinfo_attr(int dev, struct tisp_ae_exprinfo *info)
{
	if (!tisp_state_lock(dev)) {
		memset(info, 0, sizeof(*info));
		return 0;
	}
	info->unit = tisp_tattr->expr_unit[dev];
	api_ae_get_exprinfo_attr(dev, info);
	tisp_state_unlock();

	return 0;
}

int tisp_s_ae_explist(int dev, const struct tisp_ae_explist *list)
{
	int ret;

	if (!tisp_state_lock(dev))
		return 0;
	ret = tisp_ae_api_set_exp_list(dev, list->mode, (const void *)list->list);
	tisp_state_unlock();

	return ret;
}

/* without a device the list stays as the caller has it */
int tisp_g_ae_explist(int dev, struct tisp_ae_explist *list)
{
	int ret;

	if (!tisp_state_lock(dev)) {
		list->mode = 0;
		return 0;
	}
	ret = tisp_ae_api_get_exp_list(dev, &list->mode, (void *)list->list);
	tisp_state_unlock();

	return ret;
}

int tisp_s_ae_weight_attr(int dev, const struct tisp_ae_weight_attr *attr)
{
	if (!tisp_state_lock(dev))
		return 0;
	api_ae_set_weight(dev, attr);
	tisp_state_unlock();

	return 0;
}

int tisp_g_ae_weight_attr(int dev, struct tisp_ae_weight_attr *attr)
{
	if (!tisp_state_lock(dev)) {
		memset(attr, 0, sizeof(*attr));
		return 0;
	}
	api_ae_get_weight(dev, attr);
	tisp_state_unlock();

	return 0;
}

/* the histogram for the application, not aligned */
#define STATIS_HIST		10	/* after the shares of its five ranges */
#define STATIS_ZONE		(STATIS_HIST + 4 * AE_HIST_BINS)
#define STATIS_SIZE		(STATIS_ZONE + 4 * TISP_ZONE_NUM)

int tisp_g_ae_statis_attr(int dev, u8 *statis)
{
	struct tisp_ae_statis *hist;
	int i;

	BUILD_BUG_ON(sizeof(struct gsm_hist) > sizeof(*hist));

	hist = private_kmalloc(sizeof(*hist), GFP_KERNEL);
	if (!hist)
		return -ENOMEM;
	if (!tisp_state_lock(dev)) {
		private_kfree(hist);
		memset(statis, 0, STATIS_SIZE);
		return 0;
	}
	if (tisp_tattr->statis[dev].ae.hist_domain)
		tisp_gsm_api_get(dev, (struct gsm_hist *)hist);
	else
		api_ae_get_hist_bin(dev, hist);
	memcpy(statis + STATIS_HIST, hist->hist, sizeof(hist->hist));
	for (i = 0; i < ARRAY_SIZE(hist->hist_5bin); i++) {
		statis[i * 2] = hist->hist_5bin[i];
		statis[i * 2 + 1] = hist->hist_5bin[i] >> 8;
	}
	api_ae_get_y_zone(dev, (u32 *)(statis + STATIS_ZONE));
	tisp_state_unlock();
	private_kfree(hist);

	return 0;
}

int tisp_ae_face_get(int dev, struct tisp_face_attr *face)
{
	if (!tisp_state_lock(dev)) {
		memset(face, 0, sizeof(*face));
		return 0;
	}
	tisp_ae_api_get_faceae(dev, face);
	tisp_state_unlock();

	return 0;
}

int tisp_ae_face_set(int dev, struct tisp_face_attr *face)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_ae_sepc_area(dev, face);
	tisp_state_unlock();

	return 0;
}

void tisp_ae_algo_deinit(int dev)
{
	tisp_ae_algo_deinit_internal(dev);
}

/* ----------------------------- white balance ----------------------------- */

int tisp_s_awb_attr(int dev, const struct tisp_wb_attr *attr)
{
	struct tisp_wb_mode mode = { .mode = attr->mode, .gain = attr->gain };

	if (!tisp_state_lock(dev))
		return 0;
	tisp_awb_set_mode(dev, &mode);
	if (attr->start_enable == 1)
		tisp_awb_set_start(dev, &attr->start);
	tisp_awb_set_frz(dev, attr->freeze);
	if (attr->freeze == 1)
		tisp_awb_set_ct(dev, &attr->ct);
	tisp_tattr->wb_custom[dev] = attr->custom;
	tisp_tattr->wb[dev].start_enable = attr->start_enable;
	tisp_tattr->wb[dev].freeze = attr->freeze;
	tisp_state_unlock();

	return 0;
}

int tisp_g_awb_attr(int dev, struct tisp_wb_attr *attr)
{
	if (!tisp_state_lock(dev)) {
		memset(attr, 0, sizeof(*attr));
		return 0;
	}
	tisp_awb_get_attr(dev, attr);
	attr->custom = tisp_tattr->wb_custom[dev];
	attr->start_enable = tisp_tattr->wb[dev].start_enable;
	attr->freeze = tisp_tattr->wb[dev].freeze;
	tisp_state_unlock();

	return 0;
}

int tisp_s_awb_weight_attr(int dev, const u8 *weight)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_awb_set_weight(dev, weight);
	tisp_state_unlock();

	return 0;
}

int tisp_g_awb_weight_attr(int dev, u8 *weight)
{
	if (!tisp_state_lock(dev)) {
		memset(weight, 0, TISP_ZONE_NUM);
		return 0;
	}
	tisp_awb_get_weight(dev, weight);
	tisp_state_unlock();

	return 0;
}

/* without a device the zones stay as the caller has them */
int tisp_g_awb_statis_attr(int dev, void *zone)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_awb_get_zone(dev, zone);
	tisp_state_unlock();

	return 0;
}

int tisp_g_awb_global_statis_attr(int dev, struct tisp_wb_global_statis *statis)
{
	if (!tisp_state_lock(dev)) {
		memset(statis, 0, sizeof(*statis));
		return 0;
	}
	tisp_awb_get_global_statis(dev, statis);
	tisp_state_unlock();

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

/* --------------------------------- focus --------------------------------- */

int tisp_s_af_weight_attr(int dev, const u8 *weight)
{
	if (!tisp_state_lock(dev))
		return 0;
	tisp_af_api_set_weight(dev, weight);
	tisp_state_unlock();

	return 0;
}

int tisp_g_af_weight_attr(int dev, u8 *weight)
{
	if (!tisp_state_lock(dev)) {
		memset(weight, 0, TISP_ZONE_NUM);
		return 0;
	}
	tisp_af_api_get_weight(dev, weight);
	tisp_state_unlock();

	return 0;
}

int tisp_g_af_statis_attr(int dev, void *zones)
{
	if (!tisp_state_lock(dev)) {
		memset(zones, 0, sizeof(struct tisp_af_statis));
		return 0;
	}
	tisp_af_api_get_statis_info(dev, zones);
	tisp_state_unlock();

	return 0;
}

int tisp_g_af_metric_attr(int dev, struct tisp_af_metric *metric)
{
	if (!tisp_state_lock(dev)) {
		memset(metric, 0, sizeof(*metric));
		return 0;
	}
	tisp_af_api_get_metric(dev, &metric->fv, &metric->fv_alt, &metric->frame_num);
	tisp_state_unlock();

	return 0;
}

/* the statistics can't be configured here */
int tisp_s_statis_config_attr(int dev, const struct tisp_statis_config *config)
{
	return 0;
}

int tisp_g_statis_config_attr(int dev, struct tisp_statis_config *config)
{
	if ((u32)dev < TISP_PIPE_NUM)
		*config = tisp_tattr->statis[dev];
	else
		memset(config, 0, sizeof(*config));

	return 0;
}

/* ------------------------------- the scalers ------------------------------ */

int tisp_s_autozoom_control(int dev, const struct tisp_autozoom *zoom)
{
	int i;

	if (!tisp_state_lock(dev))
		return 0;
	for (i = 0; i < MSCA_CHANNEL_NUM; i++) {
		struct tisp_msca_par *par = &msca[i];

		if (zoom->enable[i] == 1) {
			par->fcrop_x = zoom->x[i];
			par->fcrop_y = zoom->y[i];
			par->fcrop_width = zoom->width[i];
			par->fcrop_height = zoom->height[i];
		} else {
			par->fcrop_x = 0;
			par->fcrop_y = 0;
			par->fcrop_width = mscaler.width;
			par->fcrop_height = mscaler.height;
		}
		ISP_WARNING("%d %d %d %d %d %d\n", i, zoom->enable[i], par->fcrop_x, par->fcrop_y,
			    par->fcrop_width, par->fcrop_height);
	}
	tisp_msca_crop_api(dev, msca);
	tisp_state_unlock();

	return 0;
}

int tisp_g_autozoom_control(int dev, struct tisp_autozoom *zoom)
{
	int i;

	for (i = 0; i < MSCA_CHANNEL_NUM; i++) {
		zoom->x[i] = msca[i].fcrop_x;
		zoom->y[i] = msca[i].fcrop_y;
		zoom->width[i] = msca[i].fcrop_width;
		zoom->height[i] = msca[i].fcrop_height;
	}

	return 0;
}

int tisp_set_scaler_level_control(int dev, const struct tisp_scaler_level *level)
{
	return 0;
}

#define CH_DROP_NUM(channel)	(0xf0130 + (channel) * 0x100)
#define CH_DROP_MASK(channel)	(0xf0134 + (channel) * 0x100)

int tisp_set_frame_drop(int dev, int channel, const struct tisp_frame_drop *drop)
{
	if (drop->enable != 1) {
		system_reg_write(CH_DROP_NUM(channel), 0);
		system_reg_write(CH_DROP_MASK(channel), 0xffffffff);
		return 0;
	}
	if (drop->num > 31) {
		ISP_WARNING("FPS over 32 in the numerator or denominator!!! Setup failed!!!\n");
		return -1;
	}
	system_reg_write(CH_DROP_NUM(channel), drop->num);
	system_reg_write(CH_DROP_MASK(channel), drop->mask);

	return 0;
}

int tisp_get_frame_drop(int dev, int channel, struct tisp_frame_drop *drop)
{
	drop->num = system_reg_read(CH_DROP_NUM(channel));
	drop->mask = system_reg_read(CH_DROP_MASK(channel));
	drop->enable = 1;

	return 0;
}

/*
 * What lies over the pictures; tisp_msca_Shd_ctrl() passes on what changed.  The
 * numbers of the blocks are the user's, and were not checked.
 */
static u32 tisp_colour(const struct tisp_colour *colour)
{
	return colour->r << 16 | colour->g << 8 | colour->b;
}

static void tisp_colour_get(u32 value, struct tisp_colour *colour)
{
	colour->r = value >> 16;
	colour->g = value >> 8;
	colour->b = value;
}

int tisp_s_mscaler_mask_block_attr(int dev, const struct tisp_mask_block *attr)
{
	struct tisp_msca_mask *mask;

	if (attr->channel >= MSCA_CHANNEL_NUM || attr->num >= MSCA_MASK_NUM)
		return -1;
	mask = &mscaler.overlay.mask[attr->channel][attr->num];
	if (attr->enable == 1) {
		mask->enable = 1;
		mask->top = attr->top;
		mask->left = attr->left;
		mask->width = attr->width;
		mask->height = attr->height;
		mask->colour = tisp_colour(&attr->colour);
	} else {
		mask->enable = 0;
	}
	mscaler.overlay.mask_changed |= 1 << (attr->channel * MSCA_MASK_NUM + attr->num);

	return 0;
}

int tisp_g_mscaler_mask_block_attr(int dev, struct tisp_mask_block *attr)
{
	const struct tisp_msca_mask *mask;

	if (attr->channel >= MSCA_CHANNEL_NUM || attr->num >= MSCA_MASK_NUM)
		return -1;
	mask = &mscaler.overlay.mask[attr->channel][attr->num];
	attr->enable = 0;	/* also if there is one */
	if (mask->enable == 1) {
		attr->top = mask->top;
		attr->left = mask->left;
		attr->width = mask->width;
		attr->height = mask->height;
		tisp_colour_get(mask->colour, &attr->colour);
	} else {
		attr->top = 0;
		attr->left = 0;
		attr->width = 0;
		attr->height = 0;
		tisp_colour_get(0, &attr->colour);
	}

	return 0;
}

int tisp_s_osd_attr(int dev, const struct tisp_osd_attr *attr)
{
	struct tisp_msca_overlay *o = &mscaler.overlay;
	int i;

	if (o->osd_type != attr->type) {
		for (i = 0; i < MSCA_OSD_NUM; i++)
			o->osd[i].enable = 0;
		o->osd_changed = (1 << MSCA_OSD_NUM) - 1;
	}
	o->osd_type = attr->type;
	o->osd_order = attr->order;
	o->osd_pixel_alpha_disable = attr->pixel_alpha_disable;

	return 0;
}

int tisp_g_osd_attr(int dev, struct tisp_osd_attr *attr)
{
	const struct tisp_msca_overlay *o = &mscaler.overlay;

	attr->type = o->osd_type;
	attr->order = o->osd_order;
	attr->pixel_alpha_disable = o->osd_pixel_alpha_disable;

	return 0;
}

int tisp_s_osd_block_attr(int dev, const struct tisp_osd_block *attr)
{
	u16 width = msca[0].crop_width, height = msca[0].crop_height;
	struct tisp_msca_osd *osd;

	if (attr->num >= MSCA_OSD_NUM)
		return -1;
	osd = &mscaler.overlay.osd[attr->num];
	if (attr->enable != 1) {
		memset(osd, 0, sizeof(*osd));
		mscaler.overlay.osd_changed |= 1 << attr->num;
		return 0;
	}

	/* oddity: this looks at the block's last size, not at the new one */
	if (width < osd->width || height < osd->height) {
		ISP_WARNING("[[ %s:%d ]] ISP: The width or height of the image (block:%d) exceeds the original image!\n",
			    __func__, __LINE__, attr->num);
		return 0;
	}
	if (attr->left + attr->width > width || attr->top + attr->height > height) {
		ISP_WARNING("----->> left:%d, top:%d, width:%d, height:%d, crop_w:%d. crop_h:%d <<-----\n",
			    attr->left, attr->top, attr->width, attr->height, width, height);
		ISP_ERROR("The image overflows the OSD boundary !!!");
		return -1;
	}
	osd->enable = 1;
	osd->left = attr->left;
	osd->top = attr->top;
	osd->width = attr->width;
	osd->height = attr->height;
	osd->addr = attr->addr;
	osd->stride = attr->stride;
	mscaler.overlay.osd_changed |= 1 << attr->num;

	return 0;
}

/* It has always cleared the number that it is asked for: it gives block 0. */
int tisp_g_osd_block_attr(int dev, struct tisp_osd_block *attr)
{
	const struct tisp_msca_osd *osd = &mscaler.overlay.osd[0];

	memset(attr, 0, sizeof(*attr));
	if (osd->enable == 1) {
		attr->enable = 1;
		attr->left = osd->left;
		attr->top = osd->top;
		attr->width = osd->width;
		attr->height = osd->height;
		attr->addr = osd->addr + KSEG0;
		attr->stride = osd->stride;
	}

	return 0;
}

int tisp_s_draw_block_attr(int dev, const struct tisp_draw_block *attr)
{
	struct tisp_msca_draw *draw;

	if (attr->num >= MSCA_DRAW_NUM)
		return -1;
	draw = &mscaler.overlay.draw[attr->num];
	draw->type = attr->type;
	if (attr->type <= TISP_DRAW_LINE) {
		draw->enable = attr->enable;
		draw->x0 = attr->x0;
		draw->y0 = attr->y0;
		draw->x1 = attr->x1;
		draw->y1 = attr->y1;
		draw->colour = tisp_colour(&attr->colour);
		draw->width = attr->width;
		draw->alpha = attr->alpha;
		if (attr->type == TISP_DRAW_CORNERS)
			draw->corner = attr->corner;
	}
	mscaler.overlay.draw_changed |= 1 << attr->num;

	return 0;
}

int tisp_g_draw_block_attr(int dev, struct tisp_draw_block *attr)
{
	const struct tisp_msca_draw *draw;

	if (attr->num >= MSCA_DRAW_NUM)
		return -1;
	draw = &mscaler.overlay.draw[attr->num];
	attr->type = draw->type;
	if (draw->type > TISP_DRAW_LINE)
		return 0;
	attr->enable = draw->enable;
	attr->x0 = draw->x0;
	attr->y0 = draw->y0;
	attr->x1 = draw->x1;
	attr->y1 = draw->y1;
	attr->width = draw->width;
	attr->alpha = draw->alpha;
	if (draw->type == TISP_DRAW_CORNERS)
		attr->corner = draw->corner;
	/* oddity: green gets the blue, and blue stays as it is */
	attr->colour.r = draw->colour >> 16;
	attr->colour.g = draw->colour;

	return 0;
}

int tisp_msca_state(void)
{
	return 0;
}

void tisp_msca_Shd_ctrl(int dev)
{
	const struct tisp_msca_overlay *o = &mscaler.overlay;

	if (o->osd_changed || o->mask_changed || o->draw_changed)
		tisp_msca_set_omi_api(dev, &mscaler);
}

/* ------------------------------ raw pictures ------------------------------ */

/*
 * These wait for a frame, or sleep for seconds; so they don't lock the state,
 * and tiziano-raw.c takes care of itself.
 */

/* the registers' values for the formats */
static u32 tisp_raw_read_format(u32 format)
{
	if (format == 0)
		return 0x2a;
	if (format == 1)
		return 0x24;
	ISP_ERROR("This module is not supported!!!");

	return format;
}

static u32 tisp_raw_write_format(u32 format)
{
	if (format == 0)
		return 0x20;
	if (format == 1)
		return 0x22;
	ISP_ERROR("This module is not supported!!!");

	return format;
}

static u32 tisp_raw_row_format(u32 format)
{
	if (format == 0)
		return 0x20;
	ISP_ERROR("This module is not supported!!!");

	return format;
}

static void tisp_raw_frame_init(struct tisp_raw_ctl *ctl, u32 enable)
{
	const struct tisp_sensor_info *sensor = &tisp_par_info.sensor[TISP_MAIN];

	BUILD_BUG_ON(sizeof(*ctl) != 0x40);
	memset(ctl, 0, sizeof(*ctl));
	ctl->enable = enable;
	ctl->frame.width = sensor->width;
	ctl->frame.height = sensor->height;
	ctl->frame.wdr = sensor->wdr_en;
}

int tisp_s_raw_rw_control(int dev, const struct tisp_raw_rw *attr)
{
	struct tisp_raw_ctl ctl;

	tisp_raw_frame_init(&ctl, attr->enable);
	ctl.frame.read.enable = attr->enable;
	ctl.frame.read.mode = attr->mode;
	ctl.frame.read.format = tisp_raw_read_format(attr->format);
	ctl.frame.write.enable = attr->enable;
	ctl.frame.write.mode = attr->mode;
	ctl.frame.write.format = tisp_raw_write_format(attr->format);
	memcpy(ctl.buf, attr->buf, sizeof(ctl.buf));
	tisp_raw_set_rw_control(dev, &ctl);

	return 0;
}

int tisp_g_raw_rw_handler(int dev, u32 *addr)
{
	return tisp_raw_get_rw_handler(dev, addr);
}

int tisp_s_raw_rw_handler(int dev, u32 *addr)
{
	return tisp_raw_set_rw_handler(dev, addr);
}

int tisp_s_raw_row_control(int dev, const struct tisp_raw_row *attr)
{
	struct tisp_raw_ctl ctl;

	BUILD_BUG_ON(sizeof(attr->read) != sizeof(ctl.frame.read));

	tisp_raw_frame_init(&ctl, attr->enable);
	memcpy(&ctl.frame.read, &attr->read, sizeof(ctl.frame.read));
	memcpy(&ctl.frame.write, &attr->write, sizeof(ctl.frame.write));
	ctl.frame.read.format = tisp_raw_row_format(attr->read.format);
	ctl.frame.write.format = tisp_raw_row_format(attr->write.format);
	tisp_raw_set_row_control(dev, &ctl);

	return 0;
}
