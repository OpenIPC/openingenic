/* SPDX-License-Identifier: MIT */
/* Public interface of the digital microphone array (T30, T31, T40, T41). */
#ifndef __IMP_DMIC_H__
#define __IMP_DMIC_H__

#include "imp_audio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	DMIC_SAMPLE_RATE_8000 = 8000,
	DMIC_SAMPLE_RATE_16000 = 16000,
	DMIC_SAMPLE_RATE_48000 = 48000,
} IMPDmicSampleRate;

typedef enum { DMIC_BIT_WIDTH_16 = 16 } IMPDmicBitWidth;

typedef enum {
	DMIC_SOUND_MODE_MONO = 1,
	DMIC_SOUND_MODE_STEREO = 2,
} IMPDmicSoundMode;

typedef struct {
	IMPDmicSampleRate samplerate;
	IMPDmicBitWidth bitwidth;
	IMPDmicSoundMode soundmode;
	int frmNum;		/* most frames that can be buffered */
	int numPerFrm;		/* samples of each channel in a frame */
	int chnCnt;		/* microphones, 1 to 4 */
} IMPDmicAttr;

typedef struct {
	IMPDmicBitWidth bitwidth;
	IMPDmicSoundMode soundmode;
	uint32_t *virAddr;
	uint32_t phyAddr;
	int64_t timeStamp;
	int seq;
	int len;
} IMPDmicFrame;

typedef struct {
	IMPDmicFrame rawFrame;	/* all microphones, interleaved */
	IMPDmicFrame aecFrame;	/* one of them after echo cancelling */
} IMPDmicChnFrame;

typedef struct {
	int usrFrmDepth;
	int Rev;
} IMPDmicChnParam;

int IMP_DMIC_SetUserInfo(int dmicDevId, int aecDmicId, int need_aec);
int IMP_DMIC_SetPubAttr(int dmicDevId, IMPDmicAttr *attr);
int IMP_DMIC_GetPubAttr(int dmicDevId, IMPDmicAttr *attr);
int IMP_DMIC_Enable(int dmicDevId);
int IMP_DMIC_Disable(int dmicDevId);
int IMP_DMIC_EnableChn(int dmicDevId, int dmicChnId);
int IMP_DMIC_DisableChn(int dmicDevId, int dmicChnId);
int IMP_DMIC_SetChnParam(int dmicDevId, int dmicChnId, IMPDmicChnParam *chnParam);
int IMP_DMIC_GetChnParam(int dmicDevId, int dmicChnId, IMPDmicChnParam *chnParam);
int IMP_DMIC_GetFrame(int dmicDevId, int dmicChnId, IMPDmicChnFrame *chnFrm, IMPBlock block);
int IMP_DMIC_ReleaseFrame(int dmicDevId, int dmicChnId, IMPDmicChnFrame *chnFrm);
int IMP_DMIC_EnableAecRefFrame(int dmicDevId, int dmicChnId, int audioAoDevId, int aoChn);
int IMP_DMIC_DisableAecRefFrame(int dmicDevId, int dmicChnId, int audioAoDevId, int aoChn);
int IMP_DMIC_GetFrameAndRef(int dmicDevId, int dmicChnId, IMPDmicChnFrame *chnFrm, IMPDmicFrame *ref, IMPBlock block);
int IMP_DMIC_EnableAec(int dmicDevId, int dmicChnId, int aoDevId, int aoChId);
int IMP_DMIC_DisableAec(int dmicDevId, int dmicChnId);
int IMP_DMIC_PollingFrame(int dmicDevId, int dmicChnId, unsigned int timeout_ms);
int IMP_DMIC_SetVol(int dmicDevId, int dmicChnId, int dmicVol);
int IMP_DMIC_GetVol(int dmicDevId, int dmicChnId, int *dmicVol);
int IMP_DMIC_SetGain(int dmicDevId, int dmicChnId, int dmicGain);
int IMP_DMIC_GetGain(int dmicDevId, int dmicChnId, int *dmicGain);

#ifdef __cplusplus
}
#endif

#endif
