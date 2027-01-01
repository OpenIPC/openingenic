/*
 * The settings of the T23 ISP firmware: what the tuning interface of the ISP
 * core driver, and the driver itself, can change and ask for.  "vi" is the
 * sensor's index, which the callers check.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/vmalloc.h>

#include "include/tx-isp-debug.h"
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

int cust_mode;
int day_night[TISP_SENSORS];
int flicker_hz = 50;

/*
 * What the user changed, a byte for each setting, for the tuning tool; and the
 * tool's scaler settings.
 */
enum {
	API_DAY_NIGHT	= 0xd,
	API_MASK	= 0xe,
	API_DRAW	= 0xf,
	API_HVFLIP	= 0x11,
	API_BRIGHTNESS	= 0x16,
	API_CONTRAST	= 0x17,
	API_SATURATION	= 0x18,
	API_SHARPNESS	= 0x19,
	API_HUE		= 0x1a,
	API_NUM		= 0x20,
};
static u8 api_ctrl_cfg[TISP_SENSORS][API_NUM];
static struct tisp_msca_cfg st_msca_cfg_info[TISP_SENSORS];
struct tisp_mask_block attr_buf;

/* nothing sets it any more: tisp_msca_api_get_crop_info() tells the zoom */
struct tisp_autozoom *tisp_tattr;

int tisp_enable_tuning(void)
{
	return 0;
}

void tisp_disable_tuning(void)
{
	if (tisp_tattr) {
		private_vfree(tisp_tattr);
		tisp_tattr = NULL;
	}
}

void *tisp_get_tuning(void)
{
	return tisp_tattr;
}

/* ---------------------------- the parameter set ------------------------- */

/* mode: 0 day, 1 night */
int tisp_day_or_night_s_ctrl(int vi, int mode)
{
	if (!tisp_is_started(vi))	/* the sets are not there: was not checked */
		return -1;

	api_ctrl_cfg[vi][API_DAY_NIGHT] = 1;
	tisp_par_info.sensor[vi].day_night = mode;
	if (mode == 0)
		tparamsP[vi] = tparams_day[vi];
	else if (mode == 1)
		tparamsP[vi] = tparams_night[vi];
	else
		ISP_ERROR("[%s:%d]:can not support this mode!!!, mode is %d", __func__, __LINE__, mode);

	/* all modules take their parameters from the set again */
	tisp_top_dn_params_refresh(vi);
	tiziano_defog_dn_params_refresh(vi);
	tiziano_ae_dn_params_refresh(vi);
	tiziano_awb_dn_params_refresh(vi);
	tiziano_dmsc_dn_params_refresh(vi);
	tiziano_sharpen_dn_params_refresh(vi);
	tiziano_mdns_dn_params_refresh(vi);
	tiziano_sdns_dn_params_refresh(vi);
	tiziano_gib_dn_params_refresh(vi);
	tiziano_lsc_dn_params_refresh(vi);
	tiziano_ccm_dn_params_refresh(vi);
	tiziano_clm_dn_params_refresh(vi);
	tiziano_gamma_dn_params_refresh(vi);
	tiziano_adr_dn_params_refresh(vi);
	tiziano_dpc_dn_params_refresh(vi);
	tiziano_af_dn_params_refresh(vi);
	tiziano_bcsh_dn_params_refresh(vi);
	tiziano_ydns_dn_params_refresh(vi);
	tisp_csc_dn_params_refresh(vi, mode);
	cust_mode = 0;

	return 0;
}

int tisp_day_or_night_g_ctrl(int vi)
{
	return tisp_par_info.sensor[vi].day_night;
}

/* One array, which starts at "offset", of both sets that day and night take. */
static int tparams_set_all(int vi, u32 offset, const void *data, int size)
{
	if (!tisp_is_started(vi))	/* the sets are not there: was not checked */
		return -1;
	memcpy((u8 *)tparams_day[vi] + offset, data, size);
	memcpy((u8 *)tparams_night[vi] + offset, data, size);
	return 0;
}
#define TPARAMS_SET_ALL(vi, name, data) \
	tparams_set_all(vi, offsetof(struct tisp_tuning, name), data, \
			sizeof(((struct tisp_tuning *)0)->name))

/* ------------------------------- the picture ---------------------------- */

/* bit 0 mirror, bit 1 flip */
void tisp_hv_flip_enable(int vi, int mode)
{
	struct tisp_mscaler *m = private_vmalloc(sizeof(*m));
	int ch;

	api_ctrl_cfg[vi][API_HVFLIP] = 1;
	if (!m)			/* was not checked */
		return;
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		m->ch[ch].mirror = mode & 1;
		m->ch[ch].flip = mode >> 1 & 1;
	}
	tisp_msca_api_set_mirr_flip(vi, m);
	private_vfree(m);
}

void tisp_hv_flip_get(int vi, u8 *mode)
{
}

int tisp_lsc_hvflip(int vi, int width, int height, int flip, int mirror)
{
	return tisp_lsc_mirror_flip(vi, width, height, flip, mirror);
}

/* fps: numerator << 16 | denominator */
int tisp_set_fps(int vi, int fps)
{
	struct tisp_sensor_ctrl *ctrl = &sensor_ctrl[vi];
	struct tisp_sensor_info *info = &sensor_info[vi];
	int ret = -1;

	/* before the first tisp_init(), or a division by 0: was not checked */
	if (ctrl->set_fps && (fps & 0xffff))
		ret = ctrl->set_fps((fps >> 16) / (fps & 0xffff) & 0xff, ctrl);
	if (ret < 0) {
		ISP_ERROR("fps get wrong!\n");
		return -1;
	}
	info->fps = ret;
	info->min_integration_time = ctrl->min_integration_time;
	info->min_integration_time_native = ctrl->min_integration_time;
	info->max_integration_time_native = ctrl->max_integration_time;
	info->max_integration_time = ctrl->max_integration_time;
	info->integration_time_limit = ctrl->integration_time_limit;
	info->total_width = ctrl->hts;
	info->total_height = ctrl->vts;
	info->min_integration_time_short = ctrl->min_integration_time_short;
	info->max_integration_time_short = ctrl->max_integration_time_short;
	tisp_ae_ctrls[vi].max_integration_time = ctrl->max_integration_time;
	tisp_ae_ctrls[vi].max_integration_time_short = ctrl->max_integration_time_short;
	ISP_INFO("[%s,%d] sensor info: it min %d, it max %d,total width %d,total height %d, it max short %d,it min short %d\n",
		 __func__, __LINE__, info->min_integration_time, info->max_integration_time,
		 info->total_width, info->total_height,
		 info->max_integration_time_short, info->min_integration_time_short);
	if (flicker_hz) {
		tiziano_deflicker_expt_tune(vi, flicker_hz, info->fps,
					    info->total_height, info->total_width);
		ISP_INFO("####%d,%d,%d,%d\n", flicker_hz, info->fps,
			 info->total_height, info->total_width);
	}
	return 0;
}

void tisp_set_brightness(int vi, u8 value)
{
	api_ctrl_cfg[vi][API_BRIGHTNESS] = 1;
	tisp_bcsh_brightness(vi, value);
}

void tisp_set_sharpness(int vi, u8 value)
{
	api_ctrl_cfg[vi][API_SHARPNESS] = 1;
	tisp_dmsc_sharpness_set(vi, value);
}

void tisp_set_saturation(int vi, u8 value)
{
	api_ctrl_cfg[vi][API_SATURATION] = 1;
	tisp_bcsh_saturation(vi, value);
}

void tisp_set_contrast(int vi, u8 value)
{
	api_ctrl_cfg[vi][API_CONTRAST] = 1;
	tisp_bcsh_contrast(vi, value);
}

void tisp_set_hue(int vi, u8 value)
{
	api_ctrl_cfg[vi][API_HUE] = 1;
	tisp_bcsh_s_hue(vi, value);
}

int tisp_get_brightness(int vi)
{
	return tisp_bcsh_g_brightness(vi);
}

int tisp_get_sharpness(int vi)
{
	return tisp_dmsc_sharpness_get(vi);
}

int tisp_get_saturation(int vi)
{
	return tisp_bcsh_g_saturation(vi);
}

int tisp_get_contrast(int vi)
{
	return tisp_bcsh_g_contrast(vi);
}

int tisp_get_bcsh_hue(int vi, u8 *value)
{
	return tisp_bcsh_g_hue(vi, value);
}

/* contrast: mode, low, high */
int tisp_set_bcsh_fixed_contrast(int vi, const u8 *contrast)
{
	tisp_bcsh_set_mjpeg_contrast(vi, contrast[0], contrast[1], contrast[2]);
	return 0;
}

int tisp_s_rgb_coefft(int vi, const u16 *offset)
{
	return tisp_bcsh_s_rgb_coefft(vi, offset);
}

int tisp_g_rgb_coefft(int vi, u16 *offset)
{
	return tisp_bcsh_g_rgb_coefft(vi, offset);
}

int tisp_s_Gamma(int vi, const u16 *lut)
{
	if (TPARAMS_SET_ALL(vi, gamma_rgb_lut_saddr, lut))
		return -1;
	tisp_api_gamma_param_set(vi, lut);
	return 0;
}

int tisp_g_Gamma(int vi, u16 *lut)
{
	int size = 0;

	tisp_api_gamma_param_get(vi, lut, &size);
	if (size != sizeof(((struct tisp_tuning *)0)->gamma_rgb_lut_saddr)) {
		ISP_ERROR("%s,%d:::Get Gamma failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

/*
 * The colour matrix is CCM's, the saturation BCSH's. With one of the two
 * bypassed the other does both.
 */
int tisp_g_ccm_attr(int vi, struct tisp_matrix_attr *attr)
{
	struct tisp_matrix_attr bcsh;
	const u32 *top = st_top_cfg[vi];

	if (top[TOP_BCSH] & 1) {
		tisp_ccm_get_attr(vi, attr);
	} else if (top[TOP_CCM] & 1) {
		tisp_bcsh_get_attr(vi, attr);
	} else {
		tisp_ccm_get_attr(vi, attr);
		tisp_bcsh_get_attr(vi, &bcsh);
		if (bcsh.sat_en == 1)
			attr->sat_en = 1;
	}
	return 0;
}

int tisp_s_ccm_attr(int vi, struct tisp_matrix_attr *attr)
{
	static const s32 identity[9] = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
	struct tisp_matrix_attr bcsh;
	const u32 *top = st_top_cfg[vi];

	if (top[TOP_BCSH] & 1) {
		tisp_ccm_set_attr(vi, attr);
	} else if (top[TOP_CCM] & 1) {
		tisp_bcsh_set_attr(vi, attr);
	} else {
		bcsh = *attr;
		memcpy(bcsh.matrix, identity, sizeof(bcsh.matrix));
		if (attr->sat_en == 1) {
			bcsh.sat_en = 1;
			attr->sat_en = 0;
		}
		tisp_ccm_set_attr(vi, attr);
		tisp_bcsh_set_attr(vi, &bcsh);
	}
	return 0;
}

int tisp_set_csc_attr(int vi, const struct tisp_csc_attr *attr)
{
	if (attr->version < TISP_CSC_USER)
		tisp_set_csc_version(vi, attr->version);
	else if (attr->version == TISP_CSC_USER)
		tisp_set_user_csc(vi, &attr->csc);
	return 0;
}

int tisp_get_csc_attr(int vi, struct tisp_csc_attr *attr)
{
	tisp_get_current_csc(vi, &attr->version, &attr->csc);
	return 0;
}

int tisp_s_3dns_ratio(int vi, u32 ratio)
{
	tisp_api_mdns_ratio_set(vi, ratio);
	return 0;
}

u32 tisp_g_3dns_ratio(int vi)
{
	return tisp_api_mdns_ratio_get(vi);
}

int tisp_s_2dns_ratio(int vi, u32 ratio)
{
	tisp_api_sdns_ratio_set(vi, ratio);
	return 0;
}

u32 tisp_g_2dns_ratio(int vi)
{
	return tisp_api_sdns_ratio_get(vi);
}

int tisp_g_dpc_strength(int vi, u32 *strength)
{
	tisp_g_dpc_str_internal(vi, strength);
	return 0;
}

int tisp_s_dpc_strength(int vi, u32 strength)
{
	tisp_s_dpc_str_internal(vi, strength);
	return 0;
}

int tisp_g_drc_strength(int vi, u32 *strength)
{
	tisp_g_adr_str_internal(vi, strength);
	return 0;
}

int tisp_s_drc_strength(int vi, u32 strength)
{
	tisp_s_adr_str_internal(vi, strength);
	return 0;
}

int tisp_set_defog_strength(int vi, const u8 *strength)
{
	tisp_s_defog_str_internal(vi, strength);
	return 0;
}

int tisp_get_defog_strength(int vi, u8 *strength)
{
	tisp_g_defog_str_internal(vi, strength);
	return 0;
}

/* ------------------------------ blocks on and off ----------------------- */

/*
 * st_top_cfg, which goes to the hardware before each picture of the sensor, as
 * the bypass register's value.
 */
void tisp_top_sel(int vi)
{
	st_top_cfg[vi][TOP_SHADOW] = 1;
}

u32 tisp_top_read(int vi)
{
	u32 value = 0;
	int i;

	for (i = 0; i < TOP_NUM; i++)
		value |= (st_top_cfg[vi][i] != 0) << i;

	return value;
}

/*
 * The first TOP_MODULES blocks.  Temporal noise reduction without luma is bit 31
 * where it is read, but goes with the bit of the block 13 where it is written.
 */
#define MODULE_CONTROL_MDNS_Y	0x80000000

void tisp_s_module_control(int vi, u32 control)
{
	u32 y_enable = !(control >> TOP_CLM & 1);
	int i;

	for (i = 0; i < TOP_MODULES; i++)
		st_top_cfg[vi][i] = control >> i & 1;
	tisp_api_mdns_y_filter_set(vi, &y_enable);
}

void tisp_g_module_control(int vi, u32 *control)
{
	u32 value = 0;
	u32 y_enable;
	int i;

	for (i = 0; i < TOP_NUM; i++)
		value |= st_top_cfg[vi][i] << i;
	tisp_api_mdns_y_filter_get(vi, &y_enable);
	*control = (value & ((1 << TOP_MODULES) - 1)) | (y_enable ? 0 : MODULE_CONTROL_MDNS_Y);
}

/* XXX as in the original, here 1 means on; where st_top_cfg is used it means off */
int tisp_s_adr_enable(int vi, int enable)
{
	const struct tisp_sensor_info *info = &sensor_info[vi];

	if (enable == 1) {
		if (!tisp_is_started(vi))	/* no parameters: was not checked */
			return -1;
		tisp_adr_init(vi, info->width, info->height, info->sensor_num);
		st_top_cfg[vi][TOP_ADR] = 1;
	} else if (enable == 0) {
		st_top_cfg[vi][TOP_ADR] = 0;
	} else {
		ISP_ERROR("adr enable error!!! mode is %d\n", enable);
		return -1;
	}
	return 0;
}

int tisp_s_defog_enable(int vi, int enable)
{
	const struct tisp_sensor_info *info = &sensor_info[vi];

	if (enable == 1) {
		if (!tisp_is_started(vi))	/* no parameters: was not checked */
			return -1;
		tisp_defog_init(vi, info->width, info->height, info->sensor_num);
		st_top_cfg[vi][TOP_DEFOG] = 1;
	} else if (enable == 0) {
		st_top_cfg[vi][TOP_DEFOG] = 0;
	} else {
		ISP_ERROR("defog enable error!!! mode is %d\n", enable);
		return -1;
	}
	return 0;
}

int tisp_g_ncuinfo(void *info)
{
	if (!info) {
		ISP_ERROR("The ncu info addr is NULL!!!\n");
		return -1;
	}

	return 0;
}

/* there is no black level block */
int tisp_get_blc_attr(int vi, void *attr)
{
	return 0;
}

/* and no wide dynamic range: the calls stay for the interface */
int tisp_s_wdr_en(int vi, int enable)
{
	return 0;
}

int tisp_g_wdr_en(int vi, u32 *enable)
{
	return 0;
}

int tisp_s_wdr_init_en(int vi, int enable)
{
	return 0;
}

int tisp_set_wdr_output_mode(int vi, const int *mode)
{
	return 0;
}

int tisp_get_wdr_output_mode(int vi, int *mode)
{
	return 0;
}

/* ------------------------------------ AE -------------------------------- */

void tisp_set_ae_comp(int vi, u8 comp)
{
	tisp_ae_s_comp(vi, comp);
}

void tisp_get_ae_comp(int vi, u8 *comp)
{
	tisp_ae_g_comp(vi, comp);
}

void tisp_get_ae_luma(int vi, u8 *luma)
{
	tisp_ae_g_luma(vi, luma);
}

/* hz: 50, 60, or 0 for off */
int tisp_s_antiflick(int vi, int hz)
{
	const struct tisp_sensor_info *info = &sensor_info[vi];
	struct tisp_tuning *cur = tparamsP[vi];
	u32 para[ARRAY_SIZE(cur->ae_deflicker_para)];
	u32 flicker[ARRAY_SIZE(cur->ae_flicker_t)];

	if (!tisp_is_started(vi))	/* no parameters: was not checked */
		return -1;
	if (hz)
		flicker_hz = hz;
	memcpy(para, cur->ae_deflicker_para, sizeof(para));
	memcpy(flicker, cur->ae_flicker_t, sizeof(flicker));

	if (hz == 50 || hz == 60) {
		para[0] = 1;
	} else if (hz) {
		ISP_ERROR("%s,%d,Cant support this hz(%d)!!!\n", __func__, __LINE__, hz);
		return -1;
	} else {
		para[0] = 0;
	}
	tiziano_deflicker_expt_tune(vi, flicker_hz, info->fps, info->total_height, info->total_width);
	flicker[0] = flicker_hz;
	flicker[1] = info->fps;
	flicker[2] = info->total_height;
	flicker[3] = info->total_width;

	TPARAMS_SET_ALL(vi, ae_deflicker_para, para);
	TPARAMS_SET_ALL(vi, ae_flicker_t, flicker);
	tisp_ae_trig(vi);
	ISP_INFO("%s:%d::deflicker_lt is %d,%d,%d,%d\n", __func__, __LINE__,
		 flicker[0], flicker[1], flicker[2], flicker[3]);
	return 0;
}

/*
 * ae_scene_pare: [0] on, [5] strength of the backlight compensation and [6] of
 * the highlight suppression, both plus one. They exclude each other.
 */
enum {
	SCENE_ENABLE		= 0,
	SCENE_BACKLIGHT		= 5,
	SCENE_HIGHLIGHT		= 6,
};

/* only in the set in use: the change of day and night takes it back */
static int tisp_scene_set(int vi, int index, u32 strength)
{
	u32 *scene;

	if (!tisp_is_started(vi))	/* no parameters: was not checked */
		return -1;
	scene = tparamsP[vi]->ae_scene_pare;
	scene[SCENE_ENABLE] = 1;
	scene[SCENE_BACKLIGHT] = 1;
	scene[SCENE_HIGHLIGHT] = 1;
	scene[index] = strength + 1;
	tisp_ae_trig(vi);
	return 0;
}

int tisp_s_Hilightdepress(int vi, u32 strength)
{
	return tisp_scene_set(vi, SCENE_HIGHLIGHT, strength);
}

int tisp_s_BacklightComp(int vi, u32 strength)
{
	return tisp_scene_set(vi, SCENE_BACKLIGHT, strength);
}

/* these and the weights of the AE zones can't be read with two sensors */
int tisp_g_Hilightdepress(int vi, u32 *strength)
{
	ISP_ERROR("%s,%d:::Get Hilight depress failed!!!\n", __func__, __LINE__);
	return -1;
}

int tisp_g_BacklightComp(int vi, u32 *strength)
{
	ISP_ERROR("%s,%d:::Get Backlight Compensation failed!!!\n", __func__, __LINE__);
	return -1;
}

int tisp_g_aeroi_weight(int vi, u32 *weight)
{
	ISP_ERROR("%s,%d:::Get ae_roi failed!!!\n", __func__, __LINE__);
	return -1;
}

int tisp_g_aezone_weight(int vi, u32 *weight)
{
	ISP_ERROR("%s,%d:::Get ae_zone_weight failed!!!\n", __func__, __LINE__);
	return -1;
}

#define ZONE_WEIGHT_MAX	8

int tisp_s_aeroi_weight(int vi, const u32 *weight)
{
	u32 roui[TISP_ZONE_NUM];	/* the region of no interest */
	int i;

	for (i = 0; i < TISP_ZONE_NUM; i++)
		roui[i] = ZONE_WEIGHT_MAX - weight[i];
	if (TPARAMS_SET_ALL(vi, ae_scene_roi_weight, weight))
		return -1;
	TPARAMS_SET_ALL(vi, ae_scene_roui_weight, roui);
	tisp_ae_trig(vi);
	return 0;
}

int tisp_s_aezone_weight(int vi, const u32 *weight)
{
	if (TPARAMS_SET_ALL(vi, ae_zone_weight, weight))
		return -1;
	tisp_ae_trig(vi);
	return 0;
}

int tisp_g_ev_attr(int vi, void *data)
{
	const struct tisp_sensor_info *info = &sensor_info[vi];
	struct tisp_ev_attr *attr = data;
	struct tisp_ae_ctrls *ae = &tisp_ae_ctrls[vi];
	u32 fps_num = info->fps >> 16;
	u32 fps_den = info->fps & 0xffff;

	if (!fps_num || !info->total_height)	/* before tisp_init(): was not checked */
		return -1;
	attr->integration_time = ae->integration_time;
	attr->ev = ae->ev >> 10;
	attr->ev_log2 = tisp_log2_fixed_to_fixed(ae->ev, 10, 16);
	attr->integration_time_us =
		fix_point_div_64(0, (u64)(attr->integration_time * 1000000) * fps_den,
				 (u32)(fps_num * info->total_height));
	attr->again_log2 = tisp_log2_fixed_to_fixed(ae->again, 10, 5);
	attr->isp_dgain_log2 = tisp_log2_fixed_to_fixed(ae->isp_dgain, 10, 5);
	attr->tgain_db = ae->tgain_db >> 16;
	attr->total_gain = fix_point_mult2_32(10, ae->again, ae->isp_dgain) >> 2;
	attr->max_again_log2 = tisp_log2_fixed_to_fixed(ae->max_again + 4, 10, 5);
	attr->max_isp_dgain_log2 = tisp_log2_fixed_to_fixed(ae->max_isp_dgain + 4, 10, 5);
	attr->dgain_log2 = tisp_log2_fixed_to_fixed(ae->dgain, 10, 5);
	attr->max_dgain_log2 = tisp_log2_fixed_to_fixed(ae->max_dgain, 10, 5);
	attr->min_integration_time = ae->min_integration_time;
	attr->max_integration_time = ae->max_integration_time;
	attr->line_us = fps_den * 1000000 / fps_num / info->total_height;
	attr->manual = ae->integration_time_manual;
	return 0;
}

int tisp_g_ae_hist(int vi, struct tisp_ae_statis *hist)
{
	tisp_ae_get_hist_custome(vi, hist);
	return 0;
}

int tisp_s_ae_hist(int vi, struct tisp_ae_statis hist)
{
	tisp_ae_set_hist_custome(vi, hist);
	return 0;
}

int tisp_s_ae_at_list(int vi, struct tisp_ae_at_list list)
{
	tisp_ae_s_at_list(vi, list);
	return 0;
}

int tisp_g_ae_at_list(int vi, struct tisp_ae_at_list *list)
{
	tisp_ae_g_at_list(vi, list);
	return 0;
}

int tisp_s_ae_attr(int vi, struct tisp_ae_attr attr)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls[vi];

	ctrls.integration_time = attr.integration_time;
	ctrls.integration_time_manual = attr.manual;
	tisp_ae_manual_set(vi, ctrls);
	return 0;
}

int tisp_g_ae_attr(int vi, struct tisp_ae_attr *attr)
{
	struct tisp_ae_ctrls ctrls;

	tisp_ae_manual_get(vi, &ctrls);
	attr->integration_time = ctrls.integration_time;
	attr->manual = ctrls.integration_time_manual;
	return 0;
}

/* min: integration time, then gain */
int tisp_g_ae_min(int vi, u32 *min)
{
	u32 value[2];

	if (tisp_ae_g_min(vi, value))
		return -1;
	min[0] = value[0];
	min[1] = value[1];
	return 0;
}

int tisp_s_ae_min(int vi, struct tisp_ae_min min)
{
	return tisp_ae_s_min(vi, min) < 0 ? -1 : 0;
}

int tisp_s_ae_it_max(int vi, u32 lines)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls[vi];

	ctrls.max_integration_time = lines;
	tisp_ae_min_max_set(vi, ctrls);
	return 0;
}

int tisp_g_ae_it_max(int vi, u32 *lines)
{
	*lines = tisp_ae_ctrls[vi].max_integration_time;
	return 0;
}

int tisp_set_ae_freeze(int vi, int freeze)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls[vi];

	if (freeze != 0 && freeze != 1) {
		ISP_ERROR("ae freeze mode error!!! mode is %d\n", freeze);
		return -1;
	}
	ctrls.manual = freeze;
	ctrls.freeze = freeze;
	tisp_ae_manual_set(vi, ctrls);
	return 0;
}

int tisp_set_ae_attr(int vi, struct tisp_ae_ctrls *ctrls)
{
	return tisp_ae_manual_set(vi, *ctrls);
}

int tisp_get_ae_attr(int vi, struct tisp_ae_ctrls *ctrls)
{
	return tisp_ae_manual_get(vi, ctrls);
}

int tisp_get_ae_state(int vi, void *state)
{
	return tisp_ae_state_get(vi, state);
}

int tisp_g_ae_zone(int vi, void *zone)
{
	tisp_ae_get_y_zone(vi, zone);
	return 0;
}

int tisp_get_antiflicker_step(int vi, u32 *step, u32 *num)
{
	return tisp_ae_get_antiflicker_step(vi, step, num);
}

void tisp_s_max_again(int vi, u32 gain)
{
	tiziano_ae_s_max_again(vi, gain);
}

void tisp_s_max_isp_dgain(int vi, u32 gain)
{
	tiziano_ae_s_max_isp_dgain(vi, gain);
}

void tisp_s_ev_start(int vi, u32 ev)
{
	tiziano_ae_s_ev_start(vi, ev);
}

/*
 * The program's AE is closed; tisp_ae_algo_init(0) after this turns ours on
 * again.  The original freed ours' state here, and the next frame wrote through
 * its NULL pointer: tisp_deinit() does that.
 */
void tisp_ae_algo_deinit(int vi)
{
}

/* ----------------------------------- AWB -------------------------------- */

int tisp_g_wb_attr(int vi, struct tisp_wb_attr *attr)
{
	tisp_g_wb_mode(vi, attr);
	return 0;
}

int tisp_s_wb_attr(int vi, struct tisp_wb_attr attr)
{
	tisp_s_wb_mode(vi, attr);
	return 0;
}

int tisp_g_wb_zone(int vi, void *zone)
{
	tisp_awb_get_zone(vi, zone);
	return 0;
}

int tisp_g_wb_ct(int vi, u32 *ct)
{
	tisp_awb_get_ct(vi, ct);
	return 0;
}

int tisp_s_wb_ct(int vi, u32 *ct)
{
	tisp_awb_set_ct(vi, ct);
	return 0;
}

int tisp_s_awb_cluster(int vi, struct tisp_awb_cluster cluster)
{
	tisp_awb_set_cluster_awb_params(vi, cluster);
	return 0;
}

int tisp_g_awb_cluster(int vi, struct tisp_awb_cluster *cluster)
{
	tisp_awb_get_cluster_awb_params(vi, cluster);
	return 0;
}

int tisp_s_awb_ct_trend(int vi, struct tisp_awb_ct_trend trend)
{
	tisp_awb_set_ct_trend(vi, trend);
	return 0;
}

int tisp_g_awb_ct_trend(int vi, struct tisp_awb_ct_trend *trend)
{
	tisp_awb_get_ct_trend(vi, trend);
	return 0;
}

void tisp_s_wb_frz(int vi, u8 freeze)
{
	tisp_awb_set_frz(vi, freeze);
}

void tisp_g_wb_frz(int vi, u8 *freeze)
{
	tisp_awb_get_frz(vi, freeze);
}

void tisp_s_awb_start(int vi, u32 rgain, u32 bgain)
{
	tiziano_s_awb_start(vi, rgain, bgain);
}

int tisp_g_awb_start(int vi, u32 *gain)
{
	return tiziano_g_awb_start(vi, gain);
}

int tisp_s_awb_algo(int vi, int algo)
{
	tiziano_s_wb_algo(vi, algo);
	return 0;
}

void tisp_awb_algo_deinit(int vi)
{
	tisp_awb_deinit(vi);
}

/* ------------------------------------ AF -------------------------------- */

int tisp_s_af_weight(int vi, const u32 *weight)
{
	if (TPARAMS_SET_ALL(vi, af_weight, weight))
		return -1;
	tisp_api_af_weight_set(vi, weight);
	return 0;
}

int tisp_g_af_weight(int vi, u32 *weight)
{
	int size = 0;

	tisp_api_af_weight_get(vi, weight, &size);
	if (size != TISP_ZONE_NUM * sizeof(*weight)) {
		ISP_ERROR("%s,%d:::Get af_weight failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_g_af_zone(int vi, void *zone)
{
	tisp_af_get_zone(vi, zone);
	return 0;
}

int tisp_g_af_metric(int vi, u32 *fv)
{
	tisp_af_get_metric(vi, fv);
	return 0;
}

int tisp_g_af_attr(int vi, struct tisp_af_attr *attr)
{
	tisp_af_get_attr(vi, attr);
	return 0;
}

int tisp_s_af_attr(int vi, struct tisp_af_attr attr)
{
	tisp_af_set_attr(vi, attr);
	return 0;
}

/* ----------------------------- output channels -------------------------- */

/* from a check of the front crop until what was checked is set: channels may start meanwhile */
DEFINE_MUTEX(tisp_fcrop_mlock);

/* is a front crop a part of the sensor's picture? */
bool tisp_fcrop_is_inside(int vi, u32 left, u32 top, u32 width, u32 height)
{
	u32 w = tisp_par_info.sensor[vi].width;
	u32 h = tisp_par_info.sensor[vi].height;

	if (width && height && left <= w && width <= w - left && top <= h && height <= h - top)
		return true;
	ISP_ERROR("fcrop %ux%u at %u,%u is empty or outside the picture\n", width, height, left, top);
	return false;
}

/*
 * Can the scaler make the picture of a channel, width x height, of a front crop?
 *
 * To enlarge, it has to give more lines than come in.  If that takes more clocks
 * per line of the sensor than the ISP has, it stops until the next boot.  Each
 * channel has the clocks for itself.  Measured at 11250 lines per second, the
 * smallest height of the crop that works and the next one, which stops:
 *
 *	channel		200 MHz		150 MHz		100 MHz
 *	1280x720	96, 92		126, 120	184, 176
 *	640x360		36, 34				72, 68
 *
 * With 1050 clocks for the end of each line all that stop are refused, and of
 * those that work only 184.  Up to twice nothing was seen to stop.
 */
#define MSCA_LINE_END	1050

bool tisp_fcrop_fits(int channel, u32 fcrop_width, u32 fcrop_height, u32 width, u32 height)
{
	const struct tisp_line_rate *rate = &line_rate[channel / TISP_CHANNEL_NUM];
	u32 clk, clocks, need;

	if (!fcrop_width || !fcrop_height) {
		ISP_ERROR("fcrop %ux%u is empty\n", fcrop_width, fcrop_height);
		return false;
	}
	if (height <= fcrop_height * 2 || !rate->lines)
		return true;
	clk = ispcore_clk_rate();
	clocks = clk / rate->lines;
	/* no size is larger than 15 bits: the product fits */
	need = min_t(u32, height, 0x7fff) * (min_t(u32, width, 0x7fff) + MSCA_LINE_END) / fcrop_height;
	if (!clocks || need < clocks)
		return true;
	ISP_ERROR("fcrop %ux%u, ch%d %ux%u: needs %u of %u clocks/line: %u Hz, %u lines/s (%u/%u fps x %u)\n",
		  fcrop_width, fcrop_height, channel, width, height, need, clocks, clk, rate->lines,
		  rate->fps >> 16, rate->fps & 0xffff, rate->total_height);
	return false;
}

/* since its size was set, the crop may have changed; without a crop nothing is checked */
bool tisp_channel_may_start(int channel)
{
	int vi = channel / TISP_CHANNEL_NUM;
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	const struct tisp_msca_ch_cfg *m;

	if (!cfg)
		return true;
	m = &cfg->ch[channel % TISP_CHANNEL_NUM];
	if (!m->fcrop_width || !m->fcrop_height ||
	    (m->fcrop_width == tisp_par_info.sensor[vi].width &&
	     m->fcrop_height == tisp_par_info.sensor[vi].height))
		return true;
	return tisp_fcrop_fits(channel, m->fcrop_width, m->fcrop_height, m->width, m->height);
}

/*
 * Is another size and crop of the scaler's output good for a channel?  Its buffers
 * and the distance between its lines stay those of the channel.
 */
static bool tisp_zoom_fits(int vi, int ch, const struct tisp_autozoom *zoom)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	u32 w = zoom->scaler_width[ch], h = zoom->scaler_height[ch];
	u32 cw = zoom->crop_width[ch], chh = zoom->crop_height[ch];
	const struct tisp_msca_ch_cfg *m;

	if (!cfg)
		return false;
	if (!cw || !chh || w > 0x1fff || h > 0xfff ||
	    zoom->crop_x[ch] > w || cw > w - zoom->crop_x[ch] ||
	    zoom->crop_y[ch] > h || chh > h - zoom->crop_y[ch]) {
		ISP_ERROR("ch%d: crop %ux%u at %u,%u is empty or outside of %ux%u\n", ch, cw, chh,
			  zoom->crop_x[ch], zoom->crop_y[ch], w, h);
		return false;
	}
	m = &cfg->ch[ch];
	if (!cfg->width[ch] || !cfg->height[ch] || !m->fcrop_width || !m->fcrop_height)
		return true;		/* not in use: tisp_msca_channel_attr_set() comes first */
	if (cw > cfg->width[ch] || chh > cfg->height[ch]) {
		ISP_ERROR("ch%d: crop %ux%u is larger than the channel, %ux%u\n", ch, cw, chh,
			  cfg->width[ch], cfg->height[ch]);
		return false;
	}
	return tisp_fcrop_fits(vi * TISP_CHANNEL_NUM + ch, m->fcrop_width, m->fcrop_height, w, h);
}

static int tisp_autozoom_set(int vi, const struct tisp_autozoom *zoom)
{
	struct tisp_msca_channel *m;
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)	/* was not checked */
		if (zoom->crop_enable[ch] == 1 && !tisp_zoom_fits(vi, ch, zoom))
			return -EINVAL;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		m = &msca[vi][ch];
		if (zoom->crop_enable[ch] == 1) {
			m->crop_x = zoom->crop_x[ch];
			m->crop_y = zoom->crop_y[ch];
			m->crop_width = zoom->crop_width[ch];
			m->crop_height = zoom->crop_height[ch];
			m->width = zoom->scaler_width[ch];
			m->height = zoom->scaler_height[ch];
		}
		m->enable = zoom->crop_enable[ch];
		tisp_msca_crop_api(vi, ch, m);
	}

	return 0;
}

int tisp_s_autozoom_control(int vi, const struct tisp_autozoom *zoom)
{
	int ret;

	private_mutex_lock(&tisp_fcrop_mlock);
	ret = tisp_autozoom_set(vi, zoom);
	private_mutex_unlock(&tisp_fcrop_mlock);
	return ret;
}

int tisp_g_autozoom_control(int vi, struct tisp_autozoom *zoom)
{
	memset(zoom, 0, sizeof(*zoom));		/* not all of it is told: was not initialised */
	tisp_msca_api_get_crop_info(vi, zoom);

	return 0;
}

/* the scaler makes its coefficients itself */
void tisp_s_scaler_level_control(int vi, int channel, int method, int level)
{
}

int tisp_set_scaler_level_control(int vi)
{
	return 0;
}

/* each channel has a front crop of its own, from tisp_msca_channel_attr_set() */
void tisp_s_fcrop_control(int vi, struct tisp_fcrop crop)
{
}

void tisp_g_fcrop_control(int vi, struct tisp_fcrop *crop)
{
}

/* per channel */
#define ISP_FRAME_MASK_LEN(ch)	(0xd120 + (ch) * 0x100)
#define ISP_FRAME_MASK(ch)	(0xd124 + (ch) * 0x100)

/* Bit n of fmark: frame n of lsize + 1 is put out. */
int tisp_set_frame_drop(int vi, int channel, const struct tisp_frame_drop *drop)
{
	if (drop->lsize > 31) {
		ISP_WARNING("FPS over 31 in the numerator or denominator!!! Setup failed!!!\n");
		return -1;
	}
	system_reg_write(ISP_FRAME_MASK_LEN(channel), drop->enable ? drop->lsize : 0);
	system_reg_write(ISP_FRAME_MASK(channel), drop->enable ? drop->fmark : 1);

	return 0;
}

int tisp_get_frame_drop(int vi, int channel, struct tisp_frame_drop *drop)
{
	drop->lsize = system_reg_read(ISP_FRAME_MASK_LEN(channel));
	drop->fmark = system_reg_read(ISP_FRAME_MASK(channel));
	drop->enable = 1;

	return 0;
}

/* ------------------------------- overlays ------------------------------- */

/* the masks are set one by one, with tisp_s_mscaler_mask_block_attr() */
int tisp_s_mscaler_mask_attr(int vi, void *attr)
{
	return 0;
}

int tisp_g_mscaler_mask_attr(int vi, void *attr)
{
	return 0;
}

void tisp_deinit_free(void)
{
}

/* The hardware gets the settings before the sensor's next picture. */
int tisp_s_mscaler_mask_block_attr(int vi, const struct tisp_mask_block *mask)
{
	api_ctrl_cfg[vi][API_MASK] = 1;

	return tisp_msca_api_set_mask_out_cfg(vi, mask);
}

int tisp_g_mscaler_mask_block_attr(int vi, struct tisp_mask_block *mask)
{
	return tisp_msca_api_get_mask_out_cfg(vi, mask);
}

int tisp_s_osd_attr(int vi, const struct tisp_osd_attr *attr)
{
	tisp_msca_api_set_osd_out_attribute_cfg(vi, attr);

	return 0;
}

/* XXX nothing sets what these two tell: they give zeros, as in the original */
int tisp_g_osd_attr(int vi, struct tisp_osd_attr *attr)
{
	attr->format = mscaler[0].omi.osd_format;
	attr->order = mscaler[0].omi.osd_order;
	attr->pixel_alpha_disable = mscaler[0].omi.osd_pixel_alpha_disable;

	return 0;
}

/* always gives picture 0: the index is cleared before it is used */
int tisp_g_osd_block_attr(int vi, struct tisp_osd_block *block)
{
	const struct tisp_msca_osd *osd = &mscaler[0].omi.osd[0];

	memset(block, 0, sizeof(*block));
	if (osd->enable == 1) {
		block->enable = 1;
		block->left = osd->left;
		block->top = osd->top;
		block->width = osd->width;
		block->height = osd->height;
		block->paddr = osd->paddr + 0x80000000;	/* the kernel's address */
		block->stride = osd->stride;
	}

	return 0;
}

int tisp_s_osd_block_attr(int vi, const struct tisp_osd_block *block)
{
	return tisp_msca_api_set_osd_out_cfg(vi, block);
}

int tisp_s_draw_block_attr(int vi, const struct tisp_draw_block *draw)
{
	api_ctrl_cfg[vi][API_DRAW] = 1;

	return tisp_msca_api_set_line_out_cfg(vi, draw);
}

int tisp_g_draw_block_attr(int vi, struct tisp_draw_block *draw)
{
	return tisp_msca_api_get_line_out_cfg(vi, draw);
}

int tisp_msca_state(void)
{
	return 0;
}

/* ----------------------------- the tuning tool -------------------------- */

enum {
	API_ID_CTRL		= 0,
	API_ID_DAY_NIGHT	= 1,
	API_ID_MASK		= 2,	/* from here to the flip it reads all the scaler's settings */
	API_ID_DRAW		= 3,
	API_ID_OSD		= 4,
	API_ID_HVFLIP		= 5,
	API_ID_SCALER		= 6,
	API_ID_AUTOZOOM		= 9,
	API_ID_BRIGHTNESS	= 10,
	API_ID_CONTRAST		= 11,
	API_ID_SATURATION	= 12,
	API_ID_SHARPNESS	= 13,
	API_ID_HUE		= 14,
	API_ID_3DNS		= 15,
	API_ID_2DNS		= 16,
};

void tisp_api_param_array_get(u8 vi, void *buf, int *size, u16 id)
{
	struct tisp_autozoom zoom;
	u32 mode;
	u8 value = 0;

	switch (id) {
	case API_ID_CTRL:
		*size = sizeof(api_ctrl_cfg[vi]);
		memcpy(buf, api_ctrl_cfg[vi], *size);
		return;
	case API_ID_DAY_NIGHT:
		mode = tisp_day_or_night_g_ctrl(vi);
		*size = sizeof(mode);
		memcpy(buf, &mode, *size);
		return;
	case API_ID_MASK:
	case API_ID_DRAW:
	case API_ID_OSD:
	case API_ID_HVFLIP:
	case API_ID_SCALER:
		*size = sizeof(st_msca_cfg_info[vi]);
		memcpy(buf, &st_msca_cfg_info[vi], *size);
		return;
	case API_ID_AUTOZOOM:
		tisp_g_autozoom_control(vi, &zoom);
		*size = sizeof(zoom);
		memcpy(buf, &zoom, *size);
		return;
	case API_ID_BRIGHTNESS:
		value = tisp_get_brightness(vi);
		break;
	case API_ID_CONTRAST:
		value = tisp_get_contrast(vi);
		break;
	case API_ID_SATURATION:
		value = tisp_get_saturation(vi);
		break;
	case API_ID_SHARPNESS:
		value = tisp_get_sharpness(vi);
		break;
	case API_ID_HUE:
		tisp_get_bcsh_hue(vi, &value);
		break;
	case API_ID_3DNS:
		value = tisp_g_3dns_ratio(vi);
		break;
	case API_ID_2DNS:
		value = tisp_g_2dns_ratio(vi);
		break;
	default:
		ISP_WARNING("[%s, %d]:  api ctrl_cfg name error !!!\n", __func__, __LINE__);
		return;
	}
	*size = sizeof(value);
	memcpy(buf, &value, *size);
}

/* the line that cfg->index tells */
static void tisp_api_draw_set(int vi, const struct tisp_msca_cfg *cfg)
{
	const struct tisp_msca_line *l = &cfg->ch[0].line[cfg->index];
	struct tisp_draw_block draw = { .index = cfg->index };

	if (cfg->index >= MSCA_LINE_CFG_NUM)	/* was not checked */
		return;
	draw.type = l->type;
	draw.enable = l->enable;
	draw.left = l->x0;
	draw.top = l->y0;
	draw.width = l->x1;
	draw.height = l->y1;
	draw.colour[0] = l->colour >> 16;
	draw.colour[1] = l->colour;	/* as in tisp_msca_api_get_line_out_cfg() */
	draw.alpha = l->alpha;
	draw.line_width = l->width;
	draw.corner = l->corner;
	tisp_s_draw_block_attr(vi, &draw);
}

/* the picture that cfg->index tells, and what all have in common */
static void tisp_api_osd_set(int vi, const struct tisp_msca_cfg *cfg)
{
	const struct tisp_msca_osd *osd = &cfg->ch[0].osd[cfg->index];
	struct tisp_osd_block block = { .index = cfg->index };
	struct tisp_osd_attr attr = {
		.format = cfg->ch[0].osd_format,
		.order = cfg->ch[0].osd_order,
		.pixel_alpha_disable = cfg->ch[0].osd_pixel_alpha_disable,
	};

	tisp_s_osd_attr(vi, &attr);
	if (cfg->index >= MSCA_OSD_NUM)		/* was not checked */
		return;
	block.enable = osd->enable;
	block.left = osd->left;
	block.top = osd->top;
	block.width = osd->width;
	block.height = osd->height;
	block.paddr = osd->paddr;
	block.stride = osd->stride;
	tisp_s_osd_block_attr(vi, &block);
}

void tisp_api_param_array_set(int vi, const void *buf, u16 id)
{
	struct tisp_msca_cfg *cfg = &st_msca_cfg_info[vi];
	struct tisp_autozoom zoom;
	u32 value;
	u8 byte = *(const u8 *)buf;

	memcpy(&value, buf, sizeof(value));
	switch (id) {
	case API_ID_CTRL:
		memcpy(api_ctrl_cfg[vi], buf, sizeof(api_ctrl_cfg[vi]));
		break;
	case API_ID_DAY_NIGHT:
		tisp_day_or_night_s_ctrl(vi, value);
		break;
	case API_ID_MASK:
		memcpy(&attr_buf, buf, sizeof(attr_buf));
		tisp_s_mscaler_mask_block_attr(vi, &attr_buf);
		break;
	case API_ID_DRAW:
		memcpy(cfg, buf, sizeof(*cfg));
		tisp_api_draw_set(vi, cfg);
		break;
	case API_ID_OSD:
		memcpy(cfg, buf, sizeof(*cfg));
		tisp_api_osd_set(vi, cfg);
		break;
	case API_ID_HVFLIP:
		memcpy(cfg, buf, sizeof(*cfg));
		tisp_hv_flip_enable(vi, (u8)(cfg->ch[0].flip << 1 | cfg->ch[0].mirror));
		break;
	case API_ID_AUTOZOOM:
		memcpy(&zoom, buf, sizeof(zoom));
		tisp_s_autozoom_control(vi, &zoom);
		break;
	case API_ID_BRIGHTNESS:
		tisp_set_brightness(vi, byte);
		break;
	case API_ID_CONTRAST:
		tisp_set_contrast(vi, byte);
		break;
	case API_ID_SATURATION:
		tisp_set_saturation(vi, byte);
		break;
	case API_ID_SHARPNESS:
		tisp_set_sharpness(vi, byte);
		break;
	case API_ID_HUE:
		tisp_set_hue(vi, byte);
		break;
	case API_ID_3DNS:
		tisp_s_3dns_ratio(vi, value);
		break;
	case API_ID_2DNS:
		tisp_s_2dns_ratio(vi, value);
		break;
	default:
		ISP_WARNING("[%s, %d]:  api ctrl_cfg name error !!!\n", __func__, __LINE__);
		break;
	}
}
