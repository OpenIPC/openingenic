/* SPDX-License-Identifier: MIT */
/*
 * One core of the AVPU and the board it sits on.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef AVPU_CORE_H
#define AVPU_CORE_H
#include "enc_core.h"

enum { AVPU_ENC1, AVPU_ENC2 };		/* first pass, or the only one; second pass */

typedef struct {
	void (*pfnEnd)(void *user, uint8_t core, int pass);
	void *pUser;
} AL_TEncCoreCallBack;

#if ENC_T41
typedef struct {			/* registers that lie side by side */
	uint32_t uOffset;		/* from the base of the core */
	uint16_t uFirst;		/* word in the list */
	uint16_t uCount;
} AVPU_TZone;

/* of the object that measures the time of a pass; called right before the start of ENC1 or JPEG, B first */
struct avpu_start_hooks {
	uint8_t uUnk00[0xc8];
	void (*pfnA)(struct avpu_start_hooks *);	/* c8: either may be NULL */
	void (*pfnB)(struct avpu_start_hooks *);	/* cc */
};
ENC_OFF(struct avpu_start_hooks, pfnA, 0xc8);
#endif

typedef struct {			/* the scheduler holds an array of these */
	AL_TIpCtrl *pIpCtrl;		/* 00 */
	uint32_t *pCmdEnc1;		/* 04: records under way */
	uint32_t *pCmdEnc2;		/* 08 */
	uint8_t uNum;			/* 0c: by which the registers go */
	uint32_t uId;			/* 10: as passed to the callback */
	AL_TEncCoreCallBack tCallBack;	/* 14 */
	AL_MUTEX *pMutex;		/* 1c: clock and JPEG registers */
	int32_t iModules[8];		/* 20: JPEG: 4; else 1, 0 */
	int32_t iNumModules;		/* 40 */
#if ENC_T41				/* 44: for AL_EncCore_CheckEncodingHang */
	uint32_t uLastSumQP;
	int32_t iChecksLeft1;		/* 48 */
#elif ENC_T40
	int32_t iChecksLeft1;
	uint32_t uLastSumQP;		/* 48 */
#endif
#if !ENC_T31
	int32_t iChecksLeft2;		/* 4c */
#endif
#if ENC_T41
	struct avpu_start_hooks *pHooks; /* 50: or NULL */
#endif
} AL_TEncCore;
ENC_OFF(AL_TEncCore, uNum, 0xc);
ENC_OFF(AL_TEncCore, pMutex, 0x1c);
ENC_SIZE(AL_TEncCore, ENC_T41 ? 0x54 : ENC_T40 ? 0x50 : 0x44);

int AL_ModuleArray_IsEmpty(const AL_TModuleArray *);

void AL_EncCore_Init(AL_TEncCore *, const AL_TEncCoreCallBack *, AL_TIpCtrl *, uint8_t num, AL_MUTEX *);
void AL_EncJpegCore_Init(AL_TEncCore *, const AL_TEncCoreCallBack *, AL_TIpCtrl *, uint8_t id, uint8_t num, AL_MUTEX *);
void AL_EncCore_Deinit(AL_TEncCore *);
void AL_EncCore_Reset(AL_TEncCore *);
#if ENC_T41
/* clock; the only module that has one is 0 */
void AL_EncCore_SetGC(AL_TEncCore *, const int32_t *modules, int count, bool on);
void AL_EncCore_TurnOnGC(AL_TEncCore *, const int32_t *modules, int count);
void AL_EncCore_TurnOffGC(AL_TEncCore *, const int32_t *modules, int count);
void WriteZoneRegisters(AL_TIpCtrl *, uint32_t base, const uint32_t *regs, const AVPU_TZone *);
#else
/* clock; nothing happens for an empty list */
void AL_EncCore_TurnOnGC(AL_TEncCore *, const AL_TModuleArray *);
void AL_EncCore_TurnOffGC(AL_TEncCore *, const AL_TModuleArray *);
void AL_EncCore_TurnOnRAM(AL_TEncCore *, int codec, int cores, int first, int second);
void AL_EncCore_TurnOffRAM(AL_TEncCore *, int codec, int cores, int first, int second);
#endif

/* cmd2 is 0 unless both passes start at once; cmd1_virt is kept for the status */
void AL_EncCore_Encode1(AL_TEncCore *, AL_PADDR cmd1, uint32_t *cmd1_virt, AL_PADDR cmd2, uint32_t *cmd2_virt);
void AL_EncCore_Encode2(AL_TEncCore *, AL_PADDR cmd2, uint32_t *cmd2_virt);
void AL_EncCore_EncodeJpeg(AL_TEncCore *, uint32_t *regs);
void AL_EncCore_ReadStatusRegsEnc(AL_TEncCore *, AL_TEncSliceStatus *sum);
void AL_EncCore_ReadStatusRegsJpeg(AL_TEncCore *, AL_TEncSliceStatus *);
#if !ENC_T41
void AL_EncCore_ResetWPPCore0(AL_TEncCore *);
#endif
#if !ENC_T31
/* true: the pass in *hung made no progress since the last call */
bool AL_EncCore_CheckEncodingHang(AL_TEncCore *, AL_TModule *hung);
/* place holders: no timer runs on these chips */
void AL_EncWatchdog_Enable(void);
void AL_EncWatchdog_Disable(void);
#endif
#if ENC_T41
void AL_EncWatchdog_Restart(AL_MUTEX *);
void AL_EncWatchdog_Stop(AL_MUTEX *);
#endif
#if ENC_T40
void AL_EncWatchdog_Launch(AL_MUTEX *, AL_TIpCtrl *);
#endif

/* on cores [core, core + cores): enc2_only keeps the first pass of these quiet, but not on T41 */
void AL_EncCore_EnableInterrupts(AL_TEncCore *, int cores, bool enc2_only, bool enc1, bool enc2);
void AL_EncCore_EnableEnc2Interrupt(AL_TEncCore *);
void AL_EncCore_DisableEnc1Interrupt(AL_TEncCore *);
void AL_EncCore_DisableEnc2Interrupt(AL_TEncCore *);
void AL_EncCore_SetJpegInterrupt(AL_TEncCore *);

#if ENC_T41
void ShowBoardInfo(AL_TIpCtrl *);
#else
int ShowBoardInformation(AL_TIpCtrl *);
#endif
int AL_DevicePool_Open(const char *path);
int AL_DevicePool_Close(int fd);
#endif
