/*
 * The settings of the T21 ISP firmware: what the tuning interface of the ISP
 * core driver, and the driver itself, can change and ask for.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>

#include "include/tx-isp-debug.h"
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

int day_night;
int flicker_hz = 50;

/* Change an array in the parameters in use, and in the day's and the night's. */
static void tparams_set_all(u32 *cur, const void *data, u32 size)
{
	size_t offset = (void *)cur - (void *)&tparams.cur;

	memcpy(cur, data, size);
	memcpy((void *)&tparams_day.cur + offset, data, size);
	memcpy((void *)&tparams_night.cur + offset, data, size);
}

/* ------------------------------ day and night --------------------------- */

int tisp_day_or_night_s_ctrl(int mode)
{
	if (mode == 0) {
		memcpy(&tparams, &tparams_day, sizeof(tparams));
		day_night = 0;
	} else if (mode == 1) {
		memcpy(&tparams, &tparams_night, sizeof(tparams));
		day_night = 1;
	} else {
		ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
	}
	system_reg_write(ISP_TOP_BYPASS, tisp_top_bypass(system_reg_read(ISP_TOP_BYPASS)));

	tiziano_dpc_dn_params_refresh();
	tiziano_gib_dn_params_refresh();
	tiziano_lsc_dn_params_refresh();
	tiziano_ae_dn_params_refresh();
	tiziano_awb_dn_params_refresh();
	tiziano_adr_dn_params_refresh();
	tiziano_dmsc_dn_params_refresh();
	tiziano_gamma_dn_params_refresh();
	tiziano_ccm_dn_params_refresh();
	tiziano_defog_dn_params_refresh();
	tiziano_clm_dn_params_refresh();
	tiziano_sharpen_dn_params_refresh();
	tiziano_mdns_dn_params_refresh();
	tiziano_sdns_dn_params_refresh();
	tiziano_af_dn_params_refresh();
	return 0;
}

int tisp_day_or_night_g_ctrl(void)
{
	return day_night == 0 || day_night == 1 ? day_night : -1;
}

/* ------------------------------- the picture ---------------------------- */

void tisp_mirror_enable(int enable)
{
	u32 value = system_reg_read(ISP_MSCA_DMAOUT_ARB);

	system_reg_write(ISP_MSCA_DMAOUT_ARB, enable ? value | MSCA_MIRROR : value & ~MSCA_MIRROR);
}

void tisp_flip_enable(int enable)
{
	u32 value = system_reg_read(ISP_MSCA_DMAOUT_ARB);

	system_reg_write(ISP_MSCA_DMAOUT_ARB, enable ? value | MSCA_FLIP : value & ~MSCA_FLIP);
}

/* fps: numerator << 16 | denominator */
int tisp_set_fps(int fps)
{
	int ret = !sensor_ctrl.fps_control ? -1 :	/* before the first tisp_init(): was not checked */
		sensor_ctrl.fps_control((fps >> 16) / (fps & 0xffff) & 0xff, &sensor_ctrl);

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
	tisp_ae_ctrls.max_integration_time = sensor_ctrl.max_integration_time;
	if (flicker_hz)
		tiziano_deflicker_expt_tune(flicker_hz, sensor_info.fps,
					    sensor_info.total_height, sensor_info.total_width);
	return 0;
}

/*
 * Brightness, contrast, saturation and sharpness are 128 for the tuned
 * picture. The last two scale parameters that custom_eff has a copy of.
 */
#define EFF_UNITY	128

void tisp_set_brightness(u8 value)
{
	tiziano_ae_compensation_set(value);
	custom_eff.brightness = value;
}

/* scale by value / 128, within 0 to limit */
static void custom_eff_scale(s32 *v, int n, u8 value, s32 limit)
{
	int i;

	for (i = 0; i < n; i++)
		v[i] = clamp(value * v[i] / EFF_UNITY, 0, limit);
}

#define SP_ARRAYS	4
#define SP_POINTS	9
#define SP_STREN_MAX	255

/* the strengths of the demosaicing's sharpening, in the order of custom_eff.dmsc */
static void tparams_set_sharpness(struct tisp_tparams *t, s32 stren[SP_ARRAYS][SP_POINTS])
{
	memcpy(t->cur.dmsc_sp_d_w_stren_array, stren[0], sizeof(stren[0]));
	memcpy(t->cur.dmsc_sp_d_b_stren_array, stren[1], sizeof(stren[1]));
	memcpy(t->cur.dmsc_sp_ud_w_stren_array, stren[2], sizeof(stren[2]));
	memcpy(t->cur.dmsc_sp_ud_b_stren_array, stren[3], sizeof(stren[3]));
}

void tisp_set_sharpness(u8 value)
{
	static const u8 id[SP_ARRAYS] = {
		TISP_ID_dmsc_sp_d_w_stren_array, TISP_ID_dmsc_sp_d_b_stren_array,
		TISP_ID_dmsc_sp_ud_w_stren_array, TISP_ID_dmsc_sp_ud_b_stren_array,
	};
	s32 stren[2][SP_ARRAYS][SP_POINTS];	/* day, night */
	int size = sizeof(stren[0][0]);
	u32 night = ACCESS_ONCE(day_night);	/* may change meanwhile */
	int i;

	memcpy(stren, custom_eff.dmsc, sizeof(stren));
	custom_eff_scale(&stren[0][0][0], sizeof(stren) / sizeof(s32), value, SP_STREN_MAX);

	if (night <= 1) {
		for (i = 0; i < SP_ARRAYS; i++)
			tisp_dmsc_param_array_set(id[i], stren[night][i], &size);
		tparams_set_sharpness(&tparams, stren[night]);
	} else {
		ISP_ERROR("%s:%d::Can't support this day or night mode!!!\n", __func__, __LINE__);
	}
	tparams_set_sharpness(&tparams_day, stren[0]);
	tparams_set_sharpness(&tparams_night, stren[1]);
	custom_eff.sharpness = value;
}

void tisp_set_saturation(u8 value)
{
	s32 sat[ARRAY_SIZE(custom_eff.ccm_sat_list)];
	int size = sizeof(sat);

	memcpy(sat, custom_eff.ccm_sat_list, sizeof(sat));
	custom_eff_scale(sat, ARRAY_SIZE(sat), value, INT_MAX);
	if (day_night == 0) {
		tisp_ccm_param_array_set(TISP_ID_ccm_sat_list, sat, &size);
		memcpy(tparams.cur.ccm_sat_list, sat, sizeof(sat));
		memcpy(tparams_day.cur.ccm_sat_list, sat, sizeof(sat));
		custom_eff.saturation = value;
	} else if (day_night == 1) {
		custom_eff.saturation = 0;	/* the night has no colours */
	}
}

/* More contrast darkens the colour converter's input, less brightens its output. */
void tisp_set_contrast(u8 value)
{
	u32 reg;

	if (value >= EFF_UNITY) {
		reg = system_reg_read(ISP_CSC_OUT_OFFSET);
		system_reg_write(ISP_CSC_OUT_OFFSET, reg & ~0xff);
		reg = system_reg_read(ISP_CSC_IN_OFFSET) & 0xff000000;
		system_reg_write(ISP_CSC_IN_OFFSET, reg + (value - EFF_UNITY) * 0x010101);
	} else {
		reg = system_reg_read(ISP_CSC_IN_OFFSET);
		system_reg_write(ISP_CSC_IN_OFFSET, reg & 0xff000000);
		reg = system_reg_read(ISP_CSC_OUT_OFFSET) & ~0xff;
		system_reg_write(ISP_CSC_OUT_OFFSET, (EFF_UNITY - value) * 80 / EFF_UNITY + 16 + reg);
	}
	custom_eff.contrast = value;
}

int tisp_get_brightness(void)
{
	return custom_eff.brightness;
}

int tisp_get_sharpness(void)
{
	return custom_eff.sharpness;
}

int tisp_get_saturation(void)
{
	return custom_eff.saturation;
}

int tisp_get_contrast(void)
{
	return custom_eff.contrast;
}

/* The gamma curve is the same for day and night. */
int tisp_s_Gamma(const u32 *lut)
{
	int size = sizeof(tparams.cur.gamma_rgb_lut_saddr);

	tparams_set_all(tparams.cur.gamma_rgb_lut_saddr, lut, size);
	tisp_gamma_param_array_set(TISP_ID_gamma_rgb_lut_saddr, (void *)lut, &size);
	return 0;
}

int tisp_g_Gamma(u32 *lut)
{
	int size = 0;

	tisp_gamma_param_array_get(TISP_ID_gamma_rgb_lut_saddr, lut, &size);
	if (size != sizeof(tparams.cur.gamma_rgb_lut_saddr)) {
		ISP_ERROR("%s,%d:::Get Gamma failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

/*
 * Scale the thresholds of the temporal noise reduction by ratio / 128. Above
 * 128 they move towards max instead; min is what stays of them for 0.
 */
int tisp_s_3dns_ratio(u32 ratio)
{
	static const struct {
		u16 id;
		u16 offset;	/* in struct tisp_mdns_ratio */
		u8 min;
		u8 max;
	} desc[] = {
#define D(field, min, max) { TISP_ID_mdsn_##field##_array, offsetof(struct tisp_mdns_ratio, field), min, max }
		D(y_sad_thres, 0, 64),
		D(y_sta_thres, 0, 64),
		D(y_pbt_thres, 0, 64),
		D(y_ref_wei_max, 10, 250),
		D(y_ref_wei_min, 0, 200),
#undef D
	};
	struct tisp_mdns_ratio set[2];		/* day, night */
	int size = sizeof(set[0].y_sad_thres);
	const struct tisp_mdns_ratio *now = &set[day_night != 0];
	struct tisp_tparams *t;
	u32 *v;
	int i, j;

	memcpy(set, mdns_ratio, sizeof(set));
	for (i = 0; i < 2 * ARRAY_SIZE(desc); i++) {
		int k = i % ARRAY_SIZE(desc);

		v = (void *)&set[i / ARRAY_SIZE(desc)] + desc[k].offset;
		for (j = 0; j < ARRAY_SIZE(set[0].y_sad_thres); j++) {
			if (ratio <= EFF_UNITY)
				v[j] = ((v[j] - desc[k].min) * ratio >> 7) + desc[k].min;
			else
				v[j] += (desc[k].max - v[j]) * (ratio - EFF_UNITY) >> 7;
		}
	}
	for (i = 0; i < ARRAY_SIZE(desc); i++)
		tisp_mdns_param_array_set(desc[i].id, (void *)now + desc[i].offset, &size);

	/* the set in use is not changed, only what day and night are switched to */
	for (i = 0; i < 2; i++) {
		t = i ? &tparams_night : &tparams_day;
		memcpy(t->cur.mdsn_y_sad_thres_array, set[i].y_sad_thres, size);
		memcpy(t->cur.mdsn_y_sta_thres_array, set[i].y_sta_thres, size);
		memcpy(t->cur.mdsn_y_pbt_thres_array, set[i].y_pbt_thres, size);
		memcpy(t->cur.mdsn_y_ref_wei_max_array, set[i].y_ref_wei_max, size);
		memcpy(t->cur.mdsn_y_ref_wei_min_array, set[i].y_ref_wei_min, size);
	}
	return 0;
}

int tisp_s_drc_strength(u32 strength)
{
	tisp_s_adr_str_internal(strength);
	return 0;
}

int tisp_g_drc_strength(u32 *strength)
{
	tisp_g_adr_str_internal(strength);
	return 0;
}

/* --------------------------------- modules ------------------------------ */

int tisp_top_sel(void)
{
	system_reg_write(ISP_TOP_BYPASS, system_reg_read(ISP_TOP_BYPASS) | 0x80000000);
	return 0;
}

u32 tisp_top_read(void)
{
	return system_reg_read(ISP_TOP_BYPASS);
}

void tisp_s_module_control(u32 control)
{
	system_reg_write(ISP_TOP_BYPASS, (control & 0xffff) | 0x80000000);
}

void tisp_g_module_control(u32 *control)
{
	*control = system_reg_read(ISP_TOP_BYPASS) & 0xffff;
}

int tisp_g_ncuinfo(struct tisp_ncu_info *info)
{
	if (!info) {
		ISP_ERROR("The ncu info addr is NULL!!!\n");
		return -1;
	}
	info->width = system_reg_read(ISP_FRAME_SIZE) >> 16;
	info->height = system_reg_read(ISP_FRAME_SIZE) & 0xffff;
	info->stride = system_reg_read(0x1b78) & 0xffff;
	info->y_addr = system_reg_read(0x1b34);
	info->uv_addr = system_reg_read(0x1b38);
	return 0;
}

/* ----------------------------------- AE --------------------------------- */

/* hz: 50 or 60; 0 turns the flicker avoidance off */
int tisp_s_antiflick(int hz)
{
	struct tisp_tuning *cur = &tparams.cur;
	u32 para[ARRAY_SIZE(cur->ae_deflicker_para)];
	u32 flicker[ARRAY_SIZE(cur->ae_flicker_t)];
	int para_size = sizeof(para);
	int flicker_size = sizeof(flicker);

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
	tisp_ae_param_array_set(TISP_ID_ae_deflicker_para, para, &para_size);
	tparams_set_all(cur->ae_flicker_t, flicker, sizeof(flicker));
	tisp_ae_param_array_set(TISP_ID_ae_flicker_t, flicker, &flicker_size);
	return 0;
}

/* elements of ae_scene_pare */
#define SCENE_ENABLE	0
#define SCENE_HIGHLIGHT	6	/* strength + 1 */

int tisp_s_Hilightdepress(u32 strength)
{
	u32 scene[ARRAY_SIZE(tparams.cur.ae_scene_pare)];
	int size = sizeof(scene);

	memcpy(scene, tparams.cur.ae_scene_pare, sizeof(scene));
	scene[SCENE_ENABLE] = 1;
	scene[SCENE_HIGHLIGHT] = strength + 1;
	memcpy(tparams.cur.ae_scene_pare, scene, sizeof(scene));
	tisp_ae_param_array_set(TISP_ID_ae_scene_pare, scene, &size);
	return 0;
}

int tisp_g_Hilightdepress(u32 *strength)
{
	u32 scene[ARRAY_SIZE(tparams.cur.ae_scene_pare)];
	int size = 0;

	tisp_ae_param_array_get(TISP_ID_ae_scene_pare, scene, &size);
	if (size != sizeof(scene)) {
		ISP_ERROR("%s,%d:::Get Hilight depress failed!!!\n", __func__, __LINE__);
		return -1;
	}
	*strength = scene[SCENE_ENABLE] ? scene[SCENE_HIGHLIGHT] - 1 : 0;
	return 0;
}

#define ZONE_WEIGHT_MAX	8

/* The weights of the zones apply until day or night are chosen again. */
int tisp_s_aeroi_weight(const u32 *weight)
{
	u32 roui[TISP_ZONE_NUM];	/* the region of no interest */
	int size = sizeof(roui);
	int i;

	for (i = 0; i < TISP_ZONE_NUM; i++)
		roui[i] = ZONE_WEIGHT_MAX - weight[i];
	memcpy(tparams.cur.ae_scene_roi_weight, weight, sizeof(roui));
	memcpy(tparams.cur.ae_scene_roui_weight, roui, sizeof(roui));
	tisp_ae_param_array_set(TISP_ID_ae_scene_roi_weight, (void *)weight, &size);
	tisp_ae_param_array_set(TISP_ID_ae_scene_roui_weight, roui, &size);
	return 0;
}

int tisp_g_aeroi_weight(u32 *weight)
{
	int size = 0;

	tisp_ae_param_array_get(TISP_ID_ae_scene_roi_weight, weight, &size);
	if (size != TISP_ZONE_NUM * sizeof(*weight)) {
		ISP_ERROR("%s,%d:::Get ae_roi failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_s_aezone_weight(const u32 *weight)
{
	int size = TISP_ZONE_NUM * sizeof(*weight);

	memcpy(tparams.cur.ae_zone_weight, weight, size);
	tisp_ae_param_array_set(TISP_ID_ae_zone_weight, (void *)weight, &size);
	return 0;
}

int tisp_g_aezone_weight(u32 *weight)
{
	int size = 0;

	tisp_ae_param_array_get(TISP_ID_ae_zone_weight, weight, &size);
	if (size != TISP_ZONE_NUM * sizeof(*weight)) {
		ISP_ERROR("%s,%d:::Get ae_zone_weight failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_g_ev_attr(void *data)
{
	struct tisp_ev_attr *attr = data;
	struct tisp_ae_ctrls *ae = &tisp_ae_ctrls;
	u32 fps_num = sensor_info.fps >> 16;
	u32 fps_den = sensor_info.fps & 0xffff;

	attr->integration_time = ae->integration_time;
	attr->ev = ae->ev >> 10;
	attr->ev_log2 = tisp_log2_fixed_to_fixed(ae->ev, 10, 16);
	attr->integration_time_us =
		attr->integration_time * 1000000 * fps_den / fps_num / sensor_info.total_height;
	attr->again_log2 = tisp_log2_fixed_to_fixed(ae->again, 10, 5);
	attr->isp_dgain_log2 = tisp_log2_fixed_to_fixed(ae->isp_dgain, 10, 5);
	attr->tgain_db = ae->tgain_db >> 16;
	attr->total_gain = fix_point_mult2_32(10, ae->again, ae->isp_dgain) >> 2;
	attr->max_again_log2 = tisp_log2_fixed_to_fixed(ae->max_again + 4, 10, 5);
	attr->max_isp_dgain_log2 = tisp_log2_fixed_to_fixed(ae->max_isp_dgain + 4, 10, 5);
	attr->dgain_log2 = tisp_log2_fixed_to_fixed(ae->dgain, 10, 5);
	attr->max_dgain_log2 = tisp_log2_fixed_to_fixed(ae->max_dgain, 10, 5);
	return 0;
}

int tisp_g_ae_hist(struct tisp_ae_statis *hist)
{
	tisp_ae_get_hist_custome(hist);
	return 0;
}

int tisp_s_ae_hist(struct tisp_ae_statis hist)
{
	tisp_ae_set_hist_custome(hist);
	return 0;
}

int tisp_s_ae_attr(struct tisp_ae_attr attr)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls;	/* was not initialised */

	ctrls.integration_time = attr.integration_time;
	ctrls.integration_time_manual = attr.manual;
	tisp_ae_manual_set(ctrls);
	return 0;
}

int tisp_g_ae_attr(struct tisp_ae_attr *attr)
{
	return 0;
}

/* min: integration time, then gain */
int tisp_g_ae_min(u32 *min)
{
	u32 value[2];

	tisp_ae_g_min(value);
	min[0] = value[0];
	min[1] = value[1];
	return 0;
}

int tisp_s_ae_min(struct tisp_ae_min min)
{
	return tisp_ae_s_min(min) < 0 ? -1 : 0;
}

int tisp_g_ae_zone(void *zone)
{
	tisp_ae_get_y_zone(zone);
	return 0;
}

void tisp_g_ae_luma(u8 *luma)
{
	tisp_ae_get_luma(luma);
}

void tisp_s_max_again(u32 gain)
{
	tiziano_ae_s_max_again(gain);
}

void tisp_s_max_isp_dgain(u32 gain)
{
	tiziano_ae_s_max_isp_dgain(gain);
}

void tisp_s_ev_start(u32 ev)
{
	tiziano_ae_s_ev_start(ev);
}

/* ----------------------------------- AWB -------------------------------- */

int tisp_g_wb_attr(struct tisp_wb_attr *attr)
{
	tisp_g_wb_mode(attr);
	return 0;
}

int tisp_s_wb_attr(struct tisp_wb_attr attr)
{
	tisp_s_wb_mode(attr);
	return 0;
}

void tisp_s_wb_frz(u8 freeze)
{
	tisp_awb_set_frz(freeze);
}

void tisp_g_wb_frz(u8 *freeze)
{
	tisp_awb_get_frz(freeze);
}

/* ----------------------------------- AF --------------------------------- */

int tisp_s_af_weight(const u32 *weight)
{
	int size = TISP_ZONE_NUM * sizeof(*weight);

	memcpy(tparams.cur.af_weight, weight, size);
	tisp_af_param_array_set(TISP_ID_af_weight, (void *)weight, &size);
	return 0;
}

int tisp_g_af_weight(u32 *weight)
{
	int size = 0;

	tisp_af_param_array_get(TISP_ID_af_weight, weight, &size);
	if (size != TISP_ZONE_NUM * sizeof(*weight)) {
		ISP_ERROR("%s,%d:::Get af_weight failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_g_af_metric(u32 *fv)
{
	tisp_af_get_metric(fv);
	return 0;
}

int tisp_g_af_attr(struct tisp_af_attr *attr)
{
	tisp_af_get_attr(attr);
	return 0;
}

int tisp_s_af_attr(struct tisp_af_attr attr)
{
	tisp_af_set_attr(attr);
	return 0;
}
