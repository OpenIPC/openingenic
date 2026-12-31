// SPDX-License-Identifier: MIT
/* Pictures that the ISP draws: the work is done by the OSD. */
#include "deps.h"

#ifdef CHIP_HAS_ISP_OSD
int IMP_ISP_Tuning_SetOsdPoolSize(int size)
{
	return IMP_OSD_SetPoolSize_ISP(size);
}

int IMP_ISP_Tuning_CreateOsdRgn(int channel, void *attr)
{
	return IMP_OSD_CreateRgn_ISP(channel, attr);
}

int IMP_ISP_Tuning_SetOsdRgnAttr(int channel, int handle, void *attr)
{
	return IMP_OSD_SetRgnAttr_PicISP(channel, handle, attr);
}

int IMP_ISP_Tuning_GetOsdRgnAttr(int channel, int handle, void *attr)
{
	return IMP_OSD_GetRgnAttr_ISPPic(channel, handle, attr);
}

int IMP_ISP_Tuning_ShowOsdRgn(int channel, int handle, int show)
{
	return IMP_OSD_ShowRgn_ISP(channel, handle, show);
}

int IMP_ISP_Tuning_DestroyOsdRgn(int channel, int handle)
{
	return IMP_OSD_DestroyRgn_ISP(channel, handle);
}
#endif
