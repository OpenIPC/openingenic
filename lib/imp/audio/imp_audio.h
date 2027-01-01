/* SPDX-License-Identifier: MIT */
/* Public audio interface: types and prototypes as in the SDK headers. */
#ifndef __IMP_AUDIO_H__
#define __IMP_AUDIO_H__

#include <stdint.h>
#include "chip.h"

#define MAX_AUDIO_FRAME_NUM 50

typedef enum { BLOCK, NOBLOCK } IMPBlock;

typedef enum {
	AUDIO_SAMPLE_RATE_8000 = 8000,
	AUDIO_SAMPLE_RATE_12000 = 12000,
	AUDIO_SAMPLE_RATE_16000 = 16000,
	AUDIO_SAMPLE_RATE_24000 = 24000,
	AUDIO_SAMPLE_RATE_32000 = 32000,
	AUDIO_SAMPLE_RATE_44100 = 44100,
	AUDIO_SAMPLE_RATE_48000 = 48000,
	AUDIO_SAMPLE_RATE_96000 = 96000,
} IMPAudioSampleRate;

typedef enum { AUDIO_BIT_WIDTH_16 = 16 } IMPAudioBitWidth;

typedef enum {
	AUDIO_SOUND_MODE_MONO = 1,
	AUDIO_SOUND_MODE_STEREO = 2,
} IMPAudioSoundMode;

typedef enum {
	AUDIO_AEC_CHANNEL_FIRST_LEFT,
	AUDIO_AEC_CHANNEL_SECOND_RIGHT,
	AUDIO_AEC_CHANNEL_THIRD,
	AUDIO_AEC_CHANNEL_FOURTH,
} IMPAudioAecChn;

typedef enum { PT_PCM, PT_G711A, PT_G711U, PT_G726, PT_AEC, PT_ADPCM, PT_MAX } IMPAudioPalyloadType;

typedef enum { ADEC_MODE_PACK, ADEC_MODE_STREAM } IMPAudioDecMode;

typedef struct {
	IMPAudioSampleRate samplerate;
	IMPAudioBitWidth bitwidth;
	IMPAudioSoundMode soundmode;
	int frmNum;
	int numPerFrm;
	int chnCnt;
} IMPAudioIOAttr;

typedef struct {
	IMPAudioBitWidth bitwidth;
	IMPAudioSoundMode soundmode;
	uint32_t *virAddr;
	uint32_t phyAddr;
	int64_t timeStamp;
	int seq;
	int len;
} IMPAudioFrame;

typedef struct {
	int usrFrmDepth;
#if OSS3
	IMPAudioAecChn aecChn;
#endif
	int Rev;
} IMPAudioIChnParam;

typedef struct {
	int chnTotalNum;
	int chnFreeNum;
	int chnBusyNum;
} IMPAudioOChnState;

typedef struct {
	uint8_t *stream;
	uint32_t phyAddr;
	int len;
	int64_t timeStamp;
	int seq;
} IMPAudioStream;

typedef struct {
	IMPAudioPalyloadType type;
	int bufSize;
	uint32_t *value;
} IMPAudioEncChnAttr;

typedef struct {
	IMPAudioPalyloadType type;
	int maxFrmLen;
	char name[16];
	int (*openEncoder)(void *encoderAttr, void *encoder);
	int (*encoderFrm)(void *encoder, IMPAudioFrame *data, unsigned char *outbuf, int *outLen);
	int (*closeEncoder)(void *encoder);
} IMPAudioEncEncoder;

typedef struct {
	IMPAudioPalyloadType type;
	int bufSize;
	IMPAudioDecMode mode;
	void *value;
} IMPAudioDecChnAttr;

typedef struct {
	IMPAudioPalyloadType type;
	char name[16];
	int (*openDecoder)(void *decoderAttr, void *decoder);
	int (*decodeFrm)(void *decoder, unsigned char *inbuf, int inLen,
		unsigned short *outbuf, int *outLen, int *chns);
	int (*getFrmInfo)(void *decoder, void *info);
	int (*closeDecoder)(void *decoder);
} IMPAudioDecDecoder;

typedef struct {
	int TargetLevelDbfs;
	int CompressionGaindB;
} IMPAudioAgcConfig;

int IMP_AI_SetPubAttr(int dev, IMPAudioIOAttr *attr);
int IMP_AI_GetPubAttr(int dev, IMPAudioIOAttr *attr);
int IMP_AI_Enable(int dev);
int IMP_AI_Disable(int dev);
int IMP_AI_EnableChn(int dev, int chn);
int IMP_AI_DisableChn(int dev, int chn);
int IMP_AI_SetChnParam(int dev, int chn, IMPAudioIChnParam *param);
int IMP_AI_GetChnParam(int dev, int chn, IMPAudioIChnParam *param);
int IMP_AI_PollingFrame(int dev, int chn, unsigned int timeout_ms);
int IMP_AI_GetFrame(int dev, int chn, IMPAudioFrame *frm, IMPBlock block);
int IMP_AI_GetFrameAndRef(int dev, int chn, IMPAudioFrame *frm, IMPAudioFrame *ref, IMPBlock block);
int IMP_AI_ReleaseFrame(int dev, int chn, IMPAudioFrame *frm);
int IMP_AI_EnableAecRefFrame(int dev, int chn, int aodev, int aochn);
int IMP_AI_DisableAecRefFrame(int dev, int chn, int aodev, int aochn);
int IMP_AI_EnableAec(int dev, int chn, int aodev, int aochn);
int IMP_AI_DisableAec(int dev, int chn);
int IMP_AI_EnableNs(IMPAudioIOAttr *attr, int mode);
int IMP_AI_DisableNs(void);
int IMP_AI_EnableAgc(IMPAudioIOAttr *attr, IMPAudioAgcConfig config);
int IMP_AI_DisableAgc(void);
int IMP_AI_EnableHpf(IMPAudioIOAttr *attr);
int IMP_AI_DisableHpf(void);
int IMP_AI_SetVol(int dev, int chn, int vol);
int IMP_AI_GetVol(int dev, int chn, int *vol);
int IMP_AI_SetVolMute(int dev, int chn, int mute);
int IMP_AI_SetGain(int dev, int chn, int gain);
int IMP_AI_GetGain(int dev, int chn, int *gain);
#if GEN2
int IMP_AI_SetHpfCoFrequency(int cutoff);
#endif
#if HAVE_INIPATH
int IMP_AI_Set_WebrtcProfileIni_Path(char *path);
#endif
#ifdef CHIP_T31
int IMP_AI_SetAgcMode(int mode);
#endif
#if HAVE_ALC
int IMP_AI_SetAlcGain(int dev, int chn, int gain);
int IMP_AI_GetAlcGain(int dev, int chn, int *gain);
#endif
#if HAVE_DGAIN
int IMP_AI_SetDigitalGain(int dev, int chn, int gain);
int IMP_AI_GetDigitalGain(int dev, int chn, int *gain);
int IMP_AO_SetDigitalGain(int dev, int chn, int gain);
int IMP_AO_GetDigitalGain(int dev, int chn, int *gain);
#endif
#if GEN3
int IMP_AI_EnableHs(void);
int IMP_AI_DisableHs(void);
int IMP_AI_EnableAlgo(int dev, int chn);
int IMP_AI_DisableAlgo(int dev, int chn);
int IMP_AO_EnableAlgo(int dev, int chn);
int IMP_AO_DisableAlgo(int dev, int chn);
#endif

int IMP_AO_SetPubAttr(int dev, IMPAudioIOAttr *attr);
int IMP_AO_GetPubAttr(int dev, IMPAudioIOAttr *attr);
int IMP_AO_Enable(int dev);
int IMP_AO_Disable(int dev);
int IMP_AO_EnableChn(int dev, int chn);
int IMP_AO_DisableChn(int dev, int chn);
int IMP_AO_SendFrame(int dev, int chn, IMPAudioFrame *data, IMPBlock block);
int IMP_AO_PauseChn(int dev, int chn);
int IMP_AO_ResumeChn(int dev, int chn);
int IMP_AO_ClearChnBuf(int dev, int chn);
int IMP_AO_FlushChnBuf(int dev, int chn);
int IMP_AO_QueryChnStat(int dev, int chn, IMPAudioOChnState *status);
int IMP_AO_CacheSwitch(int dev, int chn, int cache_en);
int IMP_AO_EnableAgc(IMPAudioIOAttr *attr, IMPAudioAgcConfig config);
int IMP_AO_DisableAgc(void);
int IMP_AO_EnableHpf(IMPAudioIOAttr *attr);
int IMP_AO_DisableHpf(void);
#if GEN2
int IMP_AO_SetHpfCoFrequency(int cutoff);
#endif
int IMP_AO_SetVol(int dev, int chn, int vol);
int IMP_AO_GetVol(int dev, int chn, int *vol);
int IMP_AO_SetVolMute(int dev, int chn, int mute);
int IMP_AO_SetGain(int dev, int chn, int gain);
int IMP_AO_GetGain(int dev, int chn, int *gain);
int IMP_AO_Soft_Mute(int dev, int chn);
int IMP_AO_Soft_UNMute(int dev, int chn);

int IMP_AENC_CreateChn(int chn, IMPAudioEncChnAttr *attr);
int IMP_AENC_DestroyChn(int chn);
int IMP_AENC_SendFrame(int chn, IMPAudioFrame *frm);
int IMP_AENC_PollingStream(int chn, unsigned int timeout_ms);
int IMP_AENC_GetStream(int chn, IMPAudioStream *stream, IMPBlock block);
int IMP_AENC_ReleaseStream(int chn, IMPAudioStream *stream);
int IMP_AENC_RegisterEncoder(int *handle, IMPAudioEncEncoder *encoder);
int IMP_AENC_UnRegisterEncoder(int *handle);

int IMP_ADEC_CreateChn(int chn, IMPAudioDecChnAttr *attr);
int IMP_ADEC_DestroyChn(int chn);
int IMP_ADEC_SendStream(int chn, IMPAudioStream *stream, IMPBlock block);
int IMP_ADEC_PollingStream(int chn, unsigned int timeout_ms);
int IMP_ADEC_GetStream(int chn, IMPAudioStream *stream, IMPBlock block);
int IMP_ADEC_ReleaseStream(int chn, IMPAudioStream *stream);
int IMP_ADEC_ClearChnBuf(int chn);
int IMP_ADEC_RegisterDecoder(int *handle, IMPAudioDecDecoder *decoder);
int IMP_ADEC_UnRegisterDecoder(int *handle);

#endif
