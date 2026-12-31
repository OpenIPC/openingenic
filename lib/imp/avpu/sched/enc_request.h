/*
 * Request of a channel on T40 and T41; the T31 one is in enc_pic.h
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_REQUEST_H
#define ENC_REQUEST_H
#include "enc_pic.h"

#if ENC_T40
typedef struct {
	AL_TEncInfo tEncInfo;		/* 000 */
	AL_TPictureInfo tPicInfo;	/* 020 */
	AL_TRefInfo tRefInfo;		/* 054 */
	uint32_t uUnk16c;
	AL_TSliceParam tSlice;		/* 170 */
	uint8_t uRecIdx;		/* 298: frame buffers: 0xff none */
	uint8_t uRefIdx[2];
	uint8_t uColocIdx;
	AL_TPicBufAddrs tAddrs;		/* 2a0 */
	AL_TStreamInfo tStreams[32];	/* 340 */
	void *hInterm;			/* 840 */
	uint64_t uSlicesDone;		/* 848 */
	uint16_t uNextSlice;		/* 850 */
	uint8_t uUnk84a[2];
	AL_TEncStep tSteps[2];		/* 854 */
	int32_t iNumSteps;		/* a74 */
	int32_t iStep;
	uint8_t uUnkA74[4];
	uint32_t *pCmd[16];		/* a80: command lists, by core */
	AL_PADDR pCmdPhys[16];		/* ac0 */
	AL_TEncPicStatus tStatus;	/* b00 */
	AL_TEncSliceStatus tSliceStatus; /* be0 */
	uint32_t uTraceNum;		/* c68 */
} AL_TEncRequest;
ENC_OFF(AL_TEncRequest, uRecIdx, 0x298);
ENC_OFF(AL_TEncRequest, tAddrs, 0x2a0);
ENC_OFF(AL_TEncRequest, tStreams, 0x340);
ENC_OFF(AL_TEncRequest, tSteps, 0x854);
ENC_OFF(AL_TEncRequest, pCmd, 0xa80);
ENC_OFF(AL_TEncRequest, tStatus, 0xb00);
ENC_OFF(AL_TEncRequest, tSliceStatus, 0xbe0);
ENC_OFF(AL_TEncRequest, uTraceNum, 0xc68);
#endif

#if ENC_T41
typedef struct {
	int32_t iUnk00[2];
	int32_t iNumCores;		/* 08: that take part */
	int32_t iPending;		/* 0c */
} AL_TEncCoreStep;

typedef struct {
	AL_TEncInfo tEncInfo;		/* 000 */
	AL_TPictureInfo tPicInfo;	/* 020 */
	AL_TRefInfo tRefInfo;		/* 058 */
	uint32_t uGopRefs[51];		/* 170: struct ref_pic_set of enc_rc_types.h: what the GOP manager keeps */
	uint8_t uNumRef;		/* 23c: short-term references before the picture and long-term ones */
	uint32_t uIdrPicId;		/* 240 */
	uint32_t uUnk244;
	AL_TSliceParam tSlice;		/* 248 */
	uint8_t uRecIdx;		/* 358: frame buffers: 0xff none */
	uint8_t uRefIdx[2];
	uint8_t uColocIdx;
	AL_TPicBufAddrs tAddrs;		/* 360 */
	AL_TStreamInfo tStreams[32];	/* 4b0 */
	void *hInterm;			/* 9b0 */
	uint64_t uSlicesDone;		/* 9b8 */
	uint16_t uNextSlice;		/* 9c0 */
	uint8_t uUnk9c2[2];
	AL_TEncCoreStep tSteps[2];	/* 9c4 */
	int32_t iNumSteps;		/* 9e4 */
	int32_t iStep;
	uint8_t uUnk9ec[2];
	uint32_t uUnk9f0[2];
	uint32_t *pCmd[16];		/* 9f8: command lists, by core */
	AL_PADDR pCmdPhys[16];		/* a38 */
	AL_TEncPicStatus tStatus;	/* ab8 */
	AL_TEncSliceStatus tSliceStatus; /* bb0 */
} AL_TEncRequest;
ENC_OFF(AL_TEncRequest, tPicInfo, 0x20);
ENC_OFF(AL_TEncRequest, tRefInfo, 0x58);
ENC_OFF(AL_TEncRequest, uGopRefs, 0x170);
ENC_OFF(AL_TEncRequest, uNumRef, 0x23c);
ENC_OFF(AL_TEncRequest, uIdrPicId, 0x240);
ENC_OFF(AL_TEncRequest, tSlice, 0x248);
ENC_OFF(AL_TEncRequest, uRecIdx, 0x358);
ENC_OFF(AL_TEncRequest, tAddrs, 0x360);
ENC_OFF(AL_TEncRequest, tStreams, 0x4b0);
ENC_OFF(AL_TEncRequest, hInterm, 0x9b0);
ENC_OFF(AL_TEncRequest, tSteps, 0x9c4);
ENC_OFF(AL_TEncRequest, pCmd, 0x9f8);
ENC_OFF(AL_TEncRequest, pCmdPhys, 0xa38);
ENC_OFF(AL_TEncRequest, tStatus, 0xab8);
ENC_OFF(AL_TEncRequest, tSliceStatus, 0xbb0);
ENC_SIZE(AL_TEncRequest, 0xc28);
#endif
#endif
