/*
 * What the T40 ISP firmware's core and its interface (tiziano-api.c) call in
 * the modules.  Functions for one of the two devices have "main" or "sec" in
 * their names; the others get the device's number, 0 or 1.
 *
 * Gains are log2 with 16 fraction bits, exposure values ("ev") linear with 10
 * and colour temperatures ("ct") Kelvins.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MODULES_H__
#define __TIZIANO_MODULES_H__

#include "tiziano-api.h"
#include "tiziano-msca.h"

/* start with the parameters in tparamsN[], and the end */
int tisp_ae_main_init(u16 width, u16 height);
int tisp_ae_sec_init(u16 width, u16 height);
int tisp_ae_main_deinit(void);
int tisp_ae_sec_deinit(void);
int tisp_awb_main_init(u16 width, u16 height);
int tisp_awb_sec_init(u16 width, u16 height);
int tisp_awb_main_deinit(void);
int tisp_awb_sec_deinit(void);
int tisp_af_main_init(u16 width, u16 height);
int tisp_af_sec_init(u16 width, u16 height);
int tisp_af_main_deinit(void);
int tisp_af_sec_deinit(void);
int tisp_adr_main_init(u32 width, u32 height);
int tisp_adr_sec_init(u32 width, u32 height);
int tisp_adr_main_deinit(void);
int tisp_adr_sec_deinit(void);
int tisp_mdns_main_init(u32 width, u32 height);
int tisp_mdns_sec_init(u32 width, u32 height);
int tisp_mdns_main_deinit(void);
int tisp_mdns_sec_deinit(void);
int tisp_wdr_main_init(u32 width, u32 height);
int tisp_wdr_main_deinit(void);
int tisp_wdr_seco_deinit(void);
void tisp_wdr_process_deinit(void);
int tisp_dpc_main_init(void);
int tisp_dpc_sec_init(void);
int tisp_dpc_main_deinit(void);
int tisp_dpc_sec_deinit(void);
int tisp_lsc_main_init(void);
int tisp_lsc_sec_init(void);
int tisp_lsc_main_deinit(void);
int tisp_lsc_sec_deinit(void);
int tisp_dmsc_main_init(void);
int tisp_dmsc_sec_init(void);
int tisp_dmsc_main_deinit(void);
int tisp_dmsc_sec_deinit(void);
int tisp_ccm_main_init(void);
int tisp_ccm_sec_init(void);
int tisp_ccm_main_deinit(void);
int tisp_ccm_sec_deinit(void);
int tisp_gamma_main_init(void);
int tisp_gamma_sec_init(void);
int tisp_gamma_main_deinit(void);
int tisp_gamma_sec_deinit(void);
int tisp_ydns_main_init(void);
int tisp_ydns_sec_init(void);
int tisp_ydns_main_deinit(void);
int tisp_ydns_sec_deinit(void);
int tisp_cdns_main_init(void);
int tisp_cdns_sec_init(void);
int tisp_cdns_main_deinit(void);
int tisp_cdns_sec_deinit(void);
int tisp_clm_main_init(void);
int tisp_clm_sec_init(void);
int tisp_clm_main_deinit(void);
int tisp_clm_sec_deinit(void);
int tisp_ysp_main_init(void);
int tisp_ysp_sec_init(void);
int tisp_ysp_main_deinit(void);
int tisp_ysp_sec_deinit(void);
int tisp_sdns_main_init(void);
int tisp_sdns_sec_init(void);
int tisp_sdns_main_deinit(void);
int tisp_sdns_sec_deinit(void);
int tisp_hldc_main_init(void);
int tisp_hldc_sec_init(void);
int tisp_hldc_main_deinit(void);
int tisp_hldc_sec_deinit(void);
int tisp_tstp_main_init(void);
int tisp_tstp_sec_init(void);
int tisp_tstp_main_deinit(void);
int tisp_tstp_sec_deinit(void);
int tisp_gsm_main_init(void);
int tisp_gsm_sec_init(void);
int tisp_bcsh_main_init(u8 csc_version);
int tisp_bcsh_sec_init(u8 csc_version);
int tisp_bcsh_main_deinit(void);
int tisp_bcsh_sec_deinit(void);
int tisp_blc_init(int dev);
int tisp_blc_deinit(int dev);
int tisp_gib_init(int dev);
int tisp_gib_deinit(int dev);
int tisp_defog_init(int dev, u32 width, u32 height);
int tisp_defog_deinit(int dev);
int tisp_lce_init(int dev, u32 width, u32 height, u32 sensor_num);
int tisp_lce_deinit(int dev);

/* free what the module allocated for both devices */
void dpc_remove(void);
void tisp_lce_remove(void);
void cdns_remove(void);
void adr_remove(void);
void gib_remove(void);
void lsc_remove(void);
void gamma_remove(void);
/* the user's own AE and AWB: the structures are in tiziano-ae.h and tiziano-awb.h */
struct tisp_ae_algo_init;
struct tisp_ae_algo_attr;
struct tisp_awb_algo_info;
struct tisp_awb_algo_result;
void tisp_ae_algo_init(int dev, int enable, struct tisp_ae_algo_init *init);
void tisp_ae_algo_handle(int dev, const struct tisp_ae_algo_attr *attr);
void tisp_awb_algo_init(int dev, int enable, struct tisp_awb_algo_info *info);
void tisp_awb_algo_handle(int dev, const struct tisp_awb_algo_result *result);
void tisp_ae_algo_deinit_internal(int dev);
void tisp_awb_algo_deinit_internal(int dev);

/* WDR was switched on or off */
int tisp_ae_wdr_en(int dev, int enable);
int tisp_lsc_wdr_en(int dev, int enable);
int tisp_dpc_wdr_en(int dev, int enable);
int tisp_dmsc_wdr_en(int dev, int enable);
int tisp_ccm_wdr_en(int dev, int enable);
int tisp_gamma_wdr_en(int dev, int enable);
int tisp_defog_wdr_en(int dev, int enable);
int tisp_lce_wdr_en(int dev, int enable);
int tisp_mdns_wdr_en(int dev, int enable);
int tisp_ydns_wdr_en(int dev, int enable);
int tisp_cdns_wdr_en(int dev, int enable);
int tisp_bcsh_wdr_en(int dev, int enable);
int tisp_ysp_wdr_en(int dev, int enable);
int tisp_sdns_wdr_en(int dev, int enable);
int tisp_adr_linear_switch(int dev, int enable);

/* tparamsN[dev] has other parameters */
int tisp_ae_dn_params_refresh(int dev);
int tisp_awb_dn_params_refresh(int dev);
int tisp_af_dn_params_refresh(int dev);
int tisp_blc_dn_params_refresh(int dev);
int tisp_wdr_dn_params_refresh(int dev);
int tisp_dpc_dn_params_refresh(int dev);
int tisp_lsc_dn_params_refresh(int dev);
int tisp_gib_dn_params_refresh(int dev);
int tisp_adr_dn_params_refresh(int dev);
int tisp_dmsc_dn_params_refresh(int dev);
int tisp_ccm_dn_params_refresh(int dev);
int tisp_gamma_dn_params_refresh(int dev);
int tisp_lce_dn_params_refresh(int dev);
int tisp_mdns_dn_params_refresh(int dev);
int tisp_ydns_dn_params_refresh(int dev);
int tisp_cdns_dn_params_refresh(int dev);
int tisp_bcsh_dn_params_refresh(int dev);
int tisp_clm_dn_params_refresh(int dev);
int tisp_ysp_dn_params_refresh(int dev);
int tisp_sdns_dn_params_refresh(int dev);
int tisp_hldc_dn_params_refresh(int dev);
int tisp_defog_dn_params_refresh(int dev, u32 width, u32 height);

/* new gains, exposure, light: from the event callbacks */
int tisp_ysp_refresh(int dev, u32 gain);
int tisp_ydns_refresh(int dev, u32 gain);
int tisp_cdns_refresh(int dev, u32 gain);
int tisp_dpc_refresh(int dev, u32 gain);
int tisp_dmsc_refresh(int dev, u32 gain);
int tisp_mdns_refresh(int dev, u32 gain);
int tisp_sdns_refresh(int dev, u32 gain);
int tisp_gib_a_gian_update(int dev, u32 gain);
int tisp_lce_tgain_update(int dev, u32 gain);
int tisp_blc_ag_long_frame_update(int dev, u64 gain);
int tisp_blc_ag_short_frame_update(int dev, u64 gain);
int tisp_lsc_main_gain_update(u64 gain);
int tisp_lsc_sec_gain_update(u64 gain);
int tisp_adr_tgain_update(u64 gain, int dev);
int tisp_awb_tgain_update(int dev, u64 gain);
int tisp_wdr_main_long_tgain_update(u64 gain);
int tisp_wdr_main_short_tgain_update(u64 gain);
int tisp_wdr_sec_long_tgain_update(u64 gain);
int tisp_wdr_sec_short_tgain_update(u64 gain);
int tisp_adr_ev_update(u64 ev, int dev);
int tisp_defog_ev_update(int dev, u64 ev);
int tisp_gamma_ev_stren(int dev, u64 ev);
int tisp_wdr_main_long_ev_update(u64 ev);
int tisp_wdr_main_short_ev_update(u64 ev);
int tisp_wdr_sec_long_ev_update(u64 ev);
int tisp_wdr_sec_short_ev_update(u64 ev);
int tisp_awb_main_ev_update(u64 ev);
int tisp_awb_sec_ev_update(u64 ev);
int tisp_ccm_main_ev_update(u64 ev);
int tisp_ccm_sec_ev_update(u64 ev);
int tisp_bcsh_main_ev_update(u64 ev);
int tisp_bcsh_sec_ev_update(u64 ev);
int tisp_ccm_main_ct_update(u64 ct);
int tisp_ccm_sec_ct_update(u64 ct);
int tisp_bcsh_main_ct_update(u64 ct);
int tisp_bcsh_sec_ct_update(u64 ct);
int tisp_lsc_main_ct_update(u64 ct);
int tisp_lsc_sec_ct_update(u64 ct);
int tisp_clm_ct_update(int dev, u64 ct);

/* a module's block of struct tisp_tuning, for the tuning tool; get tells the size */
int tisp_blc_param_array_get(int dev, void *buf, u32 *size);
int tisp_blc_param_array_set(int dev, const void *buf);
int tisp_wdr_param_array_get(int dev, void *buf, u32 *size);
int tisp_wdr_param_array_set(int dev, const void *buf);
int tisp_dpc_param_array_get(int dev, void *buf, u32 *size);
int tisp_dpc_param_array_set(int dev, const void *buf);
int tisp_lsc_param_array_get(int dev, void *buf, u32 *size);
int tisp_gib_param_array_get(int dev, void *buf, u32 *size);
int tisp_gib_param_array_set(int dev, const void *buf);
int tisp_adr_param_array_get(int dev, void *buf, u32 *size);
int tisp_adr_param_array_set(int dev, const void *buf);
int tisp_dmsc_param_array_get(int dev, void *buf, u32 *size);
int tisp_dmsc_param_array_set(int dev, const void *buf);
int tisp_ccm_param_array_get(int dev, void *buf, u32 *size);
int tisp_ccm_param_array_set(int dev, const void *buf);
int tisp_gamma_param_array_get(int dev, void *buf, u32 *size);
int tisp_gamma_param_array_set(int dev, const void *buf);
int tisp_defog_param_array_get(int dev, void *buf, u32 *size);
int tisp_defog_param_array_set(int dev, const void *buf);
int tisp_lce_param_array_get(int dev, void *buf, u32 *size);
int tisp_lce_param_array_set(int dev, const void *buf);
int tisp_mdns_param_array_get(int dev, void *buf, u32 *size);
int tisp_mdns_param_array_set(int dev, const void *buf);
int tisp_ydns_param_array_get(int dev, void *buf, u32 *size);
int tisp_ydns_param_array_set(int dev, const void *buf);
int tisp_cdns_param_array_get(int dev, void *buf, u32 *size);
int tisp_cdns_param_array_set(int dev, const void *buf);
int tisp_bcsh_param_array_get(int dev, void *buf, u32 *size);
int tisp_bcsh_param_array_set(int dev, const void *buf);
int tisp_clm_param_array_get(int dev, void *buf, u32 *size);
int tisp_clm_param_array_set(int dev, const void *buf);
int tisp_ysp_param_array_get(int dev, void *buf, u32 *size);
int tisp_ysp_param_array_set(int dev, const void *buf);
int tisp_sdns_param_array_get(int dev, void *buf, u32 *size);
int tisp_sdns_param_array_set(int dev, const void *buf);
int tisp_hldc_param_array_get(int dev, void *buf, u32 *size);
int tisp_hldc_param_array_set(int dev, const void *buf);
int tisp_af_param_array_get(int dev, void *buf, u32 *size);
int tisp_af_param_array_set(int dev, const void *buf);
int tisp_awb_param_array_get(int dev, void *buf, u32 *size);
int tisp_awb_param_array_set(int dev, const void *buf);
int tisp_tstp_param_array_get(int dev, void *buf, u32 *size);
int tisp_tstp_param_array_set(int dev, const void *buf);
/* part 0 the block's head, 1..3 the tables */
int tisp_lsc_param_array_set(int dev, int part, const void *buf);
/* part 1: the state, 0x200 bytes */
int tisp_ae_param_array_get(int dev, int part, void *buf, u32 *size);
int tisp_ae_param_array_set(int dev, const void *buf);

/* the settings of tiziano-api.c */
void **tisp_ae_param_now_get(int dev);	/* the parts of the AE parameters */
void tisp_ae_main_manual_set(struct tisp_ae_ctrls ctrls);
void tisp_ae_sec_manual_set(struct tisp_ae_ctrls ctrls);
int tisp_ae_main_min_max_set(struct tisp_ae_ctrls ctrls);
int tisp_ae_sec_min_max_set(struct tisp_ae_ctrls ctrls);
void tisp_ae_long_deflicker_tune(int dev, u32 hz, u32 fps, u32 total_height, u32 total_width);
int tisp_ae_main_get_antiflicker_step(void *steps, u16 *num);
int tisp_ae_sec_get_antiflicker_step(void *steps, u16 *num);
int tisp_ae_s_comp(int dev, u32 comp);
void tisp_ae_g_comp(int dev, u8 *comp);
void tisp_ae_g_luma(int dev, u8 *luma);
void tisp_ae_g_scene_luma(int dev, u32 *luma);
void tisp_ae_get_state(int dev, void *stable, u32 *target, u32 *mean);
void tisp_ae_get_tgain(int dev, u32 *tgain);
void tisp_ae_ev_start_set(int dev, int enable, u32 ev);
void tisp_ae_set_weight(int dev, const struct tisp_ae_weight_attr *attr);
void tisp_ae_get_weight(int dev, struct tisp_ae_weight_attr *attr);
int tisp_ae_set_hist_bin(int dev, const u8 *thresholds);
int tisp_ae_get_hist_bin(int dev, struct tisp_hist_bins *hist);
int tisp_gsm_set_hist_bin(int dev, const u8 *thresholds);
int tisp_gsm_get_hist_bin(int dev, struct tisp_hist_bins *hist);
int tisp_ae_get_y_zone(int dev, void *zone);
void tisp_ae_set_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info);
/* the mean brightness of the zones, and the digital gain that it is for */
void tisp_ae_main_mean_update(u32 *mean, u32 *dgain);
void tisp_ae_sec_mean_update(u32 *mean, u32 *dgain);
void tisp_ae_sepc_area(int dev, const struct tisp_face_attr *face);

int tisp_awb_set_mode(int dev, const struct tisp_wb_mode *mode);
int tisp_awb_get_mode(int dev, struct tisp_wb_mode *mode);
void tisp_awb_set_start(int dev, const struct tisp_wb_gain *gain);
void tisp_awb_set_frz(int dev, u8 freeze);
void tisp_awb_set_ct(int dev, const u32 *ct);
int tisp_awb_get_attr(int dev, struct tisp_wb_attr *attr);
void tisp_awb_set_weight(int dev, const u8 *weight);
void tisp_awb_get_weight(int dev, u8 *weight);
void tisp_awb_get_zone(int dev, void *zone);
int tisp_awb_get_global_statis(int dev, struct tisp_wb_global_statis *statis);
void tisp_awb_set_statis_localtion(int dev, const struct tisp_statis_location *location);
void tisp_awb_main_sel_en(u8 enable);
void tisp_awb_sec_sel_en(u8 enable);

void tisp_af_set_weight(int dev, const u8 *weight);
void tisp_af_get_weight(int dev, u8 *weight);
void tisp_af_get_statis_info(int dev, void *zones);
int tisp_af_set_attr(int dev, const struct tisp_af_config *config);
void tisp_af_get_metric(int dev, u32 *fv, u32 *fv_alt, u8 *frame_num, u32 *wl, u32 *wh);

int tisp_bcsh_brightness(int dev, u8 value);
int tisp_bcsh_contrast(int dev, u8 value);
int tisp_bcsh_saturation(int dev, u8 value);
void tisp_bcsh_s_hue(int dev, u8 value);
void tisp_bcsh_csc_attr(int dev, const struct tisp_csc_attr *attr);
void tisp_bcsh_get_attr(int dev, struct tisp_matrix_attr *attr);
void tisp_bcsh_set_attr(int dev, const struct tisp_matrix_attr *attr);
int tisp_bcsh_set_mjpeg_contrast(int dev, u8 mode, u8 low, u8 high);
int tisp_csc_set_attr(int dev, const struct tisp_csc_attr *attr);
void tisp_csc_get_attr(int dev, struct tisp_csc_attr *attr);
void tisp_ccm_get_attr(int dev, struct tisp_matrix_attr *attr);
void tisp_ccm_set_attr(int dev, const struct tisp_matrix_attr *attr);
void tisp_gamma_get_attr(int dev, struct tisp_gamma_attr *attr);
void tisp_gamma_set_attr(int dev, const struct tisp_gamma_attr *attr);
int tisp_dmsc_sharpness_set(int dev, u8 value);
int tisp_hldc_set_attr(int dev, const struct tisp_hldc_attr *attr);
int tisp_hldc_get_attr(int dev, struct tisp_hldc_attr *attr);

/* how much of the filter: the user's value is in tisp_tattr->ratio[dev] */
void tisp_s_sdns_ratio(int dev);
void tisp_s_mdns_ratio(int dev);
void tisp_s_drc_ratio(int dev);
void tisp_s_dpc_ratio(int dev);
void tisp_s_defog_ratio(int dev);

/* the block is about to be switched */
void tisp_mdns_start(int dev);
void tisp_mdns_reg_trig(int dev);
void tisp_lce_top_change_state(int dev);
void tisp_lce_clear_stat_ram(int dev);

/* write the settings again */
void tisp_lsc_set_hardware_param_reg(int dev);
void tisp_gamma_set_hardware_param_reg(int dev);
void tisp_clm_set_hardware_param_reg(int dev);

int tisp_set_csc_version(int dev, int version);
int tisp_yuv_input_set_csc_version(int dev);
void tisp_lce_get_debug(void *buf);

#endif /* __TIZIANO_MODULES_H__ */
