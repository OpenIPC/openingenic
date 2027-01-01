/*
 * The T41 ISP firmware's core: exposure, gain and colour temperature for all
 * modules.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_UPDATE_H__
#define __TIZIANO_UPDATE_H__

#include <linux/types.h>

/*
 * The callbacks for AE's and AWB's events. The gains are log2, .16, the
 * exposure values have 10 fraction bits; "short" is for the second frame of WDR.
 */
int tisp_long_again_update(int dev, u64 gain);
int tisp_long_tgain_update(int dev, u64 gain);
int tisp_short_tgain_update(int dev, u64 gain);
int tisp_long_ev_update(int dev, u64 ev);
int tisp_short_ev_update(int dev, u64 ev);
int tisp_ct_update(int dev, u64 ct);
int tisp_ae_ir_update(int dev, u64 ir);

/* forgets the last values, for a start */
void tisp_update_reset(void);

/* gives the modules the last values again, after some were turned on */
void tisp_bypass_update(int dev);

#endif /* __TIZIANO_UPDATE_H__ */
