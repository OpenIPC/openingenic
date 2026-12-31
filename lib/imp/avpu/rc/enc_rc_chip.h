/*
 * Chip of the build, -DCHIP_T31 (default), -DCHIP_T40 or -DCHIP_T41, for rate control and GOP management.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_RC_CHIP_H
#define ENC_RC_CHIP_H

/* these have other arguments on each chip, see enc_rc_types.h */
#pragma push_macro("AL_RateCtrl_Init")
#pragma push_macro("AL_GopMngr_Init")
#pragma push_macro("AL_RateCtrl_ExtractStatistics")
#undef AL_RateCtrl_Init
#undef AL_GopMngr_Init
#undef AL_RateCtrl_ExtractStatistics
#define AL_RateCtrl_Init AL_RateCtrl_Init_t31
#define AL_GopMngr_Init AL_GopMngr_Init_t31
#define AL_RateCtrl_ExtractStatistics AL_RateCtrl_ExtractStatistics_t31
#include "../front/enc_pic.h"
#undef AL_RateCtrl_Init
#undef AL_GopMngr_Init
#undef AL_RateCtrl_ExtractStatistics
#pragma pop_macro("AL_RateCtrl_Init")
#pragma pop_macro("AL_GopMngr_Init")
#pragma pop_macro("AL_RateCtrl_ExtractStatistics")

#define RC_T31 ENC_T31
#define RC_T40 ENC_T40
#define RC_T41 ENC_T41

#endif
