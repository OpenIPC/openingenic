// SPDX-License-Identifier: MIT
/* Commands that come with a source picture, and the global motion among them */
#include "sched.h"

#if !ENC_T41
/* ---- global motion: one vector per picture, against the one before in input order */
enum { GMV_NONE = 0xff, GMV_MAX = 0x400 };

void gmv_init(struct gmv_mngr *g)
{
	int i;

	g->next = 0;
	for (i = 0; i < MAX_GMV; i++) {
		g->entry[i].src_order = g->entry[i].poc = GMV_NONE;
		g->entry[i].x = g->entry[i].y = GMV_NONE;
	}
}

static void gmv_add(struct gmv_mngr *g, int src_order, int16_t x, int16_t y)
{
	g->entry[g->next].src_order = src_order;
	g->entry[g->next].x = x;
	g->entry[g->next].y = y;
	g->next = (g->next + 1) % MAX_GMV;
}

static int find_src_order(const struct gmv_mngr *g, int src_order)
{
	int i;

	for (i = 0; i < MAX_GMV; i++)
		if (g->entry[i].src_order == src_order)
			return i;
	return -1;
}

static int find_poc(const struct gmv_mngr *g, int poc)
{
	int i;

	for (i = 0; i < MAX_GMV; i++)
		if (g->entry[i].poc == poc)
			return i;
	return -1;
}

void gmv_set_poc(struct gmv_mngr *g, int src_order, int poc)
{
	int i = find_src_order(g, src_order);

	if (i >= 0)
		g->entry[i].poc = poc;
}

static int16_t clip_gmv(int16_t v)
{
	return v > GMV_MAX ? GMV_MAX : v < -GMV_MAX ? -GMV_MAX : v;
}

/* motion between two places of the ring; sign -1 if the reference is the later picture */
static void gmv_sum(const struct gmv_mngr *g, int from, int to, int sign, int16_t out[2])
{
	int16_t x = 0, y = 0;
	int i;

	for (i = to; i != from; i = (i + MAX_GMV - 1) % MAX_GMV) {
		x += sign * g->entry[i].x;
		y += sign * g->entry[i].y;
	}
	out[0] = clip_gmv(x);
	out[1] = clip_gmv(y);
}

void gmv_get(const struct gmv_mngr *g, AL_ESliceType type, int src_order, int poc_a, int poc_b, int16_t gmv[2][2],
	     bool low_delay)
{
	int cur = find_src_order(g, src_order), a = find_poc(g, poc_a), b = find_poc(g, poc_b);

	memset(gmv, 0, 2 * sizeof(gmv[0]));
	if (type == AL_SLICE_I || cur < 0 || a < 0)
		return;
	gmv_sum(g, a, cur, 1, gmv[0]);
	if (b < 0)
		return;
	if (low_delay)
		gmv_sum(g, b, cur, 1, gmv[1]);
	else if (type == AL_SLICE_B)
		gmv_sum(g, cur, b, -1, gmv[1]);
}
#endif

/* ---- commands */
#define GOP_CALL(ch, call) do {				\
	Rtos_GetMutex((ch)->gop.mutex);			\
	call;						\
	Rtos_ReleaseMutex((ch)->gop.mutex);		\
} while (0)

/* new rate control and GOP parameters, from this picture on */
void chan_apply_params(struct channel *ch, const AL_TEncRequestInfo *cmd)
{
	int i;

	if (cmd->eReqOptions & AL_OPT_UPDATE_RC_GOP_PARAMS) {
		Rtos_GetMutex(ch->rc.mutex);
		rc_call(&ch->rc)->SetParam(rc_self(&ch->rc), &cmd->tRCParam, &cmd->tGopParam);
		Rtos_ReleaseMutex(ch->rc.mutex);
		GOP_CALL(ch, ch->gop.SetParam(&ch->gop, &cmd->tGopParam GOP_CODEC(AL_GET_CODEC(ch->p.eProfile))));
		if (hw_rc_on(ch)) {
			for (i = 0; i < 3; i++)
				chan_hw_rc_tables(ch, &cmd->tRCParam, &cmd->tGopParam, i);
			UpdateHwRateCtrlParam(ch->hw_rc_param, &cmd->tRCParam, &cmd->tGopParam);
		}
		ch->p.tGopParam = cmd->tGopParam;
		ch->p.tRCParam = cmd->tRCParam;
	}
#if !ENC_T41
	if (cmd->eReqOptions & AL_OPT_UPDATE_GMV)
		gmv_add(&ch->gmv, cmd->uGMVSrcOrder, cmd->iGMVx, cmd->iGMVy);
#endif
}

/* num_waiting: pictures ahead of the one with the command */
void chan_apply_gop(struct channel *ch, const AL_TEncRequestInfo *cmd, int num_waiting)
{
	if (cmd->eReqOptions & AL_OPT_SCENE_CHANGE)
		GOP_CALL(ch, ch->gop.SceneChange(&ch->gop, num_waiting + cmd->uSceneChangeDelay));
	if (cmd->eReqOptions & AL_OPT_RESTART_GOP)
		GOP_CALL(ch, ch->gop.RestartGop(&ch->gop, num_waiting));
#if ENC_T41
	if (cmd->eReqOptions & AL_OPT_RECOVERY_POINT)
		GOP_CALL(ch, ch->gop.RestartGdr(&ch->gop));
#endif
}

#if ENC_T41
static void set_option(uint32_t *options, uint32_t bit, bool on)
{
	*options = on ? *options | bit : *options & ~bit;
}
#endif

void chan_apply_pict(struct channel *ch, const AL_TEncRequestInfo *cmd, AL_TPictureInfo *pic)
{
	if (cmd->eReqOptions & AL_OPT_IS_LONG_TERM)
		GOP_CALL(ch, ch->gop.MarkLongTerm(&ch->gop));
	if (cmd->eReqOptions & AL_OPT_USE_LONG_TERM)
		GOP_CALL(ch, ch->gop.UseLongTerm(&ch->gop));
	if (cmd->eReqOptions & AL_OPT_SKIP)
		GOP_CALL(ch, ch->gop.FlagPicture(&ch->gop));
	if (cmd->eReqOptions & AL_OPT_SET_QP) {
		pic->bQPSet = true;
		pic->iQPSet = cmd->iQPSet;
	}
	if (cmd->eReqOptions & AL_OPT_SET_LF_OFFSETS) {
#if ENC_T41
		ch->p.iBetaOffset = cmd->iBetaOffset;
		ch->p.iTcOffset = cmd->iTcOffset;
#else
		ch->beta_offset = cmd->iBetaOffset;
		ch->tc_offset = cmd->iTcOffset;
#endif
	}
#if ENC_T41
	if (cmd->eReqOptions & AL_OPT_SET_QP_OFFSET) {
		pic->bQPOffsetSet = true;
		pic->iQPOffsetSet = cmd->iQPOffset;
	}
	if (cmd->eReqOptions & AL_OPT_UPDATE_COST_MODE)
		set_option(&ch->p.eEncOptions, AL_OPT_RDO_COST_MODE, cmd->bCostMode);
	if (cmd->eReqOptions & AL_OPT_SET_AUTO_QP)
		set_option(&ch->p.eEncOptions, AL_OPT_ENABLE_AUTO_QP, cmd->bUseAutoQP);
	if (cmd->eReqOptions & AL_OPT_SET_SRD_THRESHOLD)
		ch->p.uSRDThreshold = cmd->uSRDThreshold;
#endif
}
