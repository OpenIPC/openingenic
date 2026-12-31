// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* The encoder: pictures and stream buffers to the scheduler and back.  The settings are those of
 * one layer.  hMutex guards everything after the creation; the scheduler calls end_encoding()
 * from its own thread. */
#include <stddef.h>
#include <string.h>
#include "enc_ctx.h"

void imp_log_fun(int le, int op, int out, const char *tag, const char *file, int line,
		 const char *func, const char *fmt, ...);
int IMP_Log_Get_Option(void);

/* ---- helpers for the codecs ---- */
int enc_cpb_size(const AL_TEncChanParam *ch)
{
	return (uint64_t)ch->tRCParam.uCPBSize * ch->tRCParam.uMaxBitRate / 90000;
}

/* the removal delay counts fields since the last I picture */
void enc_advance_cpb(AL_TEncCtx *ctx, const AL_TEncPicStatus *st)
{
	static const uint8_t fields[] = { 2, 4, 6 };	/* frame shown once, twice, three times */

#if ENC_T41
	ctx->uInitialCpbRemovalDelay = st->uInitialRemovalDelay;
#else
	if (st->eType == AL_SLICE_I)
		ctx->uCpbRemovalDelay = 0;
#endif
	if (st->ePicStruct < sizeof(fields))
		ctx->uCpbRemovalDelay += fields[st->ePicStruct];
#if ENC_T41
	if (st->eType == AL_SLICE_I)
		ctx->uCpbRemovalDelay = 0;
#endif
}

void AL_Common_Encoder_SetHlsParam(AL_TEncChanParam *ch)
{
	if (ch->uCabacInitIdc)
		ch->uPpsParam |= AL_PPS_CABAC_INIT_PRES_FLAG;
}

void AL_Common_Encoder_SetME(int16_t hrz_p, int16_t vrt_p, int16_t hrz_b, int16_t vrt_b,
			     AL_TEncChanParam *ch)
{
	if (ch->pMeRange[1][0] < 0)
		ch->pMeRange[1][0] = hrz_p;
	if (ch->pMeRange[1][1] < 0)
		ch->pMeRange[1][1] = vrt_p;
	if (ch->pMeRange[0][0] < 0)
		ch->pMeRange[0][0] = hrz_b;
	if (ch->pMeRange[0][1] < 0)
		ch->pMeRange[0][1] = vrt_b;
}

/* a first QP from the bits per 1000 pixels */
static int initial_qp(const AL_TEncChanParam *ch, int hevc, int8_t intra_only)
{
	/* limits of QP 40 downwards */
	static const uint16_t limits[2][29] = {
		{ 33, 37, 41, 45, 51, 56, 62, 70, 76, 83, 94, 104, 114, 129, 140, 156, 176, 194,
		  215, 241, 262, 289, 321, 349, 382, 423, 458, 504, 551 },
		{ 3, 8, 11, 14, 18, 23, 28, 32, 40, 48, 56, 64, 104, 114, 129, 140, 156, 176, 194,
		  215, 241, 262, 289, 321, 349, 382, 423, 458, 504 },
	};
	const AL_TRCParam *rc = &ch->tRCParam;
	uint32_t bits = rc->uTargetBitRate / rc->uFrameRate * 1000 / (ch->uEncWidth * ch->uEncHeight);
	int i, qp = ENC_T41 ? 12 : 0;

	for (i = 0; i < 29; i++) {
		if (bits <= limits[hevc][i]) {
			qp = 40 - i;
			break;
		}
	}
	if (ch->tGopParam.uGopLength < 2)
		return qp + intra_only;
	return ch->tGopParam.eMode & AL_GOP_MODE_LOW_DELAY_P ? qp - 6 : qp;
}

/* limits of a type of slice; the chroma QP must stay in range as well */
static void set_qp_range(int16_t *min_qp, int16_t *max_qp, int cb, int cr, bool constant)
{
	int min = constant ? *min_qp : MAX(*min_qp, 10);

	*max_qp = MIN(MAX(*max_qp, min), 51 - MAX(cb, cr));
	*min_qp = MAX(min, -MIN(cb, cr));
}

/* cb, cr: QP offsets */
void AL_Common_Encoder_ComputeRCParam(int cb, int cr, int hevc, int8_t intra_only,
				      AL_TEncChanParam *ch)
{
	AL_TRCParam *rc = &ch->tRCParam;
	bool constant = rc->eRCMode == AL_RC_CONST_QP;
	int min, max;
#if ENC_T41
	int i;
#endif

	if (!constant && rc->iInitialQP < 0)
		rc->iInitialQP = initial_qp(ch, hevc, intra_only);
#if ENC_T41
	for (i = 0; i < 3; i++)
		set_qp_range(&rc->iMinQP[i], &rc->iMaxQP[i], cb, cr, constant);
	min = rc->iMinQP[AL_SLICE_I];
	max = rc->iMaxQP[AL_SLICE_I];
#else
	set_qp_range(&rc->iMinQP, &rc->iMaxQP, cb, cr, constant);
	min = rc->iMinQP;
	max = rc->iMaxQP;
#endif
	rc->iInitialQP = rc->iInitialQP < min ? min : MIN(rc->iInitialQP, max);

	if (rc->eRCMode == AL_RC_CAPPED_VBR || rc->eRCMode == AL_RC_CAPPED_QUALITY) {
		uint32_t f = ch->ePicFormat;

		rc->uMaxPelVal = MAX(AL_GET_BITDEPTH_LUMA(f), AL_GET_BITDEPTH_CHROMA(f)) == 8 ? 255 : 1023;
		rc->uNumPel = ch->uEncWidth * ch->uEncHeight;
	}
}

/* ---- state ---- */
AL_ERR AL_Encoder_GetLastError(AL_HEncoder h)
{
	AL_ERR err;

	Rtos_GetMutex(h->pCtx->hMutex);
	err = h->pCtx->eError;
	Rtos_ReleaseMutex(h->pCtx->hMutex);
	return err;
}

#if ENC_T41
static void set_error(AL_TEncCtx *ctx, AL_ERR err)
{
	Rtos_GetMutex(ctx->hMutex);
	ctx->eError = err;
	Rtos_ReleaseMutex(ctx->hMutex);
}
#endif

static void call_back(AL_TEncCtx *ctx, AL_TBuffer *stream, const AL_TBuffer *src)
{
	if (ctx->callback.func)
		ctx->callback.func(ctx->callback.userParam, stream, src, 0);
}

static void release_source(AL_TEncCtx *ctx, AL_TBuffer *src, AL_TFrameInfo *fi)
{
	int i;

	Rtos_GetMutex(ctx->hMutex);
	/* by picture: the original takes any with this source, and then releases a QP table twice */
	for (i = 0; i < ENC_MAX_SOURCE && ctx->SourceSent[i].pFI != fi; i++)
		;
	assert(i < ENC_MAX_SOURCE);
	ctx->SourceSent[i].pSrc = NULL;
	ctx->SourceSent[i].pFI = NULL;
	Rtos_ReleaseMutex(ctx->hMutex);

	AL_Buffer_Unref(src);
	if (fi->pQpTable)
		AL_Buffer_Unref(fi->pQpTable);
}

static void add_source(AL_TEncCtx *ctx, AL_TBuffer *src, AL_TFrameInfo *fi)
{
	int i;

	Rtos_GetMutex(ctx->hMutex);
	for (i = 0; i < ENC_MAX_SOURCE && ctx->SourceSent[i].pSrc; i++)
		;
	assert(i < ENC_MAX_SOURCE);
	ctx->SourceSent[i].pSrc = src;
	ctx->SourceSent[i].pFI = fi;
	Rtos_ReleaseMutex(ctx->hMutex);
}

static void release_frame_info(AL_TEncCtx *ctx, int id)
{
	AL_Fifo_Queue(&ctx->iPoolIds, (void *)(intptr_t)(id + 1), AL_NO_WAIT);
	Rtos_ReleaseSemaphore(ctx->hPendingEncodings);
}

/* ---- pictures and stream buffers ---- */
static bool is_jpeg(const AL_TEncCtx *ctx)
{
	return AL_IS_JPEG(ctx->pSettings->tChParam[0].eProfile);
}

bool AL_Encoder_PutStreamBuffer(AL_HEncoder h, AL_TBuffer *stream)
{
	AL_TEncCtx *ctx = h->pCtx;
	AL_TStreamMetaData *meta = (AL_TStreamMetaData *)AL_Buffer_GetMetaData(stream, AL_META_TYPE_STREAM);
	uint32_t offset = ENC_HEADER_SIZE;
	int id;

	assert(meta);
	assert(ctx);
	AL_StreamMetaData_ClearAllSections(meta);
	if (is_jpeg(ctx) && ctx->pStreamCtx)
		ctx = ctx->pStreamCtx;
	else if (AL_Buffer_GetSize(stream) < ENC_HEADER_SIZE)
		return false;	/* the original has already put it into its list */

	else if (is_jpeg(ctx))
		offset = 0;	/* the slice code writes the headers */

	Rtos_GetMutex(ctx->hMutex);
	id = ctx->iCurStreamSent;
	ctx->StreamSent[id] = stream;
	ctx->iCurStreamSent = (id + 1) % ENC_MAX_STREAM;
	AL_Buffer_Ref(stream);
	ctx->pScheduler->vtable->putStreamBuffer(ctx->pScheduler, ctx->hChannel, stream, id, offset);
	Rtos_ReleaseMutex(ctx->hMutex);
	return true;
}

#if ENC_T41
/* the frame of libimp may point to a picture that does not go through memory */
struct direct_frame {
	uint32_t uUnk00[8];
	uint32_t uPhysAddr;		/* 20 */
	uint32_t uUnk24[16];
	uint8_t uMode;			/* 64: 3: it does */
};
_Static_assert(offsetof(struct direct_frame, uMode) == 0x64, "direct_frame");
#define DIRECT_CHROMA	0x1000000

static void fill_addresses(AL_TEncPicBufAddrs *a, const AL_TEncCtx *ctx, const AL_TBuffer *frame,
			   const AL_TBuffer *qp_table)
{
	const struct direct_frame *direct = frame->pChunkUser[0];
	AL_TPicFormat fmt = { 0 };
	bool ok = AL_GetPicFormat(AL_PixMapBuffer_GetFourCC(frame), &fmt);

	assert(ok);
	(void)ok;
	if (direct && direct->uMode != 3)
		direct = NULL;
	memset(a, 0, sizeof(*a));
	if (qp_table) {
		a->pEP2 = AL_Buffer_GetPhysicalAddress(qp_table);
		a->pEP2_v = (uintptr_t)AL_Buffer_GetData(qp_table);
		Rtos_FlushCacheMemory(AL_Buffer_GetData(qp_table), AL_Buffer_GetSize(qp_table));
	}
	Rtos_FlushCacheMemory(AL_Buffer_GetData(frame), AL_Buffer_GetSize(frame));

	a->pSrc_Y = direct ? direct->uPhysAddr : AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_Y);
	if (fmt.eChromaOrder == AL_C_ORDER_U_V) {
		a->pSrc_U = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_U);
		a->pSrc_V = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_V);
	} else if (fmt.eChromaOrder == AL_C_ORDER_SEMIPLANAR) {
		a->pSrc_U = direct ? direct->uPhysAddr | DIRECT_CHROMA :
				     AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_UV);
	}
	if (fmt.bCompressed) {
		a->pMap_Y = direct ? direct->uPhysAddr :
				     AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_MAP_Y);
		if (fmt.eChromaOrder == AL_C_ORDER_U_V) {
			a->pMap_U = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_MAP_U);
			a->pMap_V = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_MAP_V);
		} else if (fmt.eChromaOrder == AL_C_ORDER_SEMIPLANAR) {
			a->pMap_U = direct ? direct->uPhysAddr | DIRECT_CHROMA :
					     AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_MAP_UV);
		}
	}
	a->uPitch = AL_PixMapBuffer_GetPlanePitch(frame, AL_PLANE_Y);
	a->uBitDepth = fmt.uBitDepth;
	a->uSrcFmt = AL_GET_SRC_FMT(ctx->pSettings->tChParam[0].eSrcMode);
}

static bool check_qp_table(AL_TEncCtx *ctx, const AL_TBuffer *table)
{
	const AL_TEncSettings *s = ctx->pSettings;
	const AL_TEncChanParam *ch = &s->tChParam[0];
	AL_TDimension dim = { ch->uEncWidth, ch->uEncHeight };
	uint8_t codec = AL_GET_CODEC(ch->eProfile);
	AL_ERR err;

	if (!table || !s->bDiagnostic)
		return true;
	if (AL_Buffer_GetSize(table) < AL_GetAllocSizeEP2(dim, codec, ch->uMaxCuSize))
		err = AL_ERR_QPLOAD_NOT_ENOUGH_DATA;
	else
		err = AL_QPTable_CheckValidity(AL_Buffer_GetData(table) + AL_EP2_CTRL_SIZE, dim, codec,
					       ch->iQPTableDepth, ch->uMaxCuSize, s->bDisIntra,
					       ch->eEncOptions & AL_OPT_QP_TAB_RELATIVE);
	if (err)
		set_error(ctx, err);
	return !err;
}

/* the ids of the parameter sets, and what will be written into them */
static void fill_hls_info(AL_TEncCtx *ctx, AL_TFrameInfo *fi, const AL_TEncRequestInfo *req)
{
	const AL_TEncChanParam *ch = &ctx->pSettings->tChParam[0];
	AL_HLSInfo *hls = &fi->tHLSInfo;

	hls->iCbPicQpOffset = fi->tEncInfo.iQp1Offset = ch->iCbPicQpOffset;
	hls->iCrPicQpOffset = fi->tEncInfo.iQp2Offset = ch->iCrPicQpOffset;
	hls->uSpsId = AL_GetSps(&ctx->tHeadersCtx, ch->uEncWidth, ch->uEncHeight);
	hls->uPpsId = AL_GetPps(&ctx->tHeadersCtx, hls->uSpsId, ch->iCbPicQpOffset, ch->iCrPicQpOffset);
	fi->tEncInfo.uPpsId = hls->uPpsId;
	if (req->eReqOptions & AL_OPT_UPDATE_RC_GOP_PARAMS) {
		hls->uFrameRate = req->tRCParam.uFrameRate;
		hls->uClkRatio = req->tRCParam.uClkRatio;
	}
}
#else
static bool check_qp_table(AL_TEncCtx *ctx, const AL_TBuffer *table)
{
	uint32_t mode = ctx->pSettings->eQpTableMode;

	return table || (mode != AL_QP_TABLE_RELATIVE && mode != AL_QP_TABLE_ABSOLUTE);
}

static void fill_addresses(AL_TEncPicBufAddrs *a, const AL_TEncCtx *ctx, const AL_TBuffer *frame,
			   const AL_TBuffer *qp_table)
{
	TFourCC fourcc = AL_PixMapBuffer_GetFourCC(frame);

	memset(a, 0, sizeof(*a));
	if (qp_table) {
		a->pEP2 = AL_Buffer_GetPhysicalAddress(qp_table);
		a->pEP2_v = (uintptr_t)AL_Buffer_GetData(qp_table);
	}
	a->pSrc_Y = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_Y);
	a->pSrc_UV = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_UV);
	a->uPitch = AL_PixMapBuffer_GetPlanePitch(frame, AL_PLANE_Y);
	if (AL_IsCompressed(fourcc)) {
		a->pMap_Y = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_MAP_Y);
		a->pMap_UV = AL_PixMapBuffer_GetPlanePhysicalAddress(frame, AL_PLANE_MAP_UV);
		a->uMapPitch = AL_PixMapBuffer_GetPlanePitch(frame, AL_PLANE_MAP_Y);
	}
#if ENC_T40
	a->uBitDepth = AL_GetBitDepth(fourcc);
#else
	a->uIs10bits = AL_GetBitDepth(fourcc) > 8;
#endif
	a->uSrcFmt = AL_GET_SRC_FMT(ctx->pSettings->tChParam[0].eSrcMode);
}
#endif

/* frame NULL: end of stream */
bool AL_Encoder_Process(AL_HEncoder h, AL_TBuffer *frame, AL_TBuffer *qp_table)
{
	AL_TEncCtx *ctx = h->pCtx;
	const AL_TEncSettings *s = ctx->pSettings;
	TScheduler *sched = ctx->pScheduler;
	AL_TEncPicBufAddrs addrs;
	AL_TEncRequestInfo req;
	AL_TFrameInfo *fi;
	bool ok;
	int id;

	if (!frame) {
		if (ctx->bEndOfStreamReceived)
			return false;
		ctx->bEndOfStreamReceived = true;
		return sched->vtable->encodeOneFrame(sched, ctx->hChannel, NULL, NULL, NULL);
	}
	if (ctx->bEndOfStreamReceived || !AL_SrcBuffersChecker_CanBeUsed(&ctx->tSrcBufferChecker, frame))
		return false;
	if (!check_qp_table(ctx, qp_table))
		return false;

	Rtos_GetSemaphore(ctx->hPendingEncodings, AL_WAIT_FOREVER);
	id = (intptr_t)AL_Fifo_Dequeue(&ctx->iPoolIds, AL_NO_WAIT) - 1;
	assert(id >= 0);
	ctx->iLastIdInPool = id;
	fi = &ctx->tFrameInfoPool[id];
	memset(fi, 0, sizeof(*fi));
	fi->tEncInfo.UserParam = id;
	fi->tEncInfo.iPpsQP = 26;
	if (s->bForceLoad)
		fi->tEncInfo.eEncOptions |= AL_OPT_FORCE_LOAD;
	if (s->bDisIntra)
		fi->tEncInfo.eEncOptions |= AL_OPT_DISABLE_INTRA;
	if (s->bDependentSlice)
		fi->tEncInfo.eEncOptions |= AL_OPT_DEPENDENT_SLICES;
#if ENC_T40
	if (s->tChParam[0].eEncOptions & AL_OPT_L2_CACHE)
		fi->tEncInfo.eEncOptions |= AL_OPT_USE_L2_CACHE;
#endif
	if (qp_table) {
		AL_Buffer_Ref(qp_table);
		fi->tEncInfo.eEncOptions |= AL_OPT_USE_QP_TABLE;
		fi->pQpTable = qp_table;
	}
	fill_addresses(&addrs, ctx, frame, qp_table);
	AL_Buffer_Ref(frame);
	fi->tEncInfo.SrcHandle = (uintptr_t)frame;
	add_source(ctx, frame, fi);
#if !ENC_T41
	ctx->bEncodingStarted = true;
#endif

	/* the original clears the request after the call: a setter in between was lost */
	Rtos_GetMutex(ctx->hMutex);
	req = ctx->tReqInfo;
	memset(&ctx->tReqInfo, 0, sizeof(ctx->tReqInfo));
#if ENC_T41
	fill_hls_info(ctx, fi, &req);
#endif
	Rtos_ReleaseMutex(ctx->hMutex);

	ok = sched->vtable->encodeOneFrame(sched, ctx->hChannel, &fi->tEncInfo, &req, &addrs);
	if (!ok) {
		release_source(ctx, frame, fi);
		release_frame_info(ctx, id);	/* missing in the original: it stopped after 17 failures */
	}
	return ok;
}

#if ENC_T41
static void invalidate_parts(AL_TBuffer *stream, const AL_TEncPicStatus *st)
{
	uint8_t *data = AL_Buffer_GetData(stream);
	const AL_TStreamPart *part = (const AL_TStreamPart *)(data + st->uStreamPartOffset);
	int i;

	for (i = 0; i < st->iNumParts; i++)
		Rtos_InvalidateCacheMemory(data + part[i].uOffset, part[i].uSize);
}
#endif

static void end_encoding(void *user, AL_TEncPicStatus *st, uint64_t stream_id)
{
	AL_TEncCtx *ctx = *(AL_TEncCtx **)user, *stream_ctx = ctx;
	AL_TMetaData *meta;
	AL_TBuffer *stream, *src;
	bool ok;
	int id;

	if (!st) {
		call_back(ctx, NULL, NULL);
		return;
	}
	assert(stream_id < ENC_MAX_STREAM);
	if (is_jpeg(ctx) && ctx->pStreamCtx)
		stream_ctx = ctx->pStreamCtx;
	Rtos_GetMutex(stream_ctx->hMutex);
	stream_ctx->iCurStreamRecv = (stream_ctx->iCurStreamRecv + 1) % ENC_MAX_STREAM;
	stream_ctx->eError = st->eErrorCode;
	stream = stream_ctx->StreamSent[stream_id];
	Rtos_ReleaseMutex(stream_ctx->hMutex);

	id = st->UserParam;
	ok = !AL_IS_ERROR_CODE(st->eErrorCode);
#if ENC_T41
	invalidate_parts(stream, st);
	ok |= st->eErrorCode == AL_ERR_WATCHDOG_TIMEOUT;	/* what is there is still delivered */
#elif ENC_T31
	if (!ok) {
		const AL_TEncChanParam *ch = &ctx->pSettings->tChParam[0];

		imp_log_fun(6, IMP_Log_Get_Option(), 2, "Encoder", __FILE__, __LINE__, "EndEncoding",
			    "%s(%d):errorCode = %x, eProfile = %x, uEncWidth = %d, uEncHeight = %d\n",
			    __FILE__, __LINE__, st->eErrorCode, ch->eProfile, ch->uEncWidth, ch->uEncHeight);
	}
#endif
	if (ok) {
		/* the setters write the parameter sets */
		Rtos_GetMutex(ctx->hMutex);
		ctx->encoder.updateHlsAndWriteSections(ctx, st, &ctx->tFrameInfoPool[id].tHLSInfo, stream, 0);
		Rtos_ReleaseMutex(ctx->hMutex);
	}

	meta = AL_Buffer_GetMetaData(stream, AL_META_TYPE_PICTURE);
	if (meta) {
		((AL_TPictureMetaData *)meta)->eType = st->eType;
#if !ENC_T31
		((AL_TPictureMetaData *)meta)->bSkipped = st->bSkip;
#endif
	}
	meta = AL_Buffer_GetMetaData(stream, AL_META_TYPE_STREAM);
	assert(meta);
	((AL_TStreamMetaData *)meta)->uTemporalID = st->uTempId;

	src = (AL_TBuffer *)(uintptr_t)st->SrcHandle;
	call_back(ctx, stream, src);
	if (st->bIsLastSlice) {
		release_source(ctx, src, &ctx->tFrameInfoPool[id]);
		Rtos_GetMutex(ctx->hMutex);
		ctx->iFrameCountDone++;
		Rtos_ReleaseMutex(ctx->hMutex);
		release_frame_info(ctx, id);
	}
	AL_Buffer_Unref(stream);
}

/* ---- parameters of a running encoder: valid from the next picture on ---- */
static void set_new_params(AL_TEncCtx *ctx)
{
	const AL_TEncChanParam *ch = &ctx->pSettings->tChParam[0];

	ctx->tReqInfo.eReqOptions |= AL_OPT_UPDATE_RC_GOP_PARAMS;
	ctx->encoder.generateNals(ctx, 0, true);
	ctx->tReqInfo.tRCParam = ch->tRCParam;
	ctx->tReqInfo.tGopParam = ch->tGopParam;
}

static AL_TEncChanParam *lock_params(AL_HEncoder h)
{
	Rtos_GetMutex(h->pCtx->hMutex);
	return &h->pCtx->pSettings->tChParam[0];
}

/* err 0: new parameters are set */
static bool unlock_params(AL_HEncoder h, AL_ERR err)
{
	if (err)
		h->pCtx->eError = err;
	else
		set_new_params(h->pCtx);
	Rtos_ReleaseMutex(h->pCtx->hMutex);
	return !err;
}

void AL_Encoder_NotifyUseLongTerm(AL_HEncoder h)
{
	AL_TEncChanParam *ch = lock_params(h);

	if (ch->tGopParam.bEnableLT)
		h->pCtx->tReqInfo.eReqOptions |= AL_OPT_USE_LONG_TERM;
	Rtos_ReleaseMutex(h->pCtx->hMutex);
}

bool AL_Encoder_RestartGop(AL_HEncoder h)
{
	AL_EGopCtrlMode mode = lock_params(h)->tGopParam.eMode;
	bool ok = mode != AL_GOP_MODE_ADAPTIVE && mode != AL_GOP_MODE_BYPASS;

	if (ok)
		h->pCtx->tReqInfo.eReqOptions |= AL_OPT_RESTART_GOP;
	else
		h->pCtx->eError = AL_ERR_CMD_NOT_ALLOWED;
	Rtos_ReleaseMutex(h->pCtx->hMutex);
	return ok;
}

bool AL_Encoder_SetGopLength(AL_HEncoder h, int length)
{
	AL_TGopParam *gop = &lock_params(h)->tGopParam;

	if (!(gop->eMode & AL_GOP_MODE_DEFAULT))
		return unlock_params(h, AL_ERR_CMD_NOT_ALLOWED);
	gop->uGopLength = length;
	return unlock_params(h, 0);
}

bool AL_Encoder_SetFrameRate(AL_HEncoder h, uint16_t rate, uint16_t clk_ratio)
{
	AL_TRCParam *rc = &lock_params(h)->tRCParam;

	if (rate > h->pCtx->uInitialFrameRate)
		return unlock_params(h, AL_ERR_INVALID_CMD_VALUE);
	rc->uFrameRate = rate;
	rc->uClkRatio = clk_ratio;
	return unlock_params(h, 0);
}

#if ENC_T41
/* -1: only the first picture */
bool AL_Encoder_SetFreqIDR(AL_HEncoder h, int freq)
{
	AL_TGopParam *gop = &lock_params(h)->tGopParam;

	if (!(gop->eMode & AL_GOP_MODE_DEFAULT))
		return unlock_params(h, AL_ERR_CMD_NOT_ALLOWED);
	if (freq < -1)
		return unlock_params(h, AL_ERR_INVALID_CMD_VALUE);
	gop->uFreqIDR = freq;
	return unlock_params(h, 0);
}

bool AL_Encoder_SetMaxBitRate(AL_HEncoder h, int target, int max)
{
	AL_TRCParam *rc = &lock_params(h)->tRCParam;

	if (target > max)	/* the original has already set the target */
		return unlock_params(h, AL_ERR_INVALID_CMD_VALUE);
	rc->uTargetBitRate = target;
	rc->uMaxBitRate = rc->eRCMode == AL_RC_CBR ? target : max;
	return unlock_params(h, 0);
}

/* only for an encoder that was created with such a limit */
bool AL_Encoder_SetMaxPictureSizePerFrameType(AL_HEncoder h, uint32_t size, AL_ESliceType type)
{
	AL_TRCParam *rc = &lock_params(h)->tRCParam;

	if (!rc->pMaxPictureSize[type]) {
		Rtos_ReleaseMutex(h->pCtx->hMutex);
		return false;
	}
	rc->pMaxPictureSize[type] = size;
	return unlock_params(h, 0);
}

bool AL_Encoder_SetQPBoundsPerFrameType(AL_HEncoder h, int16_t min, int16_t max, AL_ESliceType type)
{
	AL_TRCParam *rc = &lock_params(h)->tRCParam;

	rc->iMinQP[type] = min;
	rc->iMaxQP[type] = max;
	return unlock_params(h, 0);
}

bool AL_Encoder_SetQPBounds(AL_HEncoder h, int16_t min, int16_t max)
{
	AL_TRCParam *rc = &lock_params(h)->tRCParam;
	int i;

	for (i = 0; i < 3; i++) {
		rc->iMinQP[i] = min;
		rc->iMaxQP[i] = max;
	}
	return unlock_params(h, 0);
}
#else
bool AL_Encoder_SetBitRate(AL_HEncoder h, int target, int max)
{
	AL_TRCParam *rc = &lock_params(h)->tRCParam;

	rc->uTargetBitRate = target;
	if (rc->eRCMode == AL_RC_CBR)
		rc->uMaxBitRate = target;
	else if (rc->eRCMode == AL_RC_VBR || rc->eRCMode == AL_RC_CAPPED_VBR ||
		 rc->eRCMode == AL_RC_CAPPED_QUALITY)
		rc->uMaxBitRate = max;
	return unlock_params(h, 0);
}

bool AL_Encoder_GetFrameRate(AL_HEncoder h, uint16_t *rate, uint16_t *clk_ratio)
{
	const AL_TRCParam *rc = &lock_params(h)->tRCParam;

	*rate = rc->uFrameRate;
	*clk_ratio = rc->uClkRatio;
	Rtos_ReleaseMutex(h->pCtx->hMutex);
	return true;
}

bool AL_Encoder_SetQP(AL_HEncoder h, int16_t qp)
{
	const AL_TRCParam *rc = &lock_params(h)->tRCParam;
	AL_TEncCtx *ctx = h->pCtx;
	AL_ERR err = 0;

	if (rc->eRCMode != AL_RC_BYPASS && rc->eRCMode != AL_RC_CBR && rc->eRCMode != AL_RC_VBR) {
		err = AL_ERR_CMD_NOT_ALLOWED;
	} else if (qp < rc->iMinQP || qp > rc->iMaxQP) {
		err = AL_ERR_INVALID_CMD_VALUE;
	} else {
		ctx->tReqInfo.eReqOptions |= AL_OPT_SET_QP;
		ctx->tReqInfo.iQPSet = qp;
	}
	if (err)
		ctx->eError = err;
	Rtos_ReleaseMutex(ctx->hMutex);
	return !err;
}

bool AL_Encoder_SetQPBounds(AL_HEncoder h, int16_t min, int16_t max)
{
	AL_TRCParam *rc = &lock_params(h)->tRCParam;

	rc->iMinQP = min;
	rc->iMaxQP = max;
	return unlock_params(h, 0);
}

bool AL_Encoder_SetQPIPDelta(AL_HEncoder h, int16_t delta)
{
	lock_params(h)->tRCParam.uIPDelta = delta;
	return unlock_params(h, 0);
}

#if ENC_T40
bool AL_Encode_SetSei(AL_HEncoder h, uint32_t flags, uint8_t *uuid, uint8_t *data, int size, bool always)
{
	AL_TEncSettings *s = h->pCtx->pSettings;

	lock_params(h);
	s->uEnableSEI = flags;
	if (flags & AL_SEI_UDU) {
		s->pUserDataUuid = uuid;
		s->pUserData = data;
		s->iUserDataSize = size;
		s->bUserDataAlways = always;
	}
	return unlock_params(h, 0);
}

bool AL_Encode_GetSei(AL_HEncoder h, uint32_t *flags, AL_TUserDataSei *sei)
{
	const AL_TEncSettings *s = h->pCtx->pSettings;

	lock_params(h);
	*flags = s->uEnableSEI;
	if (*flags & AL_SEI_UDU) {
		sei->pUuid = s->pUserDataUuid;
		sei->pData = s->pUserData;
		sei->iSize = s->iUserDataSize;
		sei->bAlways = s->bUserDataAlways;
	} else {
		sei->pUuid = sei->pData = NULL;
		sei->iSize = 0;
		sei->bAlways = false;
	}
	Rtos_ReleaseMutex(h->pCtx->hMutex);
	return true;
}
#endif

bool AL_Encoder_GetRcParam(AL_HEncoder h, AL_TRCParam *rc)
{
	*rc = lock_params(h)->tRCParam;
	Rtos_ReleaseMutex(h->pCtx->hMutex);
	return true;
}

bool AL_Encoder_SetRcParam(AL_HEncoder h, const AL_TRCParam *rc)
{
	AL_TEncChanParam *ch = lock_params(h);

	if (rc->uFrameRate > h->pCtx->uInitialFrameRate)
		return unlock_params(h, AL_ERR_INVALID_CMD_VALUE);
	ch->tRCParam = *rc;
	return unlock_params(h, 0);
}

bool AL_Encoder_GetGopParam(AL_HEncoder h, AL_TGopParam *gop)
{
	*gop = lock_params(h)->tGopParam;
	Rtos_ReleaseMutex(h->pCtx->hMutex);
	return true;
}

/* golden reference, GDR and QP offsets of the layers stay as they were created */
bool AL_Encoder_SetGopParam(AL_HEncoder h, const AL_TGopParam *gop)
{
	AL_TGopParam *cur = &lock_params(h)->tGopParam;
	AL_TGopParam new = *gop;

	if (cur->eMode != AL_GOP_MODE_DEFAULT)
		return unlock_params(h, AL_ERR_CMD_NOT_ALLOWED);
	if (new.uNumB > h->pCtx->iInitialNumB)
		return unlock_params(h, AL_ERR_INVALID_CMD_VALUE);
	new.uFreqGoldenRef = cur->uFreqGoldenRef;
	new.eGdrMode = cur->eGdrMode;
	memcpy(new.tempDQP, cur->tempDQP, sizeof(new.tempDQP));
	*cur = new;
	return unlock_params(h, 0);
}

#endif

/* ---- creation ---- */
static void destroy_channel(AL_TEncCtx *ctx)
{
	int i;

	if (ctx->hChannel)
		ctx->pScheduler->vtable->destroyChannel(ctx->pScheduler, ctx->hChannel);

	/* what the scheduler still had */
	if (!(is_jpeg(ctx) && ctx->pStreamCtx)) {
		for (i = ctx->iCurStreamRecv; i != ctx->iCurStreamSent; i = (i + 1) % ENC_MAX_STREAM) {
			call_back(ctx, ctx->StreamSent[i], NULL);
			AL_Buffer_Unref(ctx->StreamSent[i]);
		}
	}
	for (i = 0; i < ENC_MAX_SOURCE; i++) {
		AL_TBuffer *src = ctx->SourceSent[i].pSrc;

		if (src) {
			call_back(ctx, NULL, src);
			release_source(ctx, src, ctx->SourceSent[i].pFI);
		}
	}
	Rtos_DeleteMutex(ctx->hMutex);
	Rtos_DeleteSemaphore(ctx->hPendingEncodings);
	MemDesc_Free(&ctx->tBufEP1.tMD);
	AL_Fifo_Deinit(&ctx->iPoolIds);
}

void AL_Encoder_Destroy(AL_HEncoder h)
{
	AL_TEncCtx *ctx = h->pCtx;

	if (ctx) {
		destroy_channel(ctx);
		MemDesc_Free(&ctx->tMDSettings);
		Rtos_Free(ctx);
	}
	Rtos_Free(h);
}

/* channel parameters that follow from the settings of the encoder */
static void set_channel_options(AL_TEncChanParam *ch, const AL_TEncSettings *s)
{
	AL_TGopParam *gop = &ch->tGopParam;
	bool plain = (gop->eMode & AL_GOP_MODE_DEFAULT) && !gop->uNumB;
	int golden = ch->tRCParam.uGoldenRefFrequency;

#if !ENC_T41
	ch->uWatermark[0] = 0;
	ch->uWatermark[1] = 0;
#endif
	ch->uClipHrzRange = ch->eEncOptions & AL_OPT_FORCE_MV_CLIP ? s->uClipHrzRange : 0;
	ch->uClipVrtRange = ch->eEncOptions & AL_OPT_FORCE_MV_CLIP ? s->uClipVrtRange : 0;
	if (s->eQpCtrlMode == AL_QP_CTRL_AUTO)
		ch->eEncOptions |= AL_OPT_ENABLE_AUTO_QP;
	else if (s->eQpCtrlMode == AL_QP_CTRL_ADAPTIVE_AUTO)
		ch->eEncOptions |= AL_OPT_ENABLE_AUTO_QP | AL_OPT_ADAPT_AUTO_QP;
	if (s->eQpTableMode == AL_QP_TABLE_RELATIVE)
		ch->eEncOptions |= AL_OPT_QP_TAB_RELATIVE;
	ch->eEncOptions |= AL_OPT_CUSTOM_LDA;

	if (ch->eLdaCtrlMode == AL_AUTO_LDA) {
		bool dynamic = ch->tRCParam.eRCMode == AL_RC_CONST_QP &&
			       ((plain && gop->uGopLength > 1) || gop->eMode == AL_GOP_MODE_LOW_DELAY_P);

		ch->eLdaCtrlMode = dynamic ? AL_DYNAMIC_LDA : AL_DEFAULT_LDA;
	}
	gop->uFreqGoldenRef = 0;
	if (ENC_T41 ? ch->eLdaCtrlMode == AL_DYNAMIC_LDA && ch->tRCParam.bUseGoldenRef :
		      ch->eLdaCtrlMode == AL_DYNAMIC_LDA || ch->tRCParam.bUseGoldenRef) {
		if (plain)
			gop->uFreqGoldenRef = golden < -1 ? 4 : golden;
		else if (gop->eMode == AL_GOP_MODE_LOW_DELAY_P)
			gop->uFreqGoldenRef = golden < -1 ? 5 : golden;
	}
}

static bool prepare_ep1(AL_TEncCtx *ctx, AL_TEncChanParam *ch)
{
	TBufferEP *ep1 = &ctx->tBufEP1;

	ep1->uFlags = 0;
	AL_CleanupMemory(ep1->tMD.pVirtualAddr, ep1->tMD.uSize);
	if (ch->eLdaCtrlMode == AL_LOAD_LDA) {
		if (!LoadLambdaFromFile("./Lambdas.hex", ep1))
			return false;
	} else if (ch->eLdaCtrlMode == AL_CUSTOM_LDA) {
		LoadCustomLda(ep1);
		ch->eLdaCtrlMode = AL_LOAD_LDA;
	}
	ctx->encoder.preprocessEp1(ctx, ep1);
	return true;
}

static AL_ERR create_channel(AL_TEncCtx *ctx, TScheduler *sched, AL_TAllocator *a,
			     const AL_TEncSettings *s)
{
	AL_TEncChanParam *ch = &ctx->pSettings->tChParam[0];
	AL_TISchedulerCallBacks cb = { end_encoding, &ctx->callback_user_param };
#if ENC_T41
	uint32_t ep1_size;
#else
	uint32_t ep1_size = AL_GetAllocSizeEP1();
#endif
	intptr_t i;
	AL_ERR err;

	assert(s->NumLayer > 0);
	if (s->NumLayer > MAX_NUM_LAYER || !ctx->encoder.configureChannel)
		return AL_ERROR;
	*ctx->pSettings = *s;
	set_channel_options(ch, s);

	ctx->pScheduler = sched;
#if ENC_T41
	ep1_size = AL_GetAllocSizeEP1(AL_GET_CODEC(ch->eProfile));
#endif
	if (!MemDesc_AllocNamed(&ctx->tBufEP1.tMD, a, ep1_size, "ep1"))
		return AL_ERR_NO_MEMORY;
	AL_SrcBuffersChecker_Init(&ctx->tSrcBufferChecker, ch);
	ctx->uInitialCpbRemovalDelay = ch->tRCParam.uInitialRemDelay;
	ctx->hMutex = Rtos_CreateMutex();
	ctx->hPendingEncodings = Rtos_CreateSemaphore(ENC_MAX_PENDING);
	if (!ctx->hPendingEncodings || !AL_Fifo_Init(&ctx->iPoolIds, ENC_MAX_FRAME))
		return AL_ERR_NO_MEMORY;
	for (i = 1; i <= ENC_MAX_FRAME; i++)
		AL_Fifo_Queue(&ctx->iPoolIds, (void *)i, AL_NO_WAIT);

	ctx->encoder.configureChannel(ctx, ch, s);
	ctx->callback_user_param.pCtx = ctx;
	ctx->callback_user_param.iLayer = 0;
	ctx->encoder.generateNals(ctx, 0, true);	/* for the scaling lists */
	if (!prepare_ep1(ctx, ch))
		return AL_ERROR;

	err = sched->vtable->createChannel(&ctx->hChannel, sched, &ctx->tMDChParam, &ctx->tBufEP1.tMD,
#if ENC_T41
					   NULL,
#endif
					   &cb);
	if (AL_IS_ERROR_CODE(err))
		return err;
	/* the scheduler has filled in the number of references */
	ctx->iNumRef = (ch->uPpsParam & AL_PPS_NUM_ACT_REF_L0) >> 4;
#if ENC_T41
	if (AL_IS_AVC(ch->eProfile))
		ctx->iNumRef = AL_AVC_IS_INTRA(ch->eProfile) ? 0 : AL_DPBConstraint_GetMaxDPBSize(ch);
#endif
	ctx->encoder.generateNals(ctx, 0, true);
	ctx->iInitialNumB = ch->tGopParam.uNumB;
	ctx->uInitialFrameRate = ch->tRCParam.uFrameRate;
	return err;
}

#if ENC_T41
static bool initialized;

AL_ERR AL_Lib_Encoder_Init(int arch)
{
	if (arch != 0)
		return AL_ERROR;
	initialized = true;
	return AL_SUCCESS;
}

void AL_Lib_Encoder_DeInit(void)
{
	initialized = false;
}
#endif

AL_ERR AL_Encoder_Create(AL_HEncoder *out, TScheduler *sched, AL_TAllocator *a,
			 const AL_TEncSettings *s, AL_CB_EndEncoding cb)
{
	AL_HEncoder h;
	AL_TEncCtx *ctx;
	AL_ERR err = AL_ERR_NO_MEMORY;

	*out = NULL;
	if (!s)
		return AL_ERROR;
#if ENC_T41
	if (!initialized)
		return AL_ERROR;
#endif
	h = Rtos_Malloc(sizeof(*h));
	if (!h)
		return AL_ERR_NO_MEMORY;
	h->pCtx = ctx = Rtos_Malloc(sizeof(*ctx));
	if (!ctx)
		goto fail;
	Rtos_Memset(ctx, 0, sizeof(*ctx));
	if (!MemDesc_Alloc(&ctx->tMDSettings, a, sizeof(*ctx->pSettings))) {
		Rtos_Free(ctx);
		h->pCtx = NULL;
		goto fail;
	}
	ctx->pSettings = (AL_TEncSettings *)ctx->tMDSettings.pVirtualAddr;
	Rtos_Memset(ctx->pSettings, 0, sizeof(*ctx->pSettings));
	ctx->tMDChParam = ctx->tMDSettings;
#if ENC_T41
	ctx->tHeadersCtx.iPrevSps = MAX_SPS_IDS - 1;	/* the next one is 0 */
	ctx->tHeadersCtx.iPrevPps = MAX_PPS_IDS - 1;
	ctx->tHeadersCtx.ppsCtx[MAX_PPS_IDS - 1].uSpsId = 0xff;
#endif

	if (AL_IS_AVC(s->tChParam[0].eProfile))
		AL_CreateAvcEncoder(&ctx->encoder);
	else if (AL_IS_HEVC(s->tChParam[0].eProfile))
		AL_CreateHevcEncoder(&ctx->encoder);
	else if (AL_IS_JPEG(s->tChParam[0].eProfile))
		AL_CreateJpegEncoder(&ctx->encoder);
	err = create_channel(ctx, sched, a, s);
	if (AL_IS_ERROR_CODE(err))
		goto fail;
	ctx->callback = cb;
	*out = h;
	return err;
fail:
	AL_Encoder_Destroy(h);
	return err;
}

const char *AL_Encoder_ErrorToString(AL_ERR err)
{
	switch (err) {
	case AL_SUCCESS: return "Success";
	case AL_WARN_LCU_OVERFLOW: return "Warning some LCU exceed the maximum allowed bits";
	case AL_WARN_NUM_SLICES_ADJUSTED: return "Warning num slices have been adjusted";
	case AL_ERR_NO_MEMORY:
		return "Memory shortage detected (DMA, embedded memory or virtual memory)";
	case AL_ERR_STREAM_OVERFLOW: return "Stream Error: Stream overflow";
	case AL_ERR_TOO_MANY_SLICES: return "Stream Error: Too many slices";
	case AL_ERR_CHAN_CREATION_NO_CHANNEL_AVAILABLE:
		return "Channel creation failed, no channel available";
	case AL_ERR_CHAN_CREATION_RESOURCE_UNAVAILABLE:
		return "Channel creation failed, processing power of the available cores insufficient";
	case AL_ERR_CHAN_CREATION_LOAD_DISTRIBUTION:
		return "Channel creation failed, couldn't spread the load on enough cores";
	case AL_ERR_REQUEST_MALFORMED: return "Channel creation failed, request was malformed";
	case AL_ERR_INTERM_OVERFLOW: return "Intermediate buffer overflow";
#if ENC_T41
	case AL_ERR_WATCHDOG_TIMEOUT: return "Watchdog timeout";
	default: return "#############Unknown error#############";
#else
	default: return "Unknown error";
#endif
	}
}
