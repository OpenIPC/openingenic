// SPDX-License-Identifier: MIT
/* End of a picture: status of the core, list of the stream parts, rate control, release of the buffers */
#include "sched.h"
#include "avpu_cmd.h"

enum { MV_HEADER = 0x100, MIN_FILLER = 8, EP3_STATE = offsetof(struct hwrc_tables, status) };

/* ---------------------------------------------------------------- parts of the stream */
static AL_TStreamPart *part_list(const AL_TEncRequest *req)
{
	const AL_TStreamInfo *stream = req->tAddrs.pStream;

	return (AL_TStreamPart *)(stream->pVirt + stream->iStreamPartOffset);
}

static void add_part(AL_TEncRequest *req, uint32_t offset, uint32_t size)
{
	AL_TStreamPart *part = &part_list(req)[req->tStatus.iNumParts++];

	part->uOffset = offset;
	part->uSize = size;
	part->iUnk08 = req->tSlice.uNut;
	part->iUnk0c = req->tSlice.eType;
}

/* HEVC with entropy_coding_sync: every row of LCUs is a part of its own; the core left a table of their sizes */
static void add_row_parts(struct channel *ch, AL_TEncRequest *req, int slice, int header)
{
	const AL_TSliceParam *s = &req->tSlice;
	const uint32_t *size = (const uint32_t *)(req->tAddrs.pWPP_v + GetWPPOffset(slice_view(ch), s, 0, slice));
	uint32_t offset = req->tAddrs.pStream->iOffset;
	int row, num_rows = (s->uLastLCU - s->uFirstLCU) / s->uLcuWidth + 1;

	for (row = 0; row < num_rows; row++) {
		add_part(req, offset - (row ? 0 : header), size[row] + (row ? 0 : header));
		offset += size[row];
	}
}

/* Adds one slice to the status of the picture; returns its bytes with the header. */
static int output_slice(struct channel *ch, AL_TEncRequest *req, int slice, AL_TEncSliceStatus *total)
{
	const uint32_t *rec = req->pCmd[0] + slice * AVPU_CMD_WORDS;
	AL_TStreamInfo *stream = req->tAddrs.pStream;
	AL_TSliceParam *s = &req->tSlice;
	AL_TEncSliceStatus sum, st;
	int header = 0;

	InitSliceStatus(&sum);
	InitSliceStatus(&st);
#if ENC_T41
	InvalidateStatusMemory(req->pCmd[0] + slice * AVPU_CMD_WORDS);
	GetSliceParameters(rec, s);
	stream->iOffset = rec[0x8c];
#else
	CmdRegsEnc1ToSliceParam(rec, s CORE_KIND);
	stream->iOffset = cmd_get(rec, CMD_STREAM_OFFSET);
#endif
	EncodingStatusRegsToSliceStatus(rec, &st);
	MergeEncodingStatus(&sum, &st);
	EntropyStatusRegsToSliceStatus(rec, &st, cmd_get(rec, CMD_STREAM_AVAIL));
	MergeEntropyStatus(&sum, &st);
	MergeEncodingStatus(total, &sum);
	MergeEntropyStatus(total, &sum);

	if (is_avc(ch) && ENC_T41)
		header = GenerateAvcSliceHeader(slice_view(ch), req, s, &req->tAddrs, stream->iOffset, false);
	else if (is_avc(ch))
		header = cmd_get(rec, CMD2_HEADER_SIZE);
	else
		header = GenerateHevcSliceHeader(slice_view(ch), req, s, &req->tAddrs, &st, stream->iOffset, slice);
	if (!is_avc(ch) && s->bWpp)
		add_row_parts(ch, req, slice, header);
	else
		add_part(req, stream->iOffset - header, sum.uNumBytes + header);
	return sum.uNumBytes + header;
}

/* H.264 and H.265 7.4.1: three bytes 0, 0, 0..3 must not follow one another */
int copy_escaped(uint8_t *out, const uint8_t *in, int size)
{
	int i, zeros = 0, n = 0;

	for (i = 0; i < size; i++) {
		if (zeros == 2 && in[i] <= 3) {
			out[n++] = 3;
			zeros = 0;
		}
		out[n++] = in[i];
		zeros = in[i] ? 0 : zeros + 1;
	}
	return n;
}

#if ENC_T41
/* The skipped picture written at creation takes the place of what the core made: one slice per row of tiles. */
static int output_skipped(struct channel *ch, AL_TEncRequest *req, AL_TEncSliceStatus *st)
{
	AL_TStreamInfo *stream = req->tAddrs.pStream;
	AL_TSliceParam *s = &req->tSlice;
	int num_lcu = s->uLcuWidth * s->uLcuHeight, data = 0, bytes = 0, i;

	req->tStatus.uNumClmn = req->tStatus.uNumRow = 1;
	req->tStatus.eType = AL_SLICE_P;
	req->tStatus.iNumParts = 0;
	for (i = 0; i < ch->skip.iNumSlices; i++) {
		const AL_TSkippedSlice *slice = &ch->skip.tSkippedSlice[i];
		AL_TEncSliceStatus tile = { 0 };
		int header, n;

		n = copy_escaped(stream->pVirt + stream->iOffset, ch->skip.pData + slice->uOffset, slice->uSize);
		tile.uNumBytes = n;
		s->uFirstLCU = s->uTileFirstLCU = 0;
		if (is_avc(ch))
			header = GenerateAvcSliceHeader(slice_view(ch), req, s, &req->tAddrs, stream->iOffset, false);
		else
			header = GenerateHevcSliceHeader(slice_view(ch), req, s, &req->tAddrs, &tile, stream->iOffset,
							 i);
		add_part(req, stream->iOffset - header, header + n);
		stream->iOffset += (n + 31 + 32) / 32 * 32;
		data += n;
		bytes += header + n;
	}
	st->uNumLCUs = st->uNumSkip = num_lcu;
	st->uNumBytes = data;
	st->uNumBins = ch->skip.iNumBins;
	st->uUnk14 = st->uUnk18 = 0;
	st->uNumIntra = st->uNumCU8x8 = 0;
	st->uNumCU16x16 = is_avc(ch) ? num_lcu : 0;
	st->uNumCU32x32 = is_avc(ch) ? 0 : num_lcu;
	return bytes;
}
#else
/* The skipped picture written at creation takes the place of what the core made. */
static int output_skipped(struct channel *ch, AL_TEncRequest *req, AL_TEncSliceStatus *st)
{
	const AL_TStreamInfo *stream = req->tAddrs.pStream;
	AL_TSliceParam *s = &req->tSlice;
	int num_lcu = s->uLcuWidth * s->uLcuHeight, header, n;

	n = copy_escaped(stream->pVirt + stream->iOffset, ch->skip.pData, (ch->skip.iNumBits + 7) / 8);
	if (is_avc(ch)) {
		header = GenerateAvcSliceHeader(slice_view(ch), req, s, &req->tAddrs, stream->iOffset, false);
	} else {
		AL_TEncSliceStatus tile = { .uNumBytes = n };

		header = GenerateHevcSliceHeader(slice_view(ch), req, s, &req->tAddrs, &tile, stream->iOffset, 0);
	}
	req->tStatus.uNumClmn = 1;
	req->tStatus.uNumRow = is_avc(ch) ? 1 : ch->p.uNumSlices;
	req->tStatus.eType = AL_SLICE_P;
	req->tStatus.iNumParts = 0;
	add_part(req, stream->iOffset - header, header + n);

	st->uNumLCUs = st->uNumSkip = num_lcu;
	st->uNumBytes = n;
	st->uNumBins = ch->skip.iNumBins;
	st->uUnk14 = st->uUnk18 = 0;
	st->uNumIntra = st->uNumCU8x8 = 0;
	st->uNumCU16x16 = is_avc(ch) ? num_lcu : 0;
	st->uNumCU32x32 = is_avc(ch) ? 0 : num_lcu;
	return header + n;
}
#endif

/* ---------------------------------------------------------------- buffers */
void chan_release_refs(struct channel *ch, AL_TEncRequest *req)
{
	int i;

	for (i = 0; i < 2; i++)
		if (req->tAddrs.tRef[i].pY)
			ref_mngr_release(&ch->ref, req->uRefIdx[i]);
	if (req->tAddrs.pColocMV)
		ref_mngr_release(&ch->ref, req->uColocIdx);
}

static void release_buffers(struct channel *ch, AL_TEncRequest *req)
{
	if (!is_jpeg(ch)) {
		chan_release_refs(ch, req);
		Rtos_GetMutex(ch->ref.mutex);
		dpb_push(&ch->ref.dpb, &req->tPicInfo, req->uRecIdx);
#if ENC_T41
		if (ch->ref.ring)
			ref_mngr_next_place(&ch->ref);
#endif
		Rtos_ReleaseMutex(ch->ref.mutex);
		ref_mngr_release(&ch->ref, req->uRecIdx);
	}
	src_end(&ch->src, req->tPicInfo.uSrcOrder);
	interm_release(&ch->interm, req->hInterm, false);
}

/* ---------------------------------------------------------------- rate control */
static int check_compliance(struct channel *ch, const AL_TEncRequest *req, const AL_TEncSliceStatus *st, int bytes)
{
	int result = 0;

	Rtos_GetMutex(ch->rc.mutex);
#if ENC_T41
	/* an IDR and a skipped picture cannot be skipped */
	rc_call(&ch->rc)->CheckCompliance(rc_self(&ch->rc), &req->tPicInfo, bytes * 8, !req->tStatus.bSkip &&
					  !(req->tPicInfo.uFlags & AL_PICT_INFO_IS_IDR), &result);
#else
	rc_call(&ch->rc)->CheckCompliance(rc_self(&ch->rc), &req->tPicInfo, st, bytes * 8, &result);
#endif
#if !ENC_T31
	rc_call(&ch->rc)->Learn(rc_self(&ch->rc), &req->tPicInfo, st, bytes * 8, &result);
#endif
	Rtos_ReleaseMutex(ch->rc.mutex);
	return result;
}

/* The picture is too big for the stream buffer model: code it as a copy of its reference. */
static int replace_by_skipped(struct channel *ch, AL_TEncRequest *req, AL_TEncSliceStatus *st)
{
	uint8_t rec = req->uRecIdx;

	req->tStatus.bSkip = true;
	src_set_used(&ch->src, req->tPicInfo.uSrcOrder, false);
	chan_release_refs(ch, req);
	Rtos_GetMutex(ch->gop.mutex);
	ch->gop.MakeRepeat(&ch->gop, &req->tPicInfo);
	Rtos_ReleaseMutex(ch->gop.mutex);
	src_set_used(&ch->src, req->tPicInfo.uSrcOrder, true);
	chan_fill_slice(ch, req);
	chan_set_source(ch, req);
	chan_set_references(ch, req);
	chan_set_ref_buffers(ch, req, rec);
	/* its reconstruction is that reference */
	ref_mngr_acquire(&ch->ref, req->uRefIdx[0]);
	req->uRecIdx = req->uRefIdx[0];
	ref_mngr_release(&ch->ref, rec);
	return output_skipped(ch, req, st);
}

static void update_rate_ctrl(struct channel *ch, AL_TEncRequest *req, AL_TEncSliceStatus *st, int bytes)
{
	int result = 0;

#if ENC_T41
	Rtos_GetMutex(ch->rc.mutex);
	rc_call(&ch->rc)->GetRemovalDelay(rc_self(&ch->rc), (int *)&req->tStatus.uInitialRemovalDelay);
	Rtos_ReleaseMutex(ch->rc.mutex);
#endif
	if (req->tPicInfo.eType != AL_SLICE_SKIP) {
		result = check_compliance(ch, req, st, bytes);
		if (result < 0 && ch->skip.pData && ch->p.tRCParam.eOptions & AL_RC_OPT_ENABLE_SKIP &&
		    !ch->first_pic && !(req->tPicInfo.uFlags & AL_PICT_INFO_IS_IDR)) {
			bytes = replace_by_skipped(ch, req, st);
			result = check_compliance(ch, req, st, bytes);
		}
	}
	if (result > 0)
		req->tStatus.iFiller = result > MIN_FILLER ? result : MIN_FILLER;
	ch->first_pic = false;
	Rtos_GetMutex(ch->rc.mutex);
	rc_call(&ch->rc)->Update(rc_self(&ch->rc), &req->tPicInfo, st, bytes * 8, req->tStatus.bSkip,
				 req->tStatus.iFiller * 8);
	Rtos_ReleaseMutex(ch->rc.mutex);
}

/* more intra blocks than a third of the others: the hardware rate control starts anew */
static bool looks_new(const AL_TEncSliceStatus *st)
{
	uint32_t blocks = st->uNumCU8x8 + st->uNumCU16x16 * 4 + st->uNumCU32x32 * 16 + st->uNumCU64x64 * 64;

	return blocks / 3 < st->uNumIntra;
}

static void terminate_picture(struct channel *ch, AL_TEncRequest *req, AL_TEncSliceStatus *st, int bytes)
{
	AL_TSliceParam *s = &req->tSlice;
	AL_VADDR mv_out = req->tStreams[0].pMVOut;

	Rtos_GetMutex(ch->mutex);
	ch->num_coded++;
	req->tStatus.iQP = st->iSliceQP = s->iSliceQP;
	req->tStatus.uCuQpDeltaDepth = s->uCuQpDeltaDepth;
#if ENC_T41
	req->tStatus.bDisLoopFilter = s->bDisableLF;
	req->tStatus.iBetaOffset = s->iBetaOffset;
	req->tStatus.iTcOffset = s->iTcOffset;
	req->tStatus.bTemporalMVP = s->bTemporalMvp;
	req->tStatus.iPOC = req->tPicInfo.iPOC;
#endif
	update_rate_ctrl(ch, req, st, bytes);
	if (mv_out) {
		if (req->tAddrs.pMV_v)
			Rtos_Memcpy(mv_out, req->tAddrs.pMV_v + MV_HEADER, ch->ref.mv_size - MV_HEADER);
		AL_RateCtrl_ExtractStatistics(st, &req->tStatus.tRateCtrlStats);
	}
	Rtos_GetMutex(ch->gop.mutex);
#if ENC_T41
	ch->gop.UpdateStats(&ch->gop, &req->tPicInfo, st);
#else
	ch->gop.UpdateStats(&ch->gop, req->tStatus.bSkip, &req->tPicInfo, st);
#endif
	Rtos_ReleaseMutex(ch->gop.mutex);
	Rtos_GetMutex(ch->gop.mutex);
	ch->gop.Advance(&ch->gop, &req->tPicInfo);
	Rtos_ReleaseMutex(ch->gop.mutex);
	if (s->bHwRateCtrl)
		ch->scene_change = s->eType != AL_SLICE_I && looks_new(st);
	Rtos_ReleaseMutex(ch->mutex);
}

/* ---------------------------------------------------------------- interrupt */
static void fill_status(const struct channel *ch, AL_TEncRequest *req)
{
	const AL_TPictureInfo *pic = &req->tPicInfo;
	AL_TEncPicStatus *st = &req->tStatus;

	st->UserParam = req->tEncInfo.UserParam;
	st->SrcHandle = req->tEncInfo.SrcHandle;
	st->eErrorCode = AL_SUCCESS;
	st->uDpbOutputDelay = pic->uDpbOutputDelay;
	st->eType = pic->eType;
	st->ePicStruct = pic->ePicStruct;
	st->bIsIDR = pic->uFlags & AL_PICT_INFO_IS_IDR;
	st->bIsFirstSlice = st->bIsLastSlice = true;
	st->iRecoveryCnt = pic->iRecoveryCnt;
	st->iPpsQP = req->tEncInfo.iPpsQP;
	st->uStreamPartOffset = req->tAddrs.pStream->iStreamPartOffset;
	st->uTempId = pic->uTempId;
#if ENC_T41
	st->uEncWidth = ch->p.uEncWidth;
	st->uEncHeight = ch->p.uEncHeight;
#endif
}

static void end_jpeg(struct channel *ch, AL_TEncRequest *req, AL_TEncSliceStatus *st)
{
	AL_TStreamPart *part = part_list(req);

#if !ENC_T41
	AL_EncCore_TurnOffRAM(ch->core, 1, 1, 0, 0);
#endif
	fill_status(ch, req);
	AL_EncCore_ReadStatusRegsJpeg(ch->core, st);
	req->tStatus.iNumParts = 1;
	part->uOffset = req->tAddrs.pStream->iOffset;
	part->uSize = st->uNumBytes;
	part->iUnk08 = part->iUnk0c = -1;
	if (st->bBufOverflow)
		req->tStatus.eErrorCode = AL_ERR_STREAM_OVERFLOW;
	Rtos_GetMutex(ch->gop.mutex);
	ch->gop.Advance(&ch->gop, &req->tPicInfo);
	Rtos_ReleaseMutex(ch->gop.mutex);
}

static void end_video(struct channel *ch, AL_TEncRequest *req, AL_TEncSliceStatus *st)
{
	int i, bytes = 0;

	Rtos_GetMutex(ch->mutex);
	if (req->tPicInfo.uFlags & AL_PICT_INFO_IS_IDR)
		ch->idr_pic_id ^= 1;
#if !ENC_T41
	AL_EncCore_TurnOffRAM(ch->core, 0, 1, 0, 0);
#endif
	fill_status(ch, req);
	if (req->tAddrs.pEP3_v)
		memcpy(&ch->ep3_state, req->tAddrs.pEP3_v + EP3_STATE, sizeof(ch->ep3_state));
#if !ENC_T41
	if (req->tSlice.bWpp)
		AL_EncCore_ResetWPPCore0(ch->core);
#endif
	AL_EncCore_DisableEnc1Interrupt(ch->core);
	Rtos_ReleaseMutex(ch->mutex);

	InitSliceStatus(st);
	req->tStatus.uNumClmn = req->tStatus.uNumRow = 1;
	for (i = 0; i < ch->p.uNumSlices; i++)
		bytes += output_slice(ch, req, i, st);
	if (req->tSlice.bAutoQpStat)
		req->tStatus.uSumCplx = st->uSumCplx;
#if ENC_T41
	ch->last_cplx = st->uSumCplx;
#endif
	if (st->bIntermOverflow)
		req->tStatus.eErrorCode = AL_ERR_INTERM_OVERFLOW;
	else if (st->bBufOverflow)
		req->tStatus.eErrorCode = AL_ERR_STREAM_OVERFLOW;
	else if (st->bLcuOverflow)
		req->tStatus.eErrorCode = AL_WARN_LCU_OVERFLOW;
	terminate_picture(ch, req, st, bytes);
}

/*
 * An interrupt without a picture under way changes nothing; for JPEG the original went on with a NULL request.
 */
bool chan_end_encoding(struct channel *ch)
{
	AL_TEncRequest *req = &ch->req;
#if ENC_T31
	const int jpeg_qp = ch->p.tRCParam.iInitialQP;
	const bool jpeg = is_jpeg(ch);
	struct enc_frame *frame;
#endif
	struct finished *f;
	AL_TEncSliceStatus st;

	Rtos_GetMutex(ch->mutex);
	if (ch->state != REQ_RUNNING) {
		Rtos_ReleaseMutex(ch->mutex);
		return false;
	}
	ch->state = REQ_ENDING;
	Rtos_ReleaseMutex(ch->mutex);

#if !ENC_T31
	hook_core_end(hook_frame(req->tEncInfo.SrcHandle));
#endif
	if (is_jpeg(ch))
		end_jpeg(ch, req, &st);
	else
		end_video(ch, req, &st);
	release_buffers(ch, req);
#if ENC_T31
	frame = hook_frame(req->tStatus.SrcHandle);
#endif

	Rtos_GetMutex(ch->mutex);
	f = &ch->finished[(ch->finished_first + ch->num_finished++) % MAX_FINISHED];
	f->eos = false;
	f->status = req->tStatus;
	f->stream_user = req->tStreams[0].uUserPtr;
	ch->num_ended++;
	ch->state = REQ_NONE;
	Rtos_ReleaseMutex(ch->mutex);

	/* from here on the channel may be removed */
	ch->cb.core_done(ch->cb.sched, ch->core0);
#if ENC_T31
	if (jpeg)
		hook_jpeg_end(frame, &st, jpeg_qp);
	else
		hook_video_end(frame, &st);
#endif
	return true;
}
