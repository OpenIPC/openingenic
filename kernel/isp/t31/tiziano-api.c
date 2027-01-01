/*
 * The settings of the T31 ISP firmware: what the tuning interface of the ISP
 * core driver, and the driver itself, can change and ask for.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/string.h>

#include "include/tx-isp-debug.h"
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

int hvflip_last;	/* bit 0 mirror, bit 1 flip, as the masks have been set for */
int cust_mode;
int day_night;
int flicker_hz = 50;

/* the masks as the user sees the picture, and as they are before the flip */
static struct tisp_mask_attr *mask_attr_global_bak;
static struct tisp_mask_attr *mask_attr_global;

/* The colour register wants the bytes in another order for YVU than for YUV. */
int system_yvu_or_yuv(int yvu, unsigned int reg, unsigned int value)
{
	unsigned int y = value & 0xff;
	unsigned int u = (value >> 8) & 0xff;
	unsigned int v = (value >> 16) & 0xff;

	if (yvu)
		system_reg_write(reg, y << 16 | u << 8 | v);
	else
		system_reg_write(reg, y << 16 | v << 8 | u);
	return 0;
}

/* ---------------------------- the parameter set ------------------------- */

/* All modules take their parameters from tparams.cur again. */
static void tisp_params_refresh(const char *func)
{
	u32 bypass = tisp_top_bypass(system_reg_read(ISP_TOP_BYPASS));

	if (sensor_info.wdr_en == 1)
		bypass = (bypass & 0xa1fffff6) | 0x00880002;
	else
		bypass = (bypass & 0xb577fffd) | 0x34000009;
	ISP_INFO("%s:%d::top bypass is 0x%x\n", func, __LINE__, bypass);
	system_reg_write(ISP_TOP_BYPASS, bypass);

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
	tiziano_rdns_dn_params_refresh();
	tiziano_ydns_dn_params_refresh();
}

/* for the interrupt, at a frame end */
int tisp_day_or_night_s_ctrl(int mode)
{
	if (!tparams_day || !tparams_night)
		return -1;
	if (mode == 0) {
		memcpy(&tparams.cur, tparams_day, sizeof(tparams.cur));
		day_night = 0;
	} else if (mode == 1) {
		memcpy(&tparams.cur, tparams_night, sizeof(tparams.cur));
		day_night = 1;
	} else {
		ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
	}
	tisp_params_refresh(__func__);

	cust_mode = 0;
	tispPollValue.ready = 1;
	tispPollValue.mode = mode;
	wake_up_interruptible(&dumpQueue);
	return 0;
}

/* for programs */
int tisp_day_or_night_set(int mode)
{
	int ret;

	private_mutex_lock(&tisp_mem_lock);
	ret = tisp_day_or_night_s_ctrl(mode);
	private_mutex_unlock(&tisp_mem_lock);
	return ret;
}

int tisp_day_or_night_g_ctrl(void)
{
	switch (day_night & ~2) {
	case 0:
		return 0;
	case 1:
		return 1;
	default:
		return -1;
	}
}

int tisp_cust_mode_s_ctrl(int enable)
{
	private_mutex_lock(&tisp_mem_lock);
	if (!tparams_cust) {
		private_mutex_unlock(&tisp_mem_lock);
		return -1;
	}

	if (enable == 1) {
		memcpy(&tparams.cur, tparams_cust, sizeof(tparams.cur));
		day_night = (day_night & ~2) ? 3 : 2;
		cust_mode = 1;
	} else if (enable == 0) {
		if (day_night == 0 || day_night == 2)
			memcpy(&tparams.cur, tparams_day, sizeof(tparams.cur));
		else if (day_night == 1 || day_night == 3)
			memcpy(&tparams.cur, tparams_night, sizeof(tparams.cur));
		else
			ISP_ERROR("%s:%d:can not support this mode!!!", __func__, __LINE__);
		cust_mode = 0;
	}
	tisp_params_refresh(__func__);
	private_mutex_unlock(&tisp_mem_lock);
	return 0;
}

int tisp_cust_mode_g_ctrl(void)
{
	return tparams_cust ? cust_mode : -1;
}

/*
 * One array of the set in use and of both sets that day and night take.  They
 * are missing while the ISP is stopped: an error then, and nothing is set.
 */
static int tparams_set_all(void *cur, const void *data, int size)
{
	u32 offset = (u8 *)cur - (u8 *)&tparams.cur;
	int ret = -1;

	private_mutex_lock(&tisp_mem_lock);
	if (tparams_day && tparams_night) {
		memcpy(cur, data, size);
		memcpy((u8 *)tparams_day + offset, data, size);
		memcpy((u8 *)tparams_night + offset, data, size);
		ret = 0;
	}
	private_mutex_unlock(&tisp_mem_lock);
	return ret;
}

/* ------------------------------- the picture ---------------------------- */

static void tisp_dmaout_arb_update(unsigned int clear, unsigned int set)
{
	if (msca_dmaout_arb == 0xffffffff)
		msca_dmaout_arb = 0;
	msca_dmaout_arb = (msca_dmaout_arb & ~clear) | set;
	system_reg_write(ISP_MSCA_DMAOUT_ARB, msca_dmaout_arb);
}

int tisp_mirror_enable(int enable)
{
	tisp_dmaout_arb_update(MSCA_MIRROR, enable ? MSCA_MIRROR : 0);
	return 0;
}

int tisp_flip_enable(int enable)
{
	tisp_dmaout_arb_update(MSCA_FLIP, enable ? MSCA_FLIP : 0);
	return 0;
}

int tisp_hv_flip_enable(int mode)
{
	tisp_dmaout_arb_update(MSCA_MIRROR | MSCA_FLIP,
			       ((mode & 1) ? MSCA_MIRROR : 0) | ((mode & 2) ? MSCA_FLIP : 0));
	return 0;
}

void tisp_hv_flip_get(u8 *mode)
{
	u32 arb = system_reg_read(ISP_MSCA_DMAOUT_ARB);

	*mode = ((arb & MSCA_MIRROR) ? 1 : 0) | ((arb & MSCA_FLIP) ? 2 : 0);
}

int tisp_lsc_hvflip(int width, int height, int flip, int mirror)
{
	return tisp_lsc_mirror_flip(width, height, flip, mirror);
}

/* fps: numerator << 16 | denominator */
int tisp_set_fps(int fps)
{
	int ret = -1;

	/* the first tisp_init() fills it in */
	if (sensor_ctrl.set_fps)
		ret = sensor_ctrl.set_fps((fps >> 16) / (fps & 0xffff) & 0xff, &sensor_ctrl);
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

void tisp_set_brightness(u8 value)
{
	tisp_bcsh_brightness(value);
}

void tisp_set_sharpness(u8 value)
{
	tisp_dmsc_sharpness_set(value);
}

void tisp_set_saturation(u8 value)
{
	tisp_bcsh_saturation(value);
	ISP_INFO("%s:%d::saturation is %d\n", __func__, __LINE__, value);
}

void tisp_set_contrast(u8 value)
{
	tisp_bcsh_contrast(value);
	ISP_INFO("%s:%d::contrast is %d\n", __func__, __LINE__, value);
}

void tisp_set_bcsh_hue(u8 value)
{
	tisp_bcsh_s_hue(value);
	ISP_INFO("%s:%d::hue is %d\n", __func__, __LINE__, value);
}

int tisp_get_brightness(void)
{
	return tisp_bcsh_g_brightness();
}

int tisp_get_sharpness(void)
{
	return tisp_dmsc_sharpness_get();
}

int tisp_get_saturation(void)
{
	return tisp_bcsh_g_saturation();
}

int tisp_get_contrast(void)
{
	return tisp_bcsh_g_contrast();
}

int tisp_get_bcsh_hue(u8 *value)
{
	return tisp_bcsh_g_hue(value);
}

/* contrast: mode, low, high */
int tisp_set_bcsh_fixed_contrast(const u8 *contrast)
{
	tisp_bcsh_set_mjpeg_contrast(contrast[0], contrast[1], contrast[2]);
	return 0;
}

int tisp_s_rgb_coefft(const u16 *offset)
{
	return tisp_bcsh_s_rgb_coefft(offset);
}

int tisp_g_rgb_coefft(u16 *offset)
{
	return tisp_bcsh_g_rgb_coefft(offset);
}

int tisp_s_Gamma(const u16 *lut)
{
	int size = sizeof(tparams.cur.gamma_rgb_lut_saddr);

	if (tparams_set_all(tparams.cur.gamma_rgb_lut_saddr, lut, size))
		return -1;
	tisp_gamma_param_array_set(TISP_ID_gamma_rgb_lut_saddr, (void *)lut, &size);
	return 0;
}

int tisp_g_Gamma(u16 *lut)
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
 * The colour matrix is CCM's, the saturation BCSH's. With one of the two
 * bypassed the other does both.
 */
int tisp_g_ccm_attr(struct tisp_matrix_attr *attr)
{
	struct tisp_matrix_attr bcsh;
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (bypass & TOP_BYPASS_BCSH) {
		tisp_ccm_get_attr(attr);
	} else if (bypass & TOP_BYPASS_CCM) {
		tisp_bcsh_get_attr(attr);
	} else {
		tisp_ccm_get_attr(attr);
		tisp_bcsh_get_attr(&bcsh);
		if (bcsh.sat_en == 1)
			attr->sat_en = 1;
	}
	return 0;
}

int tisp_s_ccm_attr(struct tisp_matrix_attr *attr)
{
	static const s32 identity[9] = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
	struct tisp_matrix_attr bcsh;
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (bypass & TOP_BYPASS_BCSH) {
		tisp_ccm_set_attr(attr);
	} else if (bypass & TOP_BYPASS_CCM) {
		tisp_bcsh_set_attr(attr);
	} else {
		bcsh = *attr;
		memcpy(bcsh.matrix, identity, sizeof(bcsh.matrix));
		if (attr->sat_en) {
			bcsh.sat_en = 1;
			attr->sat_en = 0;
		}
		tisp_ccm_set_attr(attr);
		tisp_bcsh_set_attr(&bcsh);
	}
	return 0;
}

int tisp_set_csc_attr(const struct tisp_csc_attr *attr)
{
	if (attr->version < TISP_CSC_USER)
		tisp_set_csc_version(attr->version);
	else if (attr->version == TISP_CSC_USER)
		tisp_set_user_csc(&attr->csc);
	return 0;
}

int tisp_get_csc_attr(struct tisp_csc_attr *attr)
{
	tisp_get_current_csc(&attr->version, &attr->csc);
	return 0;
}

int tisp_s_3dns_ratio(u32 ratio)
{
	tisp_s_mdns_ratio(ratio);
	return 0;
}

int tisp_s_2dns_ratio(u32 ratio)
{
	tisp_s_sdns_ratio(ratio);
	return 0;
}

int tisp_g_dpc_strength(u32 *strength)
{
	tisp_g_dpc_str_internal(strength);
	return 0;
}

int tisp_s_dpc_strength(u32 strength)
{
	tisp_s_dpc_str_internal(strength);
	return 0;
}

int tisp_g_drc_strength(u32 *strength)
{
	tisp_g_adr_str_internal(strength);
	return 0;
}

int tisp_s_drc_strength(u32 strength)
{
	tisp_s_adr_str_internal(strength);
	return 0;
}

int tisp_set_defog_strength(const u8 *strength)
{
	tisp_s_defog_str_internal(strength);
	return 0;
}

int tisp_get_defog_strength(u8 *strength)
{
	tisp_g_defog_str_internal(strength);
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

/* Bits 0 to 18 of the bypass register, bit 31: temporal noise reduction without luma. */
#define MODULE_CONTROL_MASK	0x7ffff
#define MODULE_CONTROL_MDNS_Y	0x80000000

void tisp_s_module_control(u32 control)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);
	u32 y_enable = !(control & MODULE_CONTROL_MDNS_Y);
	int size = 0;

	tisp_mdns_param_array_set(TISP_ID_mdns_y_filter_en_array, &y_enable, &size);
	system_reg_write(ISP_TOP_BYPASS, (control & MODULE_CONTROL_MASK) | (bypass & ~MODULE_CONTROL_MASK));
}

int tisp_g_module_control(u32 *control)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);
	u32 y_enable;
	int size;

	tisp_mdns_param_array_get(TISP_ID_mdns_y_filter_en_array, &y_enable, &size);
	*control = (bypass & MODULE_CONTROL_MASK) | (y_enable ? 0 : MODULE_CONTROL_MDNS_Y);
	return 0;
}

int tisp_s_adr_enable(int enable)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (enable == 1) {
		tiziano_adr_init(sensor_info.width, sensor_info.height);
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

int tisp_s_defog_enable(int enable)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);

	if (enable == !(bypass & TOP_BYPASS_DEFOG))
		return 0;
	if (enable == 1) {
		system_reg_write(ISP_TOP_BYPASS, bypass & ~TOP_BYPASS_DEFOG);
		tiziano_defog_init(sensor_info.width, sensor_info.height);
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

/* ----------------------------------- WDR -------------------------------- */

int tisp_s_wdr_en(int enable)
{
	u32 bypass, reset;

	/* the running frame has to end */
	system_reg_write(ISP_STOP_REQ, system_reg_read(ISP_STOP_REQ) | 1);
	while (!(system_reg_read(ISP_STOP_ACK) & 1))
		;
	reset = system_reg_read(ISP_RESET);
	system_reg_write(ISP_RESET, reset | 4);
	system_reg_write(ISP_RESET, reset & ~4);

	bypass = system_reg_read(ISP_TOP_BYPASS);
	ISP_INFO("%s:%d::wdr en is %d,top is 0x%x\n", __func__, __LINE__, enable, bypass);
	if (enable == 1) {
		bypass = (bypass & 0xa1ffdf76) | 0x00880002;
		ISP_INFO("%s:%d::wdr en is %d,top is 0x%x\n", __func__, __LINE__, enable, bypass);
		sensor_info.wdr_en = 1;
		system_reg_write(ISP_RUN_MODE, 0x10);
	} else {
		bypass = ((bypass & 0xb577ff7d) | 0x34000009) + tparams.cur.top_bypass[7] * TOP_BYPASS_ADR;
		sensor_info.wdr_en = 0;
		system_reg_write(ISP_RUN_MODE, 0x1c);
	}
	system_reg_write(ISP_TOP_BYPASS, bypass);

	tisp_dpc_wdr_en(enable);
	tisp_lsc_wdr_en(enable);
	tisp_gamma_wdr_en(enable);
	tisp_sharpen_wdr_en(enable);
	tisp_ccm_wdr_en(enable);
	tisp_bcsh_wdr_en(enable);
	tisp_rdns_wdr_en(enable);
	tisp_adr_wdr_en(enable);
	tisp_defog_wdr_en(enable);
	tisp_mdns_wdr_en(enable);
	tisp_dmsc_wdr_en(enable);
	tisp_ae_wdr_en(enable);
	tisp_sdns_wdr_en(enable);
	tiziano_clm_init();
	tiziano_ydns_init();
	system_reg_write(ISP_START, 1);
	ISP_INFO("%s:%d::wdr en is %d,top is 0x%x\n", __func__, __LINE__, enable, bypass);
	return 0;
}

int tisp_g_wdr_en(u32 *enable)
{
	*enable = sensor_info.wdr_en;
	return 0;
}

/* wdr_tool_control_array[0]: what the WDR block puts out */
enum {
	WDR_OUTPUT_FUSED	= 0,
	WDR_OUTPUT_LONG		= 1,
	WDR_OUTPUT_SHORT	= 2,
	WDR_OUTPUT_AUTO		= 8,
};
#define WDR_TOOL_CONTROL_NUM	ARRAY_SIZE(tparams.cur.wdr_tool_control_array)

int tisp_s_wdr_init_en(int enable)
{
	u32 control[WDR_TOOL_CONTROL_NUM];
	u32 mode = enable == 1 ? WDR_OUTPUT_FUSED : WDR_OUTPUT_SHORT;
	int size = 0;

	private_mutex_lock(&tisp_mem_lock);
	if (!tparams_day || !tparams_night) {
		private_mutex_unlock(&tisp_mem_lock);
		return -1;
	}
	tisp_wdr_param_array_get(TISP_ID_wdr_tool_control_array, control, &size);
	control[0] = mode;
	tisp_wdr_param_array_set(TISP_ID_wdr_tool_control_array, control, &size);
	tparams_day->wdr_tool_control_array[0] = mode;
	tparams_night->wdr_tool_control_array[0] = mode;
	private_mutex_unlock(&tisp_mem_lock);

	tisp_ae_wdr_en(enable);
	tisp_dpc_wdr_en(enable);
	tisp_lsc_wdr_en(enable);
	tisp_gamma_wdr_en(enable);
	tisp_sharpen_wdr_en(enable);
	tisp_ccm_wdr_en(enable);
	tisp_bcsh_wdr_en(enable);
	tisp_rdns_wdr_en(enable);
	tisp_adr_wdr_en(enable);
	tisp_defog_wdr_en(enable);
	tisp_mdns_wdr_en(enable);
	tisp_dmsc_wdr_en(enable);
	tisp_sdns_wdr_en(enable);
	return 0;
}

/* mode: 0 automatic, 1 long, 2 short exposure */
int tisp_set_wdr_output_mode(const int *mode)
{
	u32 control[WDR_TOOL_CONTROL_NUM];
	int size = sizeof(control);

	tisp_wdr_param_array_get(TISP_ID_wdr_tool_control_array, control, &size);
	switch (*mode) {
	case 0:
		control[0] = WDR_OUTPUT_AUTO;
		break;
	case 1:
		control[0] = WDR_OUTPUT_LONG;
		break;
	case 2:
		control[0] = WDR_OUTPUT_SHORT;
		break;
	default:
		ISP_WARNING("The change mode is not supported.\n");
		break;
	}
	tisp_wdr_param_array_set(TISP_ID_wdr_tool_control_array, control, &size);
	return 0;
}

int tisp_get_wdr_output_mode(int *mode)
{
	u32 control[WDR_TOOL_CONTROL_NUM];
	int size = sizeof(control);

	tisp_wdr_param_array_get(TISP_ID_wdr_tool_control_array, control, &size);
	switch (control[0]) {
	case WDR_OUTPUT_AUTO:
		*mode = 0;
		break;
	case WDR_OUTPUT_LONG:
	case WDR_OUTPUT_SHORT:
		*mode = control[0];
		break;
	default:
		ISP_WARNING("The change mode is not supported.\n");
		break;
	}
	return 0;
}

/* ------------------------------------ AE -------------------------------- */

void tisp_set_ae_comp(u8 comp)
{
	tisp_ae_s_comp(comp);
}

void tisp_get_ae_comp(u8 *comp)
{
	tisp_ae_g_comp(comp);
}

void tisp_get_ae_luma(u8 *luma)
{
	tisp_ae_g_luma(luma);
}

/* hz: 50, 60, or 0 for off */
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

	if (tparams_set_all(cur->ae_deflicker_para, para, sizeof(para)))
		return -1;
	tisp_ae_param_array_set(TISP_ID_ae_deflicker_para, para, &para_size);
	if (tparams_set_all(cur->ae_flicker_t, flicker, sizeof(flicker)))
		return -1;
	tisp_ae_param_array_set(TISP_ID_ae_flicker_t, flicker, &flicker_size);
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

static void tisp_scene_set(int index, u32 strength)
{
	u32 scene[SCENE_NUM];
	int size = sizeof(scene);

	memcpy(scene, tparams.cur.ae_scene_pare, sizeof(scene));
	scene[SCENE_ENABLE] = 1;
	scene[SCENE_BACKLIGHT] = 1;
	scene[SCENE_HIGHLIGHT] = 1;
	scene[index] = strength + 1;
	memcpy(tparams.cur.ae_scene_pare, scene, sizeof(scene));
	tisp_ae_param_array_set(TISP_ID_ae_scene_pare, scene, &size);
	tisp_ae_trig();
}

static int tisp_scene_get(int index, u32 *strength)
{
	u32 scene[SCENE_NUM];
	int size = 0;

	tisp_ae_param_array_get(TISP_ID_ae_scene_pare, scene, &size);
	if (size != sizeof(scene))
		return -1;
	*strength = scene[SCENE_ENABLE] ? scene[index] - 1 : 0;
	return 0;
}

int tisp_s_Hilightdepress(u32 strength)
{
	tisp_scene_set(SCENE_HIGHLIGHT, strength);
	return 0;
}

int tisp_g_Hilightdepress(u32 *strength)
{
	if (tisp_scene_get(SCENE_HIGHLIGHT, strength)) {
		ISP_ERROR("%s,%d:::Get Hilight depress failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

int tisp_s_BacklightComp(u32 strength)
{
	tisp_scene_set(SCENE_BACKLIGHT, strength);
	return 0;
}

int tisp_g_BacklightComp(u32 *strength)
{
	if (tisp_scene_get(SCENE_BACKLIGHT, strength)) {
		ISP_ERROR("%s,%d:::Get Backlight Compensation failed!!!\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

#define ZONE_WEIGHT_MAX	8

int tisp_s_aeroi_weight(const u32 *weight)
{
	u32 roui[TISP_ZONE_NUM];	/* the region of no interest */
	int size = sizeof(roui);
	int i;

	for (i = 0; i < TISP_ZONE_NUM; i++)
		roui[i] = ZONE_WEIGHT_MAX - weight[i];
	if (tparams_set_all(tparams.cur.ae_scene_roi_weight, weight, sizeof(roui)) ||
	    tparams_set_all(tparams.cur.ae_scene_roui_weight, roui, sizeof(roui)))
		return -1;
	tisp_ae_param_array_set(TISP_ID_ae_scene_roi_weight, (void *)weight, &size);
	tisp_ae_param_array_set(TISP_ID_ae_scene_roui_weight, roui, &size);
	tisp_ae_trig();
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

	if (tparams_set_all(tparams.cur.ae_zone_weight, weight, size))
		return -1;
	tisp_ae_param_array_set(TISP_ID_ae_zone_weight, (void *)weight, &size);
	tisp_ae_trig();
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

int tisp_s_ae_at_list(struct tisp_ae_at_list list)
{
	tisp_ae_s_at_list(list);
	return 0;
}

int tisp_g_ae_at_list(struct tisp_ae_at_list *list)
{
	tisp_ae_g_at_list(list);
	return 0;
}

int tisp_s_ae_attr(struct tisp_ae_attr attr)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls;

	ctrls.integration_time = attr.integration_time;
	ctrls.integration_time_manual = attr.manual;
	tisp_ae_manual_set(ctrls);
	return 0;
}

int tisp_g_ae_attr(struct tisp_ae_attr *attr)
{
	struct tisp_ae_ctrls ctrls;

	tisp_ae_manual_get(&ctrls);
	attr->integration_time = ctrls.integration_time;
	attr->manual = ctrls.integration_time_manual;
	return 0;
}

/* min: integration time, then gain */
int tisp_g_ae_min(u32 *min)
{
	u32 value[2];

	if (tisp_ae_g_min(value))
		return -1;
	min[0] = value[0];
	min[1] = value[1];
	return 0;
}

int tisp_s_ae_min(struct tisp_ae_min min)
{
	return tisp_ae_s_min(min) < 0 ? -1 : 0;
}

int tisp_s_ae_it_max(u32 lines)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls;

	ctrls.max_integration_time = lines;
	tisp_ae_min_max_set(ctrls);
	return 0;
}

int tisp_g_ae_it_max(u32 *lines)
{
	*lines = tisp_ae_ctrls.max_integration_time;
	return 0;
}

int tisp_set_ae_freeze(int freeze)
{
	struct tisp_ae_ctrls ctrls = tisp_ae_ctrls;

	if (freeze != 0 && freeze != 1) {
		ISP_ERROR("ae freeze mode error!!! mode is %d\n", freeze);
		return -1;
	}
	ctrls.manual = freeze;
	ctrls.freeze = freeze;
	tisp_ae_manual_set(ctrls);
	return 0;
}

int tisp_set_ae_attr(struct tisp_ae_ctrls *ctrls)
{
	return tisp_ae_manual_set(*ctrls);
}

int tisp_get_ae_attr(struct tisp_ae_ctrls *ctrls)
{
	return tisp_ae_manual_get(ctrls);
}

int tisp_get_ae_state(void *state)
{
	return tisp_ae_state_get(state);
}

int tisp_g_ae_zone(void *zone)
{
	tisp_ae_get_y_zone(zone);
	return 0;
}

int tisp_get_antiflicker_step(u32 *step, u32 *num)
{
	return tisp_ae_get_antiflicker_step(step, num);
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

void tisp_ae_algo_deinit(void)
{
	tisp_ae_deinit();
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

int tisp_g_wb_zone(void *zone)
{
	tisp_awb_get_zone(zone);
	return 0;
}

int tisp_g_wb_ct(u32 *ct)
{
	tisp_awb_get_ct(ct);
	return 0;
}

int tisp_s_wb_ct(u32 *ct)
{
	tisp_awb_set_ct(ct);
	return 0;
}

int tisp_s_awb_cluster(struct tisp_awb_cluster cluster)
{
	tisp_awb_set_cluster_awb_params(cluster);
	return 0;
}

int tisp_g_awb_cluster(struct tisp_awb_cluster *cluster)
{
	tisp_awb_get_cluster_awb_params(cluster);
	return 0;
}

int tisp_s_awb_ct_trend(struct tisp_awb_ct_trend trend)
{
	tisp_awb_set_ct_trend(trend);
	return 0;
}

int tisp_g_awb_ct_trend(struct tisp_awb_ct_trend *trend)
{
	tisp_awb_get_ct_trend(trend);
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

void tisp_s_awb_start(u32 rgain, u32 bgain)
{
	tiziano_s_awb_start(rgain, bgain);
}

int tisp_g_awb_start(u32 *gain)
{
	return tiziano_g_awb_start(gain);
}

int tisp_s_awb_algo(int algo)
{
	tiziano_s_wb_algo(algo);
	return 0;
}

void tisp_awb_algo_deinit(void)
{
	tisp_awb_deinit();
}

/* ------------------------------------ AF -------------------------------- */

int tisp_s_af_weight(const u32 *weight)
{
	int size = TISP_ZONE_NUM * sizeof(*weight);

	if (tparams_set_all(tparams.cur.af_weight, weight, size))
		return -1;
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

int tisp_g_af_zone(void *zone)
{
	tisp_af_get_zone(zone);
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

/* ------------------------------- black level ---------------------------- */

#define BAYER_NUM	24

int tisp_get_blc_attr(struct tisp_blc_attr *attr)
{
	/* per filter pattern: which register field has R, Gr, Gb, B and IR, three bits each */
	static const u16 order[BAYER_NUM] = {
		0x4688, 0x4053, 0x44c1, 0x421a, 0x0000, 0x0000, 0x0000, 0x0000,
		0x2708, 0x2063, 0x16a0, 0x1113, 0x3501, 0x3222, 0x04e1, 0x031a,
		0x3888, 0x3054, 0x28c1, 0x221c, 0x181a, 0x14c4, 0x0853, 0x068c,
	};
	u32 bayer = system_reg_read(ISP_BAYER) & 0x1f;
	/* fields 5 to 7 do not exist */
	u32 level[8] = { 0 };
	u32 control, value;
	int i;

	if (bayer >= BAYER_NUM)
		bayer = 0;

	tisp_g_module_control(&control);
	if ((control & 9) == 9) {
		/* the GIB block is off, the first black level stage works */
		level[0] = system_reg_read(0x1060) & 0xfff;
		value = system_reg_read(0x1064);
		level[1] = value & 0xfff;
		level[2] = (value >> 16) & 0xfff;
		value = system_reg_read(0x1068);
		level[3] = value & 0xfff;
		level[4] = (value >> 16) & 0xfff;
	} else {
		value = system_reg_read(0x1018);
		level[0] = value & 0xfff;
		level[1] = (value >> 16) & 0xfff;
		value = system_reg_read(0x101c);
		level[2] = value & 0xfff;
		level[3] = (value >> 16) & 0xfff;
		level[4] = system_reg_read(0x1020) & 0xfff;
	}
	for (i = 0; i < ARRAY_SIZE(attr->level); i++)
		attr->level[i] = level[(order[bayer] >> (3 * i)) & 7];
	return 0;
}

/* ----------------------------- output channels -------------------------- */

static struct tisp_channel_attr * const channel_attr[TISP_CHANNEL_NUM] = { &ds0_attr, &ds1_attr, &ds2_attr };

static int tisp_autozoom_set(struct tisp_autozoom zoom)
{
	struct tisp_channel_attr *attr;
	u32 fcrop_width, fcrop_height, width, height;

	if (zoom.channel < 0 || zoom.channel >= TISP_CHANNEL_NUM)
		return 0;
	if (!(msca_ch_en & MSCA_CH_ON(zoom.channel))) {
		ISP_ERROR("Chan%d is not Enable!!!\n", zoom.channel);
		return 0;
	}
	/* without the scaler the channel gets the size of the front crop */
	fcrop_width = ds0_attr.fcrop_enable ? ds0_attr.fcrop_width : tispinfo.width;
	fcrop_height = ds0_attr.fcrop_enable ? ds0_attr.fcrop_height : tispinfo.height;
	width = zoom.scaler_enable ? zoom.scaler_width : fcrop_width;
	height = zoom.scaler_enable ? zoom.scaler_height : fcrop_height;
	if (!tisp_fcrop_fits(fcrop_width, fcrop_height, zoom.channel, width, height)) {
		ISP_ERROR("zoom %ux%u is too large for fcrop %ux%u\n", width, height,
			  fcrop_width, fcrop_height);
		return -EINVAL;
	}
	attr = channel_attr[zoom.channel];
	attr->scaler_enable = zoom.scaler_enable;
	attr->scaler_width = zoom.scaler_width;
	attr->scaler_height = zoom.scaler_height;
	attr->crop_enable = zoom.crop_enable;
	attr->crop_x = zoom.crop_x;
	attr->crop_y = zoom.crop_y;
	attr->crop_width = zoom.crop_width;
	attr->crop_height = zoom.crop_height;
	tisp_channel_attr_set(zoom.channel, attr);
	msca_ch_en |= MSCA_UPDATE;
	system_reg_write(ISP_MSCA_CH_EN, msca_ch_en);
	return 0;
}

int tisp_s_autozoom_control(struct tisp_autozoom zoom)
{
	int ret;

	private_mutex_lock(&tisp_fcrop_mlock);
	ret = tisp_autozoom_set(zoom);
	private_mutex_unlock(&tisp_fcrop_mlock);
	return ret;
}

void tisp_g_autozoom_control(struct tisp_autozoom *zoom)
{
}

/*
 * The scaler's filter. Method 0 is the hardware's own, method 1 one with four
 * coefficients made of the level, 0 to 128.
 */
int tisp_s_scaler_level_control(u8 channel, int method, u8 level)
{
	unsigned int reg = ISP_CH(channel, ISP_CH_RSZ_COEF);
	u32 hi0, lo0, hi1, lo1;
	u32 slope = level * 3;

	if (msca_ch_en == 0xffffffff)
		msca_ch_en = 0;
	/* was not checked: the registers of another block */
	if (channel >= TISP_CHANNEL_NUM)
		return isp_printf(ISP_ERROR_LEVEL, "Chan%d is not Enable!!!\n", channel);
	hi0 = (system_reg_read(reg) >> 11) & 0x7ff;
	lo0 = system_reg_read(reg) & 0x7ff;
	hi1 = (system_reg_read(reg + 4) >> 11) & 0x7ff;
	lo1 = system_reg_read(reg + 4) & 0x7ff;
	if (!(msca_ch_en & MSCA_CH_ON(channel)))
		return isp_printf(ISP_ERROR_LEVEL, "Chan%d is not Enable!!!\n", channel);

	if (method == 0) {
		msca_ch_en &= ~MSCA_CH_COEF(channel);
		hi0 = 0;
		lo0 = 512;
		hi1 = 0;
		lo1 = 0;
	} else if (method == 1) {
		if (slope <= 128) {
			hi0 = 128 - slope;
			lo0 = 128 + slope;
			hi1 = 128 + slope;
			lo1 = 128 - slope;
		} else if (slope <= 384) {
			hi0 = 0;
			lo0 = 128 + slope;
			hi1 = 384 - slope;
			lo1 = 0;
		} else {
			ISP_WARNING("scaler level should not above 128\n");
		}
		msca_ch_en |= MSCA_CH_COEF(channel);
	} else {
		ISP_ERROR("method %d not support yet\n", method);
	}
	system_reg_write(reg, hi0 << 11 | lo0);
	system_reg_write(reg + 4, hi1 << 11 | lo1);
	system_reg_write(reg + 8, hi0 << 11 | lo0);
	system_reg_write(reg + 12, hi1 << 11 | lo1);
	msca_ch_en |= MSCA_UPDATE;
	system_reg_write(ISP_MSCA_CH_EN, msca_ch_en);
	return 0;
}

static int tisp_fcrop_set(struct tisp_fcrop crop)
{
	int ch;

	if (msca_ch_en == 0xffffffff)
		msca_ch_en = 0;
	if (!crop.enable) {
		ISP_ERROR("FCrop do not enable!!!\n");
	} else {
		/* was not checked */
		if (crop.left > tispinfo.width || crop.width > tispinfo.width - crop.left ||
		    crop.top > tispinfo.height || crop.height > tispinfo.height - crop.top) {
			ISP_ERROR("fcrop %ux%u at %u,%u is outside the picture\n",
				  crop.width, crop.height, crop.left, crop.top);
			return -EINVAL;
		}
		if (!tisp_fcrop_fits(crop.width, crop.height, -1, 0, 0)) {
			ISP_ERROR("fcrop %ux%u is too small for the size of the channels\n",
				  crop.width, crop.height);
			return -EINVAL;
		}
		ds0_attr.fcrop_enable = 1;
		ds0_attr.fcrop_x = crop.left;
		ds0_attr.fcrop_y = crop.top;
		ds0_attr.fcrop_width = crop.width;
		ds0_attr.fcrop_height = crop.height;
		system_reg_write(ISP_MSCA_FCROP_POS, crop.left << 16 | crop.top);
		system_reg_write(ISP_MSCA_FCROP_SIZE, crop.width << 16 | crop.height);
		for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
			struct tisp_channel_attr *attr = channel_attr[ch];

			if (!(msca_ch_en & MSCA_CH_ON(ch)))
				continue;
			system_reg_write(ISP_CH(ch, ISP_CH_RSZ_STEP),
					 (crop.width << 9) / attr->scaler_width << 16 |
					 ((crop.height << 9) / attr->scaler_height & 0xffff));
		}
	}
	msca_ch_en |= MSCA_UPDATE;
	system_reg_write(ISP_MSCA_CH_EN, msca_ch_en);
	return 0;
}

int tisp_s_fcrop_control(struct tisp_fcrop crop)
{
	int ret;

	private_mutex_lock(&tisp_fcrop_mlock);
	ret = tisp_fcrop_set(crop);
	private_mutex_unlock(&tisp_fcrop_mlock);
	return ret;
}

void tisp_g_fcrop_control(struct tisp_fcrop *crop)
{
	if (ds0_attr.fcrop_enable == 1) {
		crop->enable = 1;
		crop->top = ds0_attr.fcrop_y;
		crop->left = ds0_attr.fcrop_x;
		crop->width = ds0_attr.fcrop_width;
		crop->height = ds0_attr.fcrop_height;
	} else {
		crop->enable = 0;
		crop->top = 0;
		crop->left = 0;
		crop->width = tispinfo.width;
		crop->height = tispinfo.height;
	}
}

/* Bit n of fmark: frame n of lsize + 1 is put out. */
int tisp_set_frame_drop(int channel, const struct tisp_frame_drop *drop)
{
	if (drop->lsize > 31) {
		ISP_WARNING("FPS over 31 in the numerator or denominator!!! Setup failed!!!\n");
		return -1;
	}
	system_reg_write(ISP_CH(channel, ISP_CH_FRAME_MASK_LEN), drop->enable ? drop->lsize : 0);
	system_reg_write(ISP_CH(channel, ISP_CH_FRAME_MASK), drop->enable ? drop->fmark : 1);
	return 0;
}

int tisp_get_frame_drop(int channel, struct tisp_frame_drop *drop)
{
	drop->lsize = system_reg_read(ISP_CH(channel, ISP_CH_FRAME_MASK_LEN));
	drop->fmark = system_reg_read(ISP_CH(channel, ISP_CH_FRAME_MASK));
	drop->enable = 1;
	return 0;
}

/* --------------------------------- masks -------------------------------- */

/* Moves the masks to the other side. change: bit 0 mirror, bit 1 flip */
void tisp_mscaler_mask_change(int change)
{
	int ch, i;

	ISP_WARNING("################# %s, %d, change=%d\n", __func__, __LINE__, change);
	if (change < 1 || change > 3)
		return;
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		struct tisp_channel_attr *attr = channel_attr[ch];
		u32 mode = attr->scaler_enable << 1 | attr->crop_enable;
		u16 width = 0, height = 0;

		if (mode == 2) {
			width = attr->scaler_width;
			height = attr->scaler_height;
		} else if (mode <= 3) {
			width = attr->crop_width;
			height = attr->crop_height;
		}
		for (i = 0; i < TISP_MASK_NUM; i++) {
			struct tisp_mask *mask = &mask_attr_global->mask[ch][i];

			if (mask->enable != 1)
				continue;
			if (change & 1)
				mask->left = width - mask->width - mask->left;
			if (change & 2)
				mask->top = height - mask->height - mask->top;
		}
	}
}

int tisp_mscaler_mask_setreg(struct tisp_mask_attr attr)
{
	u32 enable = 0;
	int ch, i;

	ISP_WARNING("################# %s, %d: left=%d, top=%d\n", __func__, __LINE__,
		    attr.mask[0][0].left, attr.mask[0][0].top);
	if (msca_ch_en == 0xffffffff)
		msca_ch_en = 0;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		int yvu = system_reg_read(ISP_CH(ch, ISP_CH_MASK_YVU)) != 0;

		for (i = 0; i < TISP_MASK_NUM; i++) {
			struct tisp_mask *mask = &attr.mask[ch][i];
			unsigned int reg = ISP_CH(ch, ISP_CH_MASK) + i * 12;

			if (mask->enable != 1) {
				system_reg_write(reg, 0);
				system_reg_write(reg + 4, 0);
				system_reg_write(reg + 8, 0);
				continue;
			}
			system_reg_write(reg, mask->left << 16 | mask->top);
			system_reg_write(reg + 4, mask->width << 16 | mask->height);
			system_yvu_or_yuv(yvu, reg + 8, mask->colour[2] << 16 |
					  mask->colour[1] << 8 | mask->colour[0]);
			enable |= MSCA_CH_MASK_ON(ch);
		}
	}
	msca_ch_en &= ~(MSCA_CH_MASK_ON(0) | MSCA_CH_MASK_ON(1) | MSCA_CH_MASK_ON(2));
	msca_ch_en |= enable | 0xe0000;
	system_reg_write(ISP_MSCA_CH_EN, msca_ch_en);
	return 0;
}

int tisp_s_mscaler_mask_attr(struct tisp_mask_attr attr)
{
	private_mutex_lock(&tisp_mem_lock);
	if (!mask_attr_global)
		mask_attr_global = private_kmalloc(sizeof(*mask_attr_global), GFP_KERNEL);
	if (!mask_attr_global_bak)
		mask_attr_global_bak = private_kmalloc(sizeof(*mask_attr_global_bak), GFP_KERNEL);
	/* they may be missing */
	if (!mask_attr_global || !mask_attr_global_bak) {
		tisp_deinit_free();
		private_mutex_unlock(&tisp_mem_lock);
		return -ENOMEM;
	}
	*mask_attr_global = attr;
	*mask_attr_global_bak = attr;
	if (hvflip_last)
		tisp_mscaler_mask_change(hvflip_last);
	tisp_mscaler_mask_setreg(*mask_attr_global);
	private_mutex_unlock(&tisp_mem_lock);
	return 0;
}

int tisp_g_mscaler_mask_attr(struct tisp_mask_attr *attr)
{
	private_mutex_lock(&tisp_mem_lock);
	if (mask_attr_global_bak)
		*attr = *mask_attr_global_bak;
	else
		memset(attr, 0, sizeof(*attr));
	private_mutex_unlock(&tisp_mem_lock);
	return 0;
}

void tisp_s_mscaler_hvflip_mask(u8 mode)
{
	private_mutex_lock(&tisp_mem_lock);
	if (mask_attr_global) {
		tisp_mscaler_mask_change(mode ^ hvflip_last);
		tisp_mscaler_mask_setreg(*mask_attr_global);
	}
	private_mutex_unlock(&tisp_mem_lock);
	hvflip_last = mode;
}

/* with tisp_mem_lock held */
void tisp_deinit_free(void)
{
	private_kfree(mask_attr_global);
	mask_attr_global = NULL;
	private_kfree(mask_attr_global_bak);
	mask_attr_global_bak = NULL;
}
