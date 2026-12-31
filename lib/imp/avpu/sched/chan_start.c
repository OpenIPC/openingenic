// SPDX-License-Identifier: MIT
/* Start of a picture: which one, its references and buffers, the records for the core */
#include "sched.h"
#include "avpu_cmd.h"

#if !ENC_T41
int AL_GetEncoderFbcMapSize(int chroma, int width, int height, int align);
#else
uint32_t GetAllocSize_StreamPart(uint32_t profile, int cores, int slices, bool by_size);
#endif

enum {
	MV_OWN_POC = 0x84,	/* POCs of the references of the picture the vectors belong to */
	EP3_STATE = offsetof(struct hwrc_tables, status),
};

#define GOP_CALL(ch, call) do {				\
	Rtos_GetMutex((ch)->gop.mutex);			\
	call;						\
	Rtos_ReleaseMutex((ch)->gop.mutex);		\
} while (0)

static bool is_ring_channel(const struct channel *ch)
{
	return ENC_T41 && ch->p.eEncOptions & AL_OPT_MMA;
}

/* ---------------------------------------------------------------- choice of the picture */
void chan_set_references(struct channel *ch, AL_TEncRequest *req)
{
	struct avail_refs avail;
#if ENC_T41
	struct ref_pic_set *set = (struct ref_pic_set *)req->uGopRefs;

	_Static_assert(sizeof(*set) <= sizeof(req->uGopRefs), "room for the references");
#else
	struct ref_pic_set room, *set = &room;

	memset(&room, 0, sizeof(room));
#endif
	Rtos_GetMutex(ch->ref.mutex);
	dpb_avail_refs(&ch->ref.dpb, &req->tPicInfo, &avail);
	Rtos_ReleaseMutex(ch->ref.mutex);
	GOP_CALL(ch, ch->gop.GetReferences(&ch->gop, &req->tPicInfo, &avail, (struct pic_refs *)&req->tRefInfo,
					   set));
#if ENC_T41
	req->uNumRef = set->before.n + set->long_term.n;
#else
	req->tRefInfo.uNumRefTotal = set->before.n + set->long_term.n;
#endif
	Rtos_GetMutex(ch->ref.mutex);
	if (is_avc(ch))
		req->tRefInfo.uMMCO = dpb_check_mmco(&ch->ref.dpb, &req->tPicInfo, set);
	else if (!is_ring_channel(ch))
		dpb_update_hevc(&ch->ref.dpb, set);
	Rtos_ReleaseMutex(ch->ref.mutex);
}

static void apply_commands(struct channel *ch, const AL_TEncRequestInfo *cmd, int num_waiting)
{
	chan_apply_params(ch, cmd);
	chan_apply_gop(ch, cmd, num_waiting);
}

/*
 * The GOP manager names the source picture it wants next. Until that one is here it is told of more, together with
 * the commands that came with them.
 */
static bool choose_picture(struct channel *ch)
{
	AL_TPictureInfo *pic = &ch->req.tPicInfo;
	const struct src_entry *src;

	if (src_eos_next(&ch->src) && !src_num_waiting(&ch->src)) {
		ch->eos = true;
		ch->num_pending--;
		return false;
	}
	GOP_CALL(ch, ch->gop.NextPicture(&ch->gop, pic));
	do {
		const AL_TEncRequestInfo *cmd;
		bool eos;
		int n;

		if (src_all_seen(&ch->src))
			return false;
		n = src_num_waiting(&ch->src);
		eos = src_eos_next(&ch->src);
		cmd = src_next(&ch->src);
		if (cmd)
			apply_commands(ch, cmd, n);
		if (eos)
			GOP_CALL(ch, ch->gop.RestartGop(&ch->gop, n));
		GOP_CALL(ch, ch->gop.NextPicture(&ch->gop, pic));
	} while (!src_is_ready(&ch->src, pic->uSrcOrder));

	src = src_find(&ch->src, pic->uSrcOrder);
	src_set_used(&ch->src, pic->uSrcOrder, true);
	if (!ENC_T41 && pic->eType == AL_SLICE_I && ch->p.tGopParam.bLTRC)
		GOP_CALL(ch, ch->gop.MarkLongTerm(&ch->gop));
	chan_apply_pict(ch, &src->cmd, pic);
	GOP_CALL(ch, ch->gop.MarkPicture(&ch->gop, pic));
	if (!is_jpeg(ch))
		chan_set_references(ch, &ch->req);
	return true;
}

/* ---------------------------------------------------------------- buffers */
void chan_set_source(struct channel *ch, AL_TEncRequest *req)
{
	const struct src_entry *e = src_find(&ch->src, req->tPicInfo.uSrcOrder);
	AL_TEncPicBufAddrs *a = &req->tAddrs.tSrc;
	AL_PADDR qp_table = a->pEP2;
	uint64_t qp_table_v = a->pEP2_v;

	if (!e)
		return;
	*a = e->addrs;
	a->pEP2 = qp_table;
	a->pEP2_v = qp_table_v;
	req->tEncInfo = e->info;
}

/* A list of the parts of the stream goes to the end of its buffer. */
static bool take_stream(struct channel *ch, AL_TStreamInfo *s)
{
#if !ENC_T41
	int parts = ch->p.uNumSlices > lcu_height(&ch->p) ? ch->p.uNumSlices : lcu_height(&ch->p);
#endif
	struct stream_buf b;
	int list;

	_Static_assert(sizeof(AL_TStreamPart) == 16, "an entry of the list");
	if (!stream_get(is_jpeg(ch) && ch->shared_streams ? ch->shared_streams : ch->streams, &b))
		return false;
#if ENC_T41
	list = GetAllocSize_StreamPart(ch->p.eProfile, 1, ch->p.uNumSlices, false);
#else
	list = ((parts + 16) * (int)sizeof(AL_TStreamPart) + 127) & ~127;
#endif
	s->uUserPtr = b.user;
	s->pVirt = b.virt;
	s->pPhys = b.phys;
	s->iMaxSize = b.size - list;
	s->iStreamPartOffset = s->iMaxSize;
	s->iOffset = b.offset;
#if !ENC_T41
	s->iFirstOffset = b.offset;
#endif
	s->pMVOut = b.mv_out;
	assert(s->iStreamPartOffset % 4 == 0 && s->iOffset < s->iStreamPartOffset);
	return true;
}

static uint8_t acquire_ref(struct channel *ch, int32_t poc)
{
	uint8_t id = dpb_find_buf(&ch->ref.dpb, poc);

	ref_mngr_acquire(&ch->ref, id);
	return id;
}

void chan_set_ref_buffers(struct channel *ch, AL_TEncRequest *req, uint8_t rec)
{
	AL_TPicBufAddrs *a = &req->tAddrs;
	AL_TRefInfo *info = &req->tRefInfo;
	int i;

	Rtos_GetMutex(ch->ref.mutex);
	req->uRecIdx = rec;
	ref_mngr_fill_rec(&ch->ref, rec, a);
	a->pMV = ref_mngr_mv_addr(&ch->ref, rec, true, &a->pMV_v);
	ref_mngr_ref_info(&ch->ref, &req->tPicInfo, info, (int32_t *)a->pMV_v);
	for (i = 0; i < 2; i++) {
		req->uRefIdx[i] = acquire_ref(ch, info->tRef[i].iPOC);
#if ENC_T41
		ref_mngr_frame_addrs(&ch->ref, req->uRefIdx[i], false, &a->tRef[i]);
#else
		ref_mngr_frame_addrs(&ch->ref, req->uRefIdx[i], &a->tRef[i].pY, &a->tRef[i].pUV);
#endif
	}
	req->uColocIdx = acquire_ref(ch, info->iColocPOC);
	a->pColocMV = ref_mngr_mv_addr(&ch->ref, req->uColocIdx, false, NULL);
	Rtos_ReleaseMutex(ch->ref.mutex);

#if !ENC_T41
	if (ch->p.eEncOptions & AL_OPT_COMPRESS) {
		int map_y = AL_GetEncoderFbcMapSize(AL_CHROMA_4_0_0, ch->p.uEncWidth, ch->p.uEncHeight,
						    is_avc(ch) ? 16 : 8);

		a->pRecMap_Y = ref_mngr_map_addr(&ch->ref, rec);
		a->pRecMap_UV = a->pRecMap_Y + map_y;
		for (i = 0; i < 2; i++) {
			a->tRef[i].pMap_Y = ref_mngr_map_addr(&ch->ref, req->uRefIdx[i]);
			a->tRef[i].pMap_UV = a->tRef[i].pMap_Y + map_y;
		}
	}
#endif
	if (a->pMV_v) {
		int32_t poc[2] = { info->tRef[0].iPOC, info->tRef[1].iPOC };

		memcpy(a->pMV_v + MV_OWN_POC, poc, sizeof(poc));
	}
}

static void set_tables(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TPictureInfo *pic = &req->tPicInfo;
	const struct src_entry *src = src_find(&ch->src, pic->uSrcOrder);
	const struct interm_buf *b = req->hInterm;
	AL_TPicBufAddrs *a = &req->tAddrs;
	size_t wpp = ch->interm.ep1_size, ep2 = wpp + ch->interm.wpp_size;

	a->pEP1 = b->phys;
	a->pEP1_v = b->virt;
	if (ch->p.eEncOptions & AL_OPT_CUSTOM_LDA)
		fill_lambdas(ch->p.eLdaCtrlMode, ch->ep1, pic->eType, pic->uTempId, &ch->p, a->pEP1_v,
			     pic->uFlags & PICT_IS_GOLDREF);
	a->pWPP = b->phys + wpp;
	a->pWPP_v = b->virt + wpp;
	/* QP table of the application, or our own */
	a->tSrc.pEP2 = src->addrs.pEP2;
	a->tSrc.pEP2_v = (uintptr_t)src->addrs.pEP2_v;
	if (!a->tSrc.pEP2 || !a->tSrc.pEP2_v) {
		a->tSrc.pEP2 = b->phys + ep2;
		a->tSrc.pEP2_v = (uintptr_t)(b->virt + ep2);
	}
	if (hw_rc_on(ch) && pic->eType <= AL_SLICE_I) {
		const struct dma_buf *ep3 = &ch->ep3[pic->eType];

		a->pEP3 = ep3->phys;
		a->pEP3_v = ep3->virt;
		memcpy(a->pEP3_v + EP3_STATE, &ch->ep3_state, sizeof(ch->ep3_state));
	}
#if ENC_T41
	a->uSkipPict = ch->srd.phys;
#else
	a->uSkipPict[0] = ch->srd.phys;
	a->uSkipPict[1] = (uintptr_t)ch->srd.virt;
#endif
}

static bool take_buffers(struct channel *ch, AL_TEncRequest *req)
{
	uint8_t rec = NO_BUF;

	if (!is_jpeg(ch)) {
		rec = ref_mngr_get_new(&ch->ref);
		if (rec == NO_BUF)
			return false;
	}
	req->hInterm = interm_get(&ch->interm);
	if (!req->hInterm)
		goto no_interm;
	if (!take_stream(ch, &req->tStreams[0]))
		goto no_stream;
	req->tAddrs.pStream = &req->tStreams[0];
	chan_set_source(ch, req);
	set_tables(ch, req);
	if (!is_jpeg(ch))
		chan_set_ref_buffers(ch, req, rec);
#if ENC_T41
	req->uIdrPicId = ch->idr_pic_id;
#else
	req->tRefInfo.uIdrPicId = ch->idr_pic_id;
#endif
	return true;

no_stream:
	interm_release(&ch->interm, req->hInterm, true);
	req->hInterm = NULL;
no_interm:
	ref_mngr_release(&ch->ref, rec);
	return false;
}

/* one list of records for every picture, used in turn */
static void take_records(struct channel *ch, AL_TEncRequest *req)
{
	size_t offset = ch->next_cmds * ch->p.uNumSlices * AVPU_CMD_SIZE;

	req->pCmd[0] = (uint32_t *)(ch->cmds.virt + offset);
	req->pCmdPhys[0] = ch->cmds.phys + offset;
	ch->next_cmds = (ch->next_cmds + 1) % NUM_CMD_LISTS;
}

bool chan_prepare(struct channel *ch)
{
	AL_TEncRequest *req = &ch->req;
	bool ready;

	Rtos_GetMutex(ch->mutex);
	if (!ch->dying && ch->state == REQ_NONE && ch->num_pending && ch->num_finished < MAX_FINISHED) {
		memset(req, 0, sizeof(*req));
		if (choose_picture(ch)) {
			take_records(ch, req);
			ch->num_pending--;
			ch->state = REQ_CHOSEN;
		}
	}
	if (!ch->dying && ch->state == REQ_CHOSEN && take_buffers(ch, req)) {
		if (req->tPicInfo.uFlags & AL_PICT_INFO_IS_IDR) {
#if ENC_T41
			ch->beta_offset = ch->p.iBetaOffset;
			ch->tc_offset = ch->p.iTcOffset;
#else
			ch->p.iBetaOffset = ch->beta_offset;
			ch->p.iTcOffset = ch->tc_offset;
#endif
		}
#if !ENC_T41
		req->uTraceNum = ch->trace_num++;
#endif
		ch->num_started++;
		ch->state = REQ_READY;
	}
	ready = !ch->dying && ch->state == REQ_READY;
	Rtos_ReleaseMutex(ch->mutex);
	return ready;
}

/* ---------------------------------------------------------------- start of the core */
void chan_encode(struct channel *ch)
{
	AL_TEncRequest *req = &ch->req;

#if !ENC_T41			/* T41: the scheduler, before it turns the clock on */
	if (!is_jpeg(ch))
		AL_EncCore_Reset(ch->core);
#endif
	Rtos_GetMutex(ch->mutex);
	if (ch->state == REQ_READY) {
		ch->state = REQ_RUNNING;
		if (is_jpeg(ch)) {
			chan_jpeg_regs(ch, req);
#if !ENC_T41
			AL_EncCore_TurnOnRAM(ch->core, AL_CODEC_JPEG, 1, 0, 0);
#endif
			AL_EncCore_SetJpegInterrupt(ch->core);
			hook_frame_start(ch, req);
			AL_EncCore_EncodeJpeg(ch->core, req->pCmd[0]);
		} else {
			chan_fill_picture(ch, req);
			chan_write_records(ch, req);
#if !ENC_T41
			AL_EncCore_TurnOnRAM(ch->core, AL_GET_CODEC(ch->p.eProfile), 1, 0, 0);
#endif
			AL_EncCore_EnableInterrupts(ch->core, 1, false, true, false);
			hook_frame_start(ch, req);
			AL_EncCore_Encode1(ch->core, req->pCmdPhys[0], req->pCmd[0], 0, NULL);
		}
	}
	Rtos_ReleaseMutex(ch->mutex);
}
