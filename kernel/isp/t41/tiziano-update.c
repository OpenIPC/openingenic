/*
 * The T41 ISP firmware's core: passes changes of the exposure, the gain and
 * the colour temperature on to the modules.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/types.h>
#include "tiziano-awb.h"
#include "tiziano-colour.h"
#include "tiziano-core.h"
#include "tiziano-lens.h"
#include "tiziano-modules.h"
#include "tiziano-tone.h"
#include "tiziano-update.h"
#include "tiziano-wdr.h"

#define TISP_GAIN_NONE	0xffffffff
#define TISP_EV_NONE	0

/* the last values, of both devices together */
static u64 tgain_last = TISP_GAIN_NONE;
static u64 stgain_last = TISP_GAIN_NONE;
static u64 ev_last = TISP_EV_NONE;
static u64 sev_last = TISP_EV_NONE;
static bool force_triger;	/* go on although nothing changed */

/* a matrix of 10 fraction bits, with another saturation (256: as it is) */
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

int tisp_long_again_update(int dev, u64 gain)
{
	return 0;
}

int tisp_long_tgain_update(int dev, u64 gain)
{
	u32 bypass = top_bypass_global[dev];

	if (!force_triger && gain == tgain_last)
		return 0;

	if (!(bypass & TOP_BYPASS_BLC))
		tisp_blc_again_update(dev, 0, gain);
	else if (!(bypass & TOP_BYPASS_GIB))
		tisp_gib_a_gain_update(dev, gain);
	if (!(bypass & TOP_BYPASS_LSC))
		tisp_lsc_gain_update(dev, gain);
	if (!(bypass & TOP_BYPASS_ADR))
		tisp_adr_tgain_update(dev, gain);
	if (!(bypass & TOP_BYPASS_DMSC))
		tisp_dmsc_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_MDNS))
		tisp_mdns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_YSP))
		tisp_ysp_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_CDNS))
		tisp_cdns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_YDNS))
		tisp_ydns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_SDNS))
		tisp_sdns_refresh(dev, gain);
	if (!(bypass & TOP_BYPASS_LCE))
		tisp_lce_tgain_update(dev, gain);
	if (!(bypass & TOP_BYPASS_DPC))
		tisp_dpc_l_gain_update(dev, gain);
	if ((bypass & TOP_BYPASS_AWB) != TOP_BYPASS_AWB)
		tisp_awb_tgain_update(dev, gain);
	if (!(bypass & TOP_BYPASS_TMO))
		tisp_tmo_gain_update(dev, gain);
	tgain_last = gain;
	return 0;
}

int tisp_short_tgain_update(int dev, u64 gain)
{
	u32 bypass = top_bypass_global[dev];

	if ((force_triger || gain != stgain_last) && !(bypass & TOP_BYPASS_WDR)) {
		if (!(bypass & TOP_BYPASS_BLC))
			tisp_blc_again_update(dev, 1, gain);
		if (!(bypass & TOP_BYPASS_DPC_SHORT))
			tisp_dpc_s_gain_update(dev, gain);
		stgain_last = gain;
	}
	return 0;
}

int tisp_long_ev_update(int dev, u64 ev)
{
	u32 bypass = top_bypass_global[dev];

	if (!force_triger && ev == ev_last)
		return 0;

	tisp_awb_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_GAMMA))
		tisp_gamma_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_CCM))
		tisp_ccm_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_ADR))
		tisp_adr_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_DEFOG))
		tisp_defog_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_BCSH))
		tisp_bcsh_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_WDR))
		tisp_wdr_long_ev_update(dev, ev);
	if (!(bypass & TOP_BYPASS_TMO))
		tisp_tmo_ev_update(dev, ev);
	ev_last = ev;
	return 0;
}

int tisp_short_ev_update(int dev, u64 ev)
{
	if ((force_triger || ev != sev_last) && !(top_bypass_global[dev] & TOP_BYPASS_WDR))
		tisp_wdr_short_ev_update(dev, ev);
	sev_last = ev;
	return 0;
}

int tisp_ct_update(int dev, u64 ct)
{
	u32 bypass = top_bypass_global[dev];

	if (!force_triger && !ct)
		return 0;

	if (!(bypass & TOP_BYPASS_CCM))
		tisp_ccm_ct_update(dev, ct);
	if (!(bypass & TOP_BYPASS_LSC))
		tisp_lsc_ct_update(dev, ct);
	if (!(bypass & TOP_BYPASS_BCSH))
		tisp_bcsh_ct_update(dev, ct);
	if (!(bypass & TOP_BYPASS_CLM))
		tisp_clm_ct_update(dev, ct);
	return 0;
}

int tisp_ae_ir_update(int dev, u64 ir)
{
	return 0;
}

/* the modules start anew: the first values are a change for them, even if they are the last ones */
void tisp_update_reset(void)
{
	tgain_last = TISP_GAIN_NONE;
	stgain_last = TISP_GAIN_NONE;
	ev_last = TISP_EV_NONE;
	sev_last = TISP_EV_NONE;
}

void tisp_bypass_update(int dev)
{
	force_triger = true;
	/* before the first frame there is nothing to tell */
	if (ev_last != TISP_EV_NONE)
		tisp_long_ev_update(dev, ev_last);
	if (tgain_last != TISP_GAIN_NONE)
		tisp_long_tgain_update(dev, tgain_last);
	tisp_ct_update(dev, 0);
	if (sev_last != TISP_EV_NONE)
		tisp_short_ev_update(dev, sev_last);
	if (stgain_last != TISP_GAIN_NONE)
		tisp_short_tgain_update(dev, stgain_last);
	force_triger = false;
}
