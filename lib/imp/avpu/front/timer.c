// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* The clock of the encoder, for the scheduler */
#include "enc_front.h"

#if ENC_T41
#define REG_CLOCK_CTRL	0x30
#define REG_CLOCK	0x38
#define REG_CLOCK_BITS	0xffu
#define CLOCK_MASK	0x3u
#define CLOCK_START	0x1u
#else
#define REG_CLOCK_CTRL	0x8028
#define REG_CLOCK	0x8030
#define REG_CLOCK_BITS	0xffffffffu
#define CLOCK_MASK	0xcu
#define CLOCK_START	0x4u
#endif

static uint32_t get_time(AL_THwTimer *t)
{
	const AL_TIpCtrlVtable *ip = t->pIpCtrl->vtable;
	uint32_t now;

	/* 0: the counter stands still, start it */
	while (!(now = ip->pfnReadRegister(t->pIpCtrl, REG_CLOCK) & REG_CLOCK_BITS))
		ip->pfnWriteRegister(t->pIpCtrl, REG_CLOCK_CTRL,
				     (ip->pfnReadRegister(t->pIpCtrl, REG_CLOCK_CTRL) & ~CLOCK_MASK) | CLOCK_START);
	return now;
}

#if ENC_T41
AL_THwTimer g_HwTimer;	/* lib_codec sets it up */
#endif

#if ENC_T41
AL_THwTimer *AL_HwTimerInit(AL_THwTimer *t, AL_TIpCtrl *ip, int type)
#else
AL_THwTimer *AL_HwTimerInit(AL_THwTimer *t, AL_TIpCtrl *ip)
#endif
{
	static const AL_THwTimerVtable vtable = { get_time };

	t->vtable = &vtable;
	t->pIpCtrl = ip;
#if ENC_T41
	assert(type == 1);	/* the clock of the decoder is not in this library */
	t->iType = type;
#endif
	return t;
}
