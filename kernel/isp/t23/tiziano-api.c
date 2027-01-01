/*
 * The settings of the T23 ISP firmware: what the tuning interface of the ISP
 * core driver, and the driver itself, can change and ask for.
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
int day_night[2];
int flicker_hz = 50;

/* the user's zoom settings, there while tuning is enabled */
struct tisp_autozoom *tisp_tattr;

int tisp_enable_tuning(void)
{
	if (!tisp_tattr)	/* the last one was lost at each open */
		tisp_tattr = private_vmalloc(sizeof(*tisp_tattr));
	if (tisp_tattr)		/* could be read before it was written */
		memset(tisp_tattr, 0, sizeof(*tisp_tattr));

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

/* The parameters say which blocks to bypass. */
static u32 tisp_top_bypass(u32 value)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(tparams.cur.top_bypass); i++)
		value = (value & ~(1 << i)) + (tparams.cur.top_bypass[i] << i);

	return value;
}

/* All modules take their parameters from tparams.cur again. */
static void tisp_params_refresh(void)
{
	u32 bypass = tisp_top_bypass(system_reg_read(ISP_TOP_BYPASS));

	system_reg_write(ISP_TOP_BYPASS, (bypass & 0xb577fffd) | 0x34000009);

	tiziano_defog_dn_params_refresh();
	tiziano_ae_dn_params_refresh();
	tiziano_awb_dn_params_refresh();
	tiziano_dmsc_dn_params_refresh();
	tiziano_sharpen_dn_params_refresh();
	tiziano_mdns_dn_params_refresh();
	tiziano_sdns_dn_params_refresh();
	tiziano_gib_dn_params_refresh();
	tiziano_lsc_dn_params_refresh();
	tiziano_ccm_dn_params_refresh();
	tiziano_clm_dn_params_refresh();
	tiziano_gamma_dn_params_refresh();
	tiziano_adr_dn_params_refresh();
	tiziano_dpc_dn_params_refresh();
	tiziano_af_dn_params_refresh();
	tiziano_bcsh_dn_params_refresh();
	tiziano_ydns_dn_params_refresh();
}

/* mode: 0 day, 1 night */
static int tisp_params_select(int dev, int mode)
{
	const struct tisp_tuning *t = mode == 0 ? tparams_day : tparams_night;

	if (mode != 0 && mode != 1)
		return -1;
	if (t)			/* no tisp_init() yet: was not checked */
		memcpy(&tparams.cur, t, sizeof(tparams.cur));
	tisp_par_info.sensor[dev].day_night = mode;

	return 0;
}

int tisp_day_or_night_s_ctrl(int dev, int mode)
{
	if (tisp_params_select(dev, mode))
		ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
	else
		day_night[dev] = 0;	/* not the mode, so the custom mode goes back to the day */
	tisp_params_refresh();
	cust_mode = 0;

	return 0;
}

int tisp_day_or_night_g_ctrl(int dev)
{
	return tisp_par_info.sensor[dev].day_night;
}

int tisp_cust_mode_s_ctrl(int dev, int enable)
{
	if (!tparams_cust)
		return -1;

	if (enable == 1) {
		memcpy(&tparams.cur, tparams_cust, sizeof(tparams.cur));
		cust_mode = 1;
	} else if (enable == 0) {
		if (day_night[dev] == 0)
			memcpy(&tparams.cur, tparams_day, sizeof(tparams.cur));
		else if (day_night[dev] == 1)
			memcpy(&tparams.cur, tparams_night, sizeof(tparams.cur));
		else
			ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
		cust_mode = 0;
	}
	tisp_params_refresh();

	return 0;
}

int tisp_cust_mode_g_ctrl(int dev)
{
	return tparams_cust ? cust_mode : -1;
}

/* Load another tuning file and use it. */
int tisp_switch_bin(struct tisp_bin_switch *bin)
{
	int mode = tisp_par_info.sensor[0].day_night;
	int ret;

	system_reg_read(ISP_TOP_BYPASS);
	ret = tisp_core_switch_bin(bin);
	if (tisp_params_select(0, mode))
		ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
	tisp_params_refresh();
	if (ret)
		ISP_ERROR("[[ %s:%d ]] no bin file on the system!!!\n", __func__, __LINE__);

	return ret;
}

/* One array of the set in use and of both sets that day and night take. */
static int tparams_set_all(void *cur, const void *data, int size)
{
	u32 offset = (u8 *)cur - (u8 *)&tparams.cur;

	if (!tisp_is_started())		/* the sets are not there: was not checked */
		return -1;
	memcpy(cur, data, size);
	memcpy((u8 *)tparams_day + offset, data, size);
	memcpy((u8 *)tparams_night + offset, data, size);
	return 0;
}

/* ------------------------------- the picture ---------------------------- */

static void tisp_mirr_flip(int dev, u8 mirror, u8 flip)
{
	struct tisp_mscaler *m = private_vmalloc(sizeof(*m));
	int ch;

	if (!m)			/* was not checked */
		return;
	memset(m, 0, sizeof(*m));
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		m->ch[ch].mirror = mirror;
		m->ch[ch].flip = flip;
	}
	tisp_msca_api_set_mirr_flip(dev, m);
	private_vfree(m);
}

/* turns the flip off; what it set there was not initialised */
void tisp_mirror_enable(int dev, int enable)
{
	tisp_mirr_flip(dev, enable, 0);
}

/* tisp_hv_flip_enable() does it */
void tisp_flip_enable(int dev, int enable)
{
}

/* bit 0 mirror, bit 1 flip */
void tisp_hv_flip_enable(int dev, int mode)
{
	tisp_mirr_flip(dev, mode & 1, mode >> 1 & 1);
}

void tisp_hv_flip_get(int dev, u8 *mode)
{
}

int tisp_lsc_hvflip(int dev, int width, int height, int flip, int mirror)
{
	return tisp_lsc_mirror_flip(dev, width, height, flip, mirror);
}

/* fps: numerator << 16 | denominator */
int tisp_set_fps(int dev, int fps)
{
	int ret = !sensor_ctrl.set_fps ? -1 :	/* before the first tisp_init(): was not checked */
		sensor_ctrl.set_fps((fps >> 16) / (fps & 0xffff) & 0xff, &sensor_ctrl);

	if (ret < 0) {
		ISP_ERROR("fps get wrong!\n");
		return -1;
	}
	sensor_info.fps = ret;
	sensor_info.min_integration_time = sensor_ctrl.min_integration_time;
	sensor_info.min_integration_time_native = sensor_ctrl.min_integration_time;
	sensor_info.max_integration_time_native = sensor_ctrl.max_integration_time;
	sensor_info.max_integration_time = sensor_ctrl.max_integration_time;
	sensor_info.integration_time_limit = sensor_ctrl.integration_time_limit;
	sensor_info.total_width = sensor_ctrl.hts;
	sensor_info.total_height = sensor_ctrl.vts;
	sensor_info.min_integration_time_short = sensor_ctrl.min_integration_time_short;
	sensor_info.max_integration_time_short = sensor_ctrl.max_integration_time_short;
	tisp_ae_ctrls.max_integration_time = sensor_ctrl.max_integration_time;
	tisp_ae_ctrls.max_integration_time_short = sensor_ctrl.max_integration_time_short;
	ISP_INFO("[%s,%d] sensor info: it min %d, it max %d,total width %d,total height %d, it max short %d,it min short %d\n",
		 __func__, __LINE__, sensor_info.min_integration_time, sensor_info.max_integration_time,
		 sensor_info.total_width, sensor_info.total_height,
		 sensor_info.max_integration_time_short, sensor_info.min_integration_time_short);
	if (flicker_hz) {
		tiziano_deflicker_expt_tune(flicker_hz, sensor_info.fps,
					    sensor_info.total_height, sensor_info.total_width);
		ISP_INFO("####%d,%d,%d,%d\n", flicker_hz, sensor_info.fps,
			 sensor_info.total_height, sensor_info.total_width);
	}
	return 0;
}

void tisp_set_brightness(int dev, u8 value)
{
	tisp_bcsh_brightness(dev, value);
}

void tisp_set_sharpness(int dev, u8 value)
{
	tisp_dmsc_sharpness_set(value);
}

void tisp_set_saturation(int dev, u8 value)
{
	tisp_bcsh_saturation(dev, value);
}

void tisp_set_contrast(int dev, u8 value)
{
	tisp_bcsh_contrast(dev, value);
}

void tisp_set_bcsh_hue(int dev, u8 value)
{
	tisp_bcsh_s_hue(dev, value);
}

int tisp_get_brightness(int dev)
{
	return tisp_bcsh_g_brightness(dev);
}

int tisp_get_sharpness(int dev)
{
	return tisp_dmsc_sharpness_get();
}

int tisp_get_saturation(int dev)
{
	return tisp_bcsh_g_saturation(dev);
}

int tisp_get_contrast(int dev)
{
	return tisp_bcsh_g_contrast(dev);
}

int tisp_get_bcsh_hue(int dev, u8 *value)
{
	return tisp_bcsh_g_hue(dev, value);
}

/* contrast: mode, low, high */
int tisp_set_bcsh_fixed_contrast(int dev, const u8 *contrast)
{
	tisp_bcsh_set_mjpeg_contrast(dev, contrast[0], contrast[1], contrast[2]);
	return 0;
}

int tisp_s_rgb_coefft(int dev, const u16 *offset)
{
	return tisp_bcsh_s_rgb_coefft(dev, offset);
}

int tisp_g_rgb_coefft(int dev, u16 *offset)
{
	return tisp_bcsh_g_rgb_coefft(dev, offset);
}

int tisp_s_Gamma(int dev, const u16 *lut)
{
	if (tparams_set_all(tparams.cur.gamma_rgb_lut_saddr, lut, sizeof(tparams.cur.gamma_rgb_lut_saddr)))
		return -1;
	tisp_api_gamma_param_set(dev, lut);
	return 0;
}

int tisp_g_Gamma(int dev, u16 *lut)
{
	int size = 0;

	tisp_api_gamma_param_get(dev, lut, &size);
	if (size != sizeof(tparams.cur.gamma_rgb_lut_saddr)) {
		ISP_ERROR("%s,%d:::Get Gamma failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

/*
 * The colour matrix is CCM's, the saturation BCSH's. With one of the two
 * bypassed the other does both.
 */
int tisp_g_ccm_attr(int dev, struct tisp_matrix_attr *attr)
{
	struct tisp_matrix_attr bcsh;
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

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
	static const s32 identity[9] = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
	struct tisp_matrix_attr bcsh;
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (bypass & TOP_BYPASS_BCSH) {
		tisp_ccm_set_attr(dev, attr);
	} else if (bypass & TOP_BYPASS_CCM) {
		tisp_bcsh_set_attr(dev, attr);
	} else {
		bcsh = *attr;
		memcpy(bcsh.matrix, identity, sizeof(bcsh.matrix));
		if (attr->sat_en) {
			bcsh.sat_en = 1;
			attr->sat_en = 0;
		}
		tisp_ccm_set_attr(dev, attr);
		tisp_bcsh_set_attr(dev, &bcsh);
	}
	return 0;
}

int tisp_set_csc_attr(int dev, const struct tisp_csc_attr *attr)
{
	if (attr->version < TISP_CSC_USER)
		tisp_set_csc_version(dev, attr->version);
	else if (attr->version == TISP_CSC_USER)
		tisp_set_user_csc(dev, &attr->csc);
	return 0;
}

int tisp_get_csc_attr(int dev, struct tisp_csc_attr *attr)
{
	tisp_get_current_csc(dev, &attr->version, &attr->csc);
	return 0;
}

int tisp_s_3dns_ratio(int dev, u32 ratio)
{
	tisp_s_mdns_ratio(ratio);
	return 0;
}

int tisp_s_2dns_ratio(int dev, u32 ratio)
{
	tisp_s_sdns_ratio(ratio);
	return 0;
}

int tisp_g_dpc_strength(int dev, u32 *strength)
{
	tisp_g_dpc_str_internal(dev, strength);
	return 0;
}

int tisp_s_dpc_strength(int dev, u32 strength)
{
	tisp_s_dpc_str_internal(strength);
	return 0;
}

int tisp_g_drc_strength(int dev, u32 *strength)
{
	tisp_g_adr_str_internal(dev, strength);
	return 0;
}

int tisp_s_drc_strength(int dev, u32 strength)
{
	tisp_s_adr_str_internal(strength);
	return 0;
}

int tisp_set_defog_strength(int dev, const u8 *strength)
{
	tisp_s_defog_str_internal(dev, strength);
	return 0;
}

int tisp_get_defog_strength(int dev, u8 *strength)
{
	tisp_g_defog_str_internal(dev, strength);
	return 0;
}

/* ------------------------------ blocks on and off ----------------------- */

int tisp_top_sel(void)
{
	system_reg_write(ISP_TOP_BYPASS, system_reg_read(ISP_TOP_BYPASS) | 0x80000000);
	return 0;
}

u32 tisp_top_read(void)
{
	return system_reg_read(ISP_TOP_BYPASS);
}

/*
 * Bits 0 to 18 of the bypass register.  Temporal noise reduction without luma
 * is bit 31 where it is read, but goes with the bypass bit 13 where it is written.
 */
#define MODULE_CONTROL_MASK	0x7ffff
#define MODULE_CONTROL_MDNS_Y	0x80000000

void tisp_s_module_control(int dev, u32 control)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);
	u32 y_enable = !(control & TOP_BYPASS_CLM);

	tisp_api_mdns_y_filter_set(dev, &y_enable);
	system_reg_write(ISP_TOP_BYPASS,
			 (control & MODULE_CONTROL_MASK) | (bypass & ~MODULE_CONTROL_MASK));
}

void tisp_g_module_control(int dev, u32 *control)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);
	u32 y_enable;

	tisp_api_mdns_y_filter_get(dev, &y_enable);
	*control = (bypass & MODULE_CONTROL_MASK) | (y_enable ? 0 : MODULE_CONTROL_MDNS_Y);
}

int tisp_s_adr_enable(int dev, int enable)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (enable == 1) {
		tiziano_adr_init(dev, sensor_info.width, sensor_info.height);
		bypass &= ~TOP_BYPASS_ADR;
	} else if (enable == 0) {
		bypass |= TOP_BYPASS_ADR;
	} else {
		ISP_ERROR("adr enable error!!! mode is %d\n", enable);
		return -1;
	}
	system_reg_write(ISP_TOP_BYPASS, bypass);
	return 0;
}

int tisp_s_defog_enable(int dev, int enable)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (enable == !(bypass & TOP_BYPASS_DEFOG))
		return 0;
	if (enable == 1) {
		system_reg_write(ISP_TOP_BYPASS, bypass & ~TOP_BYPASS_DEFOG);
		tiziano_defog_init(dev, sensor_info.width, sensor_info.height);
	} else if (enable == 0) {
		system_reg_write(ISP_TOP_BYPASS, bypass | TOP_BYPASS_DEFOG);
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
int tisp_get_blc_attr(int dev, void *attr)
{
	return 0;
}

/* and no wide dynamic range: the calls stay for the interface */
int tisp_s_wdr_en(int dev, int enable)
{
	return 0;
}

int tisp_g_wdr_en(int dev, u32 *enable)
{
	return 0;
}

int tisp_s_wdr_init_en(int dev, int enable)
{
	return 0;
}

int tisp_set_wdr_output_mode(int dev, const int *mode)
{
	return 0;
}

int tisp_get_wdr_output_mode(int dev, int *mode)
{
	return 0;
}

/* ------------------------------------ AE -------------------------------- */

void tisp_set_ae_comp(int dev, u8 comp)
{
	tisp_ae_s_comp(comp);
}

void tisp_get_ae_comp(int dev, u8 *comp)
{
	tisp_ae_g_comp(dev, comp);
}

void tisp_get_ae_luma(int dev, u8 *luma)
{
	tisp_ae_g_luma(luma);
}

/* hz: 50, 60, or 0 for off */
int tisp_s_antiflick(int dev, int hz)
{
	struct tisp_tuning *cur = &tparams.cur;
	u32 para[ARRAY_SIZE(cur->ae_deflicker_para)];
	u32 flicker[ARRAY_SIZE(cur->ae_flicker_t)];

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
	tiziano_deflicker_expt_tune(flicker_hz, sensor_info.fps,
				    sensor_info.total_height, sensor_info.total_width);
	flicker[0] = flicker_hz;
	flicker[1] = sensor_info.fps;
	flicker[2] = sensor_info.total_height;
	flicker[3] = sensor_info.total_width;

	tparams_set_all(cur->ae_deflicker_para, para, sizeof(para));
	tisp_api_ae_deflick_para_set(dev, para);
	tparams_set_all(cur->ae_flicker_t, flicker, sizeof(flicker));
	tisp_api_ae_flick_t_set(dev, flicker);
	tisp_ae_trig();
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
#define SCENE_NUM	ARRAY_SIZE(tparams.cur.ae_scene_pare)

static void tisp_scene_set(int dev, int index, u32 strength)
{
	u32 scene[SCENE_NUM];

	memcpy(scene, tparams.cur.ae_scene_pare, sizeof(scene));
	scene[SCENE_ENABLE] = 1;
	scene[SCENE_BACKLIGHT] = 1;
	scene[SCENE_HIGHLIGHT] = 1;
	scene[index] = strength + 1;
	memcpy(tparams.cur.ae_scene_pare, scene, sizeof(scene));
	tisp_api_ae_scene_pare_set(dev, scene);
	tisp_ae_trig();
}

static int tisp_scene_get(int dev, int index, u32 *strength)
{
	u32 scene[SCENE_NUM];
	int size = 0;

	tisp_api_ae_scene_pare_get(dev, scene, &size);
	if (size != sizeof(scene))
		return -1;
	*strength = scene[SCENE_ENABLE] ? scene[index] - 1 : 0;
	return 0;
}

int tisp_s_Hilightdepress(int dev, u32 strength)
{
	tisp_scene_set(dev, SCENE_HIGHLIGHT, strength);
	return 0;
}

int tisp_g_Hilightdepress(int dev, u32 *strength)
{
	if (tisp_scene_get(dev, SCENE_HIGHLIGHT, strength)) {
		ISP_ERROR("%s,%d:::Get Hilight depress failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_s_BacklightComp(int dev, u32 strength)
{
	tisp_scene_set(dev, SCENE_BACKLIGHT, strength);
	return 0;
}

int tisp_g_BacklightComp(int dev, u32 *strength)
{
	if (tisp_scene_get(dev, SCENE_BACKLIGHT, strength)) {
		ISP_ERROR("%s,%d:::Get Backlight Compensation failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

#define ZONE_WEIGHT_MAX	8

int tisp_s_aeroi_weight(int dev, const u32 *weight)
{
	u32 roui[TISP_ZONE_NUM];	/* the region of no interest */
	int i;

	for (i = 0; i < TISP_ZONE_NUM; i++)
		roui[i] = ZONE_WEIGHT_MAX - weight[i];
	if (tparams_set_all(tparams.cur.ae_scene_roi_weight, weight, sizeof(roui)))
		return -1;
	tparams_set_all(tparams.cur.ae_scene_roui_weight, roui, sizeof(roui));
	tisp_api_ae_roi_weight_set(dev, weight);
	tisp_api_ae_roui_weight_set(dev, roui);
	tisp_ae_trig();
	return 0;
}

int tisp_g_aeroi_weight(int dev, u32 *weight)
{
	int size = 0;

	tisp_api_ae_roi_weight_get(dev, weight, &size);
	if (size != TISP_ZONE_NUM * sizeof(*weight)) {
		ISP_ERROR("%s,%d:::Get ae_roi failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_s_aezone_weight(int dev, const u32 *weight)
{
	int size = TISP_ZONE_NUM * sizeof(*weight);

	if (tparams_set_all(tparams.cur.ae_zone_weight, weight, size))
		return -1;
	tisp_api_ae_zone_weight_set(dev, weight);
	tisp_ae_trig();
	return 0;
}

int tisp_g_aezone_weight(int dev, u32 *weight)
{
	int size = 0;

	tisp_api_ae_zone_weight_get(dev, weight, &size);
	if (size != TISP_ZONE_NUM * sizeof(*weight)) {
		ISP_ERROR("%s,%d:::Get ae_zone_weight failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_g_ev_attr(int dev, void *data)
{
	struct tisp_ev_attr *attr = data;
	struct tisp_ae_ctrls *ae = &tisp_ae_ctrls;
	u32 fps_num = sensor_info.fps >> 16;
	u32 fps_den = sensor_info.fps & 0xffff;

	attr->integration_time = ae->integration_time;
	attr->ev = ae->ev >> 10;
	attr->ev_log2 = tisp_log2_fixed_to_fixed(ae->ev, 10, 16);
	attr->integration_time_us =
		fix_point_div_64(0, (u64)(attr->integration_time * 1000000) * fps_den,
				 (u32)(fps_num * sensor_info.total_height));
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
	attr->line_us = fps_den * 1000000 / fps_num / sensor_info.total_height;
	attr->manual = ae->integration_time_manual;
	return 0;
}

int tisp_g_ae_hist(int dev, struct tisp_ae_statis *hist)
{
	tisp_ae_get_hist_custome(hist);
	return 0;
}

int tisp_s_ae_hist(int dev, struct tisp_ae_statis hist)
{
	tisp_ae_set_hist_custome(dev, hist);
	return 0;
}

int tisp_s_ae_at_list(int dev, struct tisp_ae_at_list list)
{
	tisp_ae_s_at_list(dev, list);
	return 0;
}

int tisp_g_ae_at_list(int dev, struct tisp_ae_at_list *list)
{
	tisp_ae_g_at_list(dev, list);
	return 0;
}

int tisp_s_ae_attr(int dev, struct tisp_ae_attr attr)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls;

	ctrls.integration_time = attr.integration_time;
	ctrls.integration_time_manual = attr.manual;
	tisp_ae_manual_set(dev, ctrls);
	return 0;
}

int tisp_g_ae_attr(int dev, struct tisp_ae_attr *attr)
{
	struct tisp_ae_ctrls ctrls;

	tisp_ae_manual_get(dev, &ctrls);
	attr->integration_time = ctrls.integration_time;
	attr->manual = ctrls.integration_time_manual;
	return 0;
}

/* min: integration time, then gain */
int tisp_g_ae_min(int dev, u32 *min)
{
	u32 value[2];

	if (tisp_ae_g_min(dev, value))
		return -1;
	min[0] = value[0];
	min[1] = value[1];
	return 0;
}

int tisp_s_ae_min(int dev, struct tisp_ae_min min)
{
	return tisp_ae_s_min(dev, min) < 0 ? -1 : 0;
}

int tisp_s_ae_it_max(int dev, u32 lines)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls;

	ctrls.max_integration_time = lines;
	tisp_ae_min_max_set(dev, ctrls);
	return 0;
}

int tisp_g_ae_it_max(int dev, u32 *lines)
{
	*lines = tisp_ae_ctrls.max_integration_time;
	return 0;
}

int tisp_set_ae_freeze(int dev, int freeze)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls;

	if (freeze != 0 && freeze != 1) {
		ISP_ERROR("ae freeze mode error!!! mode is %d\n", freeze);
		return -1;
	}
	ctrls.manual = freeze;
	ctrls.freeze = freeze;
	tisp_ae_manual_set(dev, ctrls);
	return 0;
}

int tisp_set_ae_attr(int dev, struct tisp_ae_ctrls *ctrls)
{
	return tisp_ae_manual_set(dev, *ctrls);
}

int tisp_get_ae_attr(int dev, struct tisp_ae_ctrls *ctrls)
{
	return tisp_ae_manual_get(dev, ctrls);
}

int tisp_get_ae_state(int dev, void *state)
{
	return tisp_ae_state_get(dev, state);
}

int tisp_g_ae_zone(int dev, void *zone)
{
	tisp_ae_get_y_zone(dev, zone);
	return 0;
}

int tisp_get_antiflicker_step(int dev, u32 *step, u32 *num)
{
	return tisp_ae_get_antiflicker_step(dev, step, num);
}

void tisp_s_max_again(int dev, u32 gain)
{
	tiziano_ae_s_max_again(dev, gain);
}

void tisp_s_max_isp_dgain(int dev, u32 gain)
{
	tiziano_ae_s_max_isp_dgain(dev, gain);
}

void tisp_s_ev_start(int dev, u32 ev)
{
	tiziano_ae_s_ev_start(dev, ev);
}

/*
 * The program's AE is closed; tisp_ae_algo_init(0) after this turns ours on
 * again.  The original freed ours' state here, and the next frame wrote through
 * its NULL pointer: tisp_deinit() does that.
 */
void tisp_ae_algo_deinit(int dev)
{
}

/* ----------------------------------- AWB -------------------------------- */

int tisp_g_wb_attr(int dev, struct tisp_wb_attr *attr)
{
	tisp_g_wb_mode(attr);
	return 0;
}

int tisp_s_wb_attr(int dev, struct tisp_wb_attr attr)
{
	tisp_s_wb_mode(attr);
	return 0;
}

int tisp_g_wb_zone(int dev, void *zone)
{
	tisp_awb_get_zone(dev, zone);
	return 0;
}

int tisp_g_wb_ct(int dev, u32 *ct)
{
	tisp_awb_get_ct(dev, ct);
	return 0;
}

int tisp_s_wb_ct(int dev, u32 *ct)
{
	tisp_awb_set_ct(dev, ct);
	return 0;
}

int tisp_s_awb_cluster(int dev, struct tisp_awb_cluster cluster)
{
	tisp_awb_set_cluster_awb_params(dev, cluster);
	return 0;
}

int tisp_g_awb_cluster(int dev, struct tisp_awb_cluster *cluster)
{
	tisp_awb_get_cluster_awb_params(dev, cluster);
	return 0;
}

int tisp_s_awb_ct_trend(int dev, struct tisp_awb_ct_trend trend)
{
	tisp_awb_set_ct_trend(dev, trend);
	return 0;
}

int tisp_g_awb_ct_trend(int dev, struct tisp_awb_ct_trend *trend)
{
	tisp_awb_get_ct_trend(dev, trend);
	return 0;
}

void tisp_s_wb_frz(int dev, u8 freeze)
{
	tisp_awb_set_frz(dev, freeze);
}

void tisp_g_wb_frz(int dev, u8 *freeze)
{
	tisp_awb_get_frz(dev, freeze);
}

void tisp_s_awb_start(int dev, u32 rgain, u32 bgain)
{
	tiziano_s_awb_start(dev, rgain, bgain);
}

int tisp_g_awb_start(int dev, u32 *gain)
{
	return tiziano_g_awb_start(dev, gain);
}

int tisp_s_awb_algo(int dev, int algo)
{
	tiziano_s_wb_algo(dev, algo);
	return 0;
}

void tisp_awb_algo_deinit(int dev)
{
	tisp_awb_deinit();
}

/* ------------------------------------ AF -------------------------------- */

int tisp_s_af_weight(int dev, const u32 *weight)
{
	int size = TISP_ZONE_NUM * sizeof(*weight);

	if (tparams_set_all(tparams.cur.af_weight, weight, size))
		return -1;
	tisp_api_af_weight_set(dev, weight);
	return 0;
}

int tisp_g_af_weight(int dev, u32 *weight)
{
	int size = 0;

	tisp_api_af_weight_get(dev, weight, &size);
	if (size != TISP_ZONE_NUM * sizeof(*weight)) {
		ISP_ERROR("%s,%d:::Get af_weight failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_g_af_zone(int dev, void *zone)
{
	tisp_af_get_zone(dev, zone);
	return 0;
}

int tisp_g_af_metric(int dev, u32 *fv)
{
	tisp_af_get_metric(dev, fv);
	return 0;
}

int tisp_g_af_attr(int dev, struct tisp_af_attr *attr)
{
	tisp_af_get_attr(dev, attr);
	return 0;
}

int tisp_s_af_attr(int dev, struct tisp_af_attr attr)
{
	tisp_af_set_attr(dev, attr);
	return 0;
}

/* ----------------------------- output channels -------------------------- */

/* from a check of the front crop until what was checked is set: channels may start meanwhile */
DEFINE_MUTEX(tisp_fcrop_mlock);

/* is a front crop a part of the sensor's picture? */
bool tisp_fcrop_is_inside(u32 left, u32 top, u32 width, u32 height)
{
	u32 w = tisp_par_info.sensor[0].width;
	u32 h = tisp_par_info.sensor[0].height;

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
	u32 clk, clocks, need;

	if (!fcrop_width || !fcrop_height) {
		ISP_ERROR("fcrop %ux%u is empty\n", fcrop_width, fcrop_height);
		return false;
	}
	if (height <= fcrop_height * 2 || !line_rate.lines)
		return true;
	clk = ispcore_clk_rate();
	clocks = clk / line_rate.lines;
	/* no size is larger than 15 bits: the product fits */
	need = min_t(u32, height, 0x7fff) * (min_t(u32, width, 0x7fff) + MSCA_LINE_END) / fcrop_height;
	if (!clocks || need < clocks)
		return true;
	ISP_ERROR("fcrop %ux%u, ch%d %ux%u: needs %u of %u clocks/line: %u Hz, %u lines/s (%u/%u fps x %u)\n",
		  fcrop_width, fcrop_height, channel, width, height, need, clocks, clk, line_rate.lines,
		  line_rate.fps >> 16, line_rate.fps & 0xffff, line_rate.total_height);
	return false;
}

/* since its size was set, the crop may have changed; without a crop nothing is checked */
bool tisp_channel_may_start(int channel)
{
	const struct tisp_msca_channel *m = &msca[channel];

	if (!m->fcrop_width || !m->fcrop_height ||
	    (m->fcrop_width == tisp_par_info.sensor[0].width &&
	     m->fcrop_height == tisp_par_info.sensor[0].height))
		return true;
	return tisp_fcrop_fits(channel, m->fcrop_width, m->fcrop_height, m->width, m->height);
}

static int tisp_autozoom_set(int dev, const struct tisp_autozoom *zoom)
{
	struct tisp_autozoom *own = tisp_tattr;
	struct tisp_msca_channel *m;
	int ch;

	/* was not checked */
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		if (zoom->crop_enable[ch] != 1)
			continue;
		if (!tisp_fcrop_is_inside(zoom->crop_x[ch], zoom->crop_y[ch],
					  zoom->crop_width[ch], zoom->crop_height[ch]))
			return -EINVAL;
		/* the size of the channel stays: the zoom takes another part of the picture */
		if (mscaler.ch[ch].enable &&
		    !tisp_fcrop_fits(ch, zoom->crop_width[ch], zoom->crop_height[ch],
				     msca[ch].width, msca[ch].height))
			return -EINVAL;
	}

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		m = &msca[ch];
		if (zoom->crop_enable[ch] == 1) {
			m->fcrop_x = zoom->crop_x[ch];
			m->fcrop_y = zoom->crop_y[ch];
			m->fcrop_width = zoom->crop_width[ch];
			m->fcrop_height = zoom->crop_height[ch];
			if (own) {	/* was not checked */
				own->scaler_enable[ch] = zoom->scaler_enable[ch];
				own->scaler_width[ch] = zoom->scaler_width[ch];
				own->scaler_height[ch] = zoom->scaler_height[ch];
				own->crop_enable[ch] = zoom->crop_enable[ch];
				own->crop_x[ch] = zoom->crop_x[ch];
				own->crop_y[ch] = zoom->crop_y[ch];
				own->crop_width[ch] = zoom->crop_width[ch];
				own->crop_height[ch] = zoom->crop_height[ch];
			}
		} else {
			m->fcrop_x = 0;
			m->fcrop_y = 0;
			m->fcrop_width = mscaler.width[ch];
			m->fcrop_height = mscaler.height[ch];
		}
		tisp_msca_crop_api(dev, ch, m);
	}

	return 0;
}

int tisp_s_autozoom_control(int dev, const struct tisp_autozoom *zoom)
{
	int ret;

	private_mutex_lock(&tisp_fcrop_mlock);
	ret = tisp_autozoom_set(dev, zoom);
	private_mutex_unlock(&tisp_fcrop_mlock);
	return ret;
}

int tisp_g_autozoom_control(int dev, struct tisp_autozoom *zoom)
{
	if (tisp_tattr)		/* was not checked */
		*zoom = *tisp_tattr;
	else
		memset(zoom, 0, sizeof(*zoom));

	return 0;
}

/* the scaler makes its coefficients itself */
void tisp_s_scaler_level_control(int dev, int channel, int method, int level)
{
}

int tisp_set_scaler_level_control(int dev)
{
	return 0;
}

static int tisp_fcrop_set(int dev, struct tisp_fcrop crop)
{
	int ch;

	/* was not checked */
	if (crop.enable && !tisp_fcrop_is_inside(crop.left, crop.top, crop.width, crop.height))
		return -EINVAL;
	for (ch = 0; crop.enable && ch < TISP_CHANNEL_NUM; ch++)
		if (mscaler.ch[ch].enable &&
		    !tisp_fcrop_fits(ch, crop.width, crop.height, msca[ch].width, msca[ch].height))
			return -EINVAL;
	tisp_msca_api_set_fcrop(dev, crop.enable, crop.top, crop.left, crop.width, crop.height);
	return 0;
}

int tisp_s_fcrop_control(int dev, struct tisp_fcrop crop)
{
	int ret;

	private_mutex_lock(&tisp_fcrop_mlock);
	ret = tisp_fcrop_set(dev, crop);
	private_mutex_unlock(&tisp_fcrop_mlock);
	return ret;
}

void tisp_g_fcrop_control(int dev, struct tisp_fcrop *crop)
{
	tisp_msca_api_get_fcrop(dev, crop);
}

/* per channel */
#define ISP_FRAME_MASK_LEN(ch)	(0xd120 + (ch) * 0x100)
#define ISP_FRAME_MASK(ch)	(0xd124 + (ch) * 0x100)

/* Bit n of fmark: frame n of lsize + 1 is put out. */
int tisp_set_frame_drop(int dev, int channel, const struct tisp_frame_drop *drop)
{
	if (!drop->enable) {
		system_reg_write(ISP_FRAME_MASK_LEN(channel), 0);
		system_reg_write(ISP_FRAME_MASK(channel), 1);
		return 0;
	}
	if (drop->lsize > 31) {
		ISP_WARNING("FPS over 31 in the numerator or denominator!!! Setup failed!!!\n");
		return -1;
	}
	system_reg_write(ISP_FRAME_MASK_LEN(channel), drop->lsize);
	system_reg_write(ISP_FRAME_MASK(channel), drop->fmark);

	return 0;
}

int tisp_get_frame_drop(int dev, int channel, struct tisp_frame_drop *drop)
{
	drop->lsize = system_reg_read(ISP_FRAME_MASK_LEN(channel));
	drop->fmark = system_reg_read(ISP_FRAME_MASK(channel));
	drop->enable = 1;

	return 0;
}

/* ------------------------------- overlays ------------------------------- */

/* the masks are set one by one, with tisp_s_mscaler_mask_block_attr() */
void tisp_mscaler_mask_change(int change)
{
}

int tisp_mscaler_mask_setreg(void)
{
	return 0;
}

int tisp_s_mscaler_mask_attr(int dev, void *attr)
{
	return 0;
}

int tisp_g_mscaler_mask_attr(int dev, void *attr)
{
	return 0;
}

void tisp_s_mscaler_hvflip_mask(int dev, u8 mode)
{
}

void tisp_deinit_free(void)
{
}

/* The hardware gets the changes at the end of a frame, from tisp_msca_Shd_ctrl(). */
int tisp_s_mscaler_mask_block_attr(int dev, const struct tisp_mask_block *mask)
{
	struct tisp_msca_mask *m;

	if (mask->channel >= TISP_CHANNEL_NUM || mask->index >= MSCA_MASK_NUM)
		return -EINVAL;		/* was not checked */

	m = &mscaler.omi.mask[mask->channel][mask->index];
	if (mask->enable == 1) {
		m->enable = 1;
		m->top = mask->top;
		m->left = mask->left;
		m->width = mask->width;
		m->height = mask->height;
		m->colour = mask->colour[0] << 16 | mask->colour[1] << 8 | mask->colour[2];
	} else {
		m->enable = 0;
	}
	mscaler.omi.mask_changed |= 1 << (mask->channel * MSCA_MASK_NUM + mask->index);

	return 0;
}

/* the mask of mask->channel and mask->index; doesn't tell that it is enabled */
int tisp_g_mscaler_mask_block_attr(int dev, struct tisp_mask_block *mask)
{
	const struct tisp_msca_mask *m;

	if (mask->channel >= TISP_CHANNEL_NUM || mask->index >= MSCA_MASK_NUM)
		return -EINVAL;		/* was not checked */

	m = &mscaler.omi.mask[mask->channel][mask->index];
	mask->enable = 0;
	if (m->enable == 1) {
		mask->top = m->top;
		mask->left = m->left;
		mask->width = m->width;
		mask->height = m->height;
		mask->colour[0] = m->colour >> 16;
		mask->colour[1] = m->colour >> 8;
		mask->colour[2] = m->colour;
	} else {
		mask->top = 0;
		mask->left = 0;
		mask->width = 0;
		mask->height = 0;
		memset(mask->colour, 0, sizeof(mask->colour));
	}

	return 0;
}

/* another format turns all pictures off */
int tisp_s_osd_attr(int dev, const struct tisp_osd_attr *attr)
{
	struct tisp_msca_omi *omi = &mscaler.omi;
	int i;

	if (omi->osd_format != attr->format) {
		for (i = 0; i < MSCA_OSD_NUM; i++)
			omi->osd[i].enable = 0;
		omi->osd_changed = 0xff;
	}
	omi->osd_format = attr->format;
	omi->osd_order = attr->order;
	omi->osd_pixel_alpha_disable = attr->pixel_alpha_disable;

	return 0;
}

int tisp_g_osd_attr(int dev, struct tisp_osd_attr *attr)
{
	attr->format = mscaler.omi.osd_format;
	attr->order = mscaler.omi.osd_order;
	attr->pixel_alpha_disable = mscaler.omi.osd_pixel_alpha_disable;

	return 0;
}

int tisp_s_osd_block_attr(int dev, const struct tisp_osd_block *block)
{
	u16 width = msca[0].crop_width;
	u16 height = msca[0].crop_height;
	struct tisp_msca_osd *osd;

	if (block->index >= MSCA_OSD_NUM)
		return -EINVAL;		/* was not checked */
	if (block->enable == 1 && block->width < 2)
		return -EINVAL;		/* nothing is left of it, see below */

	osd = &mscaler.omi.osd[block->index];
	if (block->enable == 1) {
		/* the last picture's size, not the new one's */
		if (osd->width > width || osd->height > height) {
			ISP_WARNING("ISP: The width or height of the image (block:%d) exceeds the original image!\n",
				    block->index);
			return 0;
		}
		if (block->left + block->width > width || block->top + block->height > height) {
			ISP_WARNING("----->> left:%d, top:%d, width:%d, height:%d, crop_w:%d. crop_h:%d <<-----\n",
				    block->left, block->top, block->width, block->height,
				    width, height);
			ISP_ERROR("The image overflows the OSD boundary !!!");
			return -1;
		}
		osd->enable = 1;
		osd->left = block->left;
		osd->top = block->top;
		/*
		 * An odd width stops the ISP: the last column is left out. The
		 * stride stays, so the picture is read as before.
		 */
		osd->width = block->width & ~1;
		osd->height = block->height;
		osd->paddr = block->paddr;
		osd->stride = block->stride;
	} else {
		osd->enable = 0;
		osd->left = 0;
		osd->top = 0;
		osd->width = 0;
		osd->height = 0;
		osd->paddr = 0;
		osd->stride = 0;
	}
	mscaler.omi.osd_changed |= 1 << block->index;

	return 0;
}

/* always gives picture 0: the index is cleared before it is used */
int tisp_g_osd_block_attr(int dev, struct tisp_osd_block *block)
{
	const struct tisp_msca_osd *osd = &mscaler.omi.osd[0];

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

int tisp_s_draw_block_attr(int dev, const struct tisp_draw_block *draw)
{
	struct tisp_msca_line *l;

	if (draw->index >= MSCA_LINE_NUM)
		return -EINVAL;		/* was not checked */

	l = &mscaler.omi.line[draw->index];
	l->type = draw->type;
	if (draw->type <= TISP_DRAW_LINE) {
		l->enable = draw->enable;
		l->x0 = draw->left;
		l->y0 = draw->top;
		l->x1 = draw->width;
		l->y1 = draw->height;
		l->colour = draw->colour[0] << 16 | draw->colour[1] << 8 | draw->colour[2];
		l->alpha = draw->alpha;
		l->width = draw->line_width;
		if (draw->type == TISP_DRAW_CORNERS)
			l->corner = draw->corner;
	}
	mscaler.omi.line_changed |= 1 << draw->index;

	return 0;
}

/* colour[1] gets the last byte of the colour, colour[2] none */
int tisp_g_draw_block_attr(int dev, struct tisp_draw_block *draw)
{
	const struct tisp_msca_line *l;

	if (draw->index >= MSCA_LINE_NUM)
		return -EINVAL;		/* was not checked */

	l = &mscaler.omi.line[draw->index];
	draw->type = l->type;
	if (draw->type > TISP_DRAW_LINE)
		return 0;

	draw->enable = l->enable;
	draw->left = l->x0;
	draw->top = l->y0;
	draw->width = l->x1;
	draw->height = l->y1;
	draw->alpha = l->alpha;
	draw->line_width = l->width;
	if (draw->type == TISP_DRAW_CORNERS)
		draw->corner = l->corner;
	draw->colour[0] = l->colour >> 16;
	draw->colour[1] = l->colour;

	return 0;
}

int tisp_msca_state(void)
{
	return 0;
}
